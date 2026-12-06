#!/usr/bin/env python3
"""Run GPUtopia2 benchmark cases and write a report with hardware and OS info.

Drives the headless `fractal_bench` binary against the `.clf` cases in
`bench_cases/`, gathers OS, CPU, RAM, GPU/OpenCL, build, and git metadata,
and writes a Markdown report (and optional JSON) to disk.
"""

from __future__ import annotations

import argparse
import ctypes
import datetime
import json
import os
import platform
import re
import socket
import subprocess
import sys
import tempfile
from pathlib import Path
from typing import Any


REPO_ROOT = Path(__file__).resolve().parent.parent
DEFAULT_BUILD_DIR = REPO_ROOT / "build"
DEFAULT_BENCH_DIR = REPO_ROOT / "bench_cases"
DEFAULT_RESULTS_DIR = REPO_ROOT / "benchmarks" / "results"


def run_cmd(cmd: list[str], cwd: Path | None = None, timeout: int = 10) -> str | None:
    try:
        proc = subprocess.run(
            cmd,
            cwd=str(cwd) if cwd else None,
            capture_output=True,
            text=True,
            timeout=timeout,
            check=False,
        )
        if proc.returncode == 0:
            return proc.stdout.strip()
    except (OSError, subprocess.SubprocessError):
        pass
    return None


def slugify(text: str, max_len: int = 32) -> str:
    s = text.lower()
    for prefix in ("amd radeon ", "nvidia geforce ", "intel(r) ", "intel "):
        if s.startswith(prefix):
            s = s[len(prefix):]
    s = re.sub(r"[^a-z0-9]+", "-", s).strip("-")
    if len(s) > max_len:
        s = s[:max_len].rstrip("-")
    return s or "unknown"


def get_os_info() -> dict[str, str]:
    sys_name = platform.system()
    info: dict[str, str] = {
        "system": sys_name,
        "release": platform.release(),
        "version": platform.version(),
        "machine": platform.machine(),
        "pretty_name": platform.platform(),
        "kernel": f"{sys_name} {platform.release()} ({platform.machine()})",
    }

    if sys_name == "Linux":
        os_release = Path("/etc/os-release")
        if os_release.is_file():
            kv: dict[str, str] = {}
            for line in os_release.read_text(encoding="utf-8", errors="replace").splitlines():
                if "=" in line and not line.lstrip().startswith("#"):
                    k, v = line.split("=", 1)
                    kv[k.strip()] = v.strip().strip('"')
            if "PRETTY_NAME" in kv:
                info["pretty_name"] = kv["PRETTY_NAME"]
            elif "NAME" in kv:
                info["pretty_name"] = f"{kv['NAME']} {kv.get('VERSION', '')}".strip()
        info["os_slug"] = "linux"
    elif sys_name == "Windows":
        ps_out = run_cmd(
            [
                "powershell",
                "-NoProfile",
                "-Command",
                "(Get-CimInstance Win32_OperatingSystem | Select-Object Caption, Version, BuildNumber | ConvertTo-Json -Compress)",
            ]
        )
        if ps_out:
            try:
                w = json.loads(ps_out)
                caption = str(w.get("Caption", "")).strip()
                ver = str(w.get("Version", "")).strip()
                if caption:
                    info["pretty_name"] = f"{caption} ({ver})" if ver else caption
            except json.JSONDecodeError:
                pass
        info["kernel"] = f"Windows {platform.version()} ({platform.machine()})"
        info["os_slug"] = "windows"
    elif sys_name == "Darwin":
        mac_ver = platform.mac_ver()[0]
        info["pretty_name"] = f"macOS {mac_ver}" if mac_ver else platform.platform()
        info["os_slug"] = "macos"
    else:
        info["os_slug"] = slugify(sys_name or "os")

    return info


def get_cpu_info() -> dict[str, Any]:
    sys_name = platform.system()
    logical = os.cpu_count() or 0
    physical: int | None = None
    model = ""

    if sys_name == "Linux":
        cpuinfo = Path("/proc/cpuinfo")
        if cpuinfo.is_file():
            cores_seen: set[tuple[str, str]] = set()
            phys_id = "0"
            core_id = ""
            for line in cpuinfo.read_text(encoding="utf-8", errors="replace").splitlines():
                if ":" not in line:
                    if core_id:
                        cores_seen.add((phys_id, core_id))
                        core_id = ""
                    continue
                k, v = [p.strip() for p in line.split(":", 1)]
                if k == "model name" and not model:
                    model = v
                elif k == "physical id":
                    phys_id = v
                elif k == "core id":
                    core_id = v
            if core_id:
                cores_seen.add((phys_id, core_id))
            if cores_seen:
                physical = len(cores_seen)
        if not model:
            lscpu = run_cmd(["lscpu"])
            if lscpu:
                for line in lscpu.splitlines():
                    if line.lower().startswith("model name:"):
                        model = line.split(":", 1)[1].strip()
                        break
    elif sys_name == "Windows":
        ps_out = run_cmd(
            [
                "powershell",
                "-NoProfile",
                "-Command",
                "(Get-CimInstance Win32_Processor | Select-Object -First 1 Name, NumberOfCores, NumberOfLogicalProcessors | ConvertTo-Json -Compress)",
            ]
        )
        if ps_out:
            try:
                c = json.loads(ps_out)
                if c.get("Name"):
                    model = str(c["Name"]).strip()
                if c.get("NumberOfCores"):
                    physical = int(c["NumberOfCores"])
                if c.get("NumberOfLogicalProcessors"):
                    logical = int(c["NumberOfLogicalProcessors"])
            except (json.JSONDecodeError, ValueError):
                pass
    elif sys_name == "Darwin":
        brand = run_cmd(["sysctl", "-n", "machdep.cpu.brand_string"])
        if brand:
            model = brand
        phys_str = run_cmd(["sysctl", "-n", "hw.physicalcpu"])
        if phys_str and phys_str.isdigit():
            physical = int(phys_str)

    if not model:
        model = platform.processor() or "Unknown CPU"

    return {
        "model": model,
        "physical_cores": physical,
        "logical_threads": logical,
    }


def get_memory_bytes() -> int | None:
    sys_name = platform.system()
    if sys_name == "Linux":
        meminfo = Path("/proc/meminfo")
        if meminfo.is_file():
            for line in meminfo.read_text(encoding="utf-8", errors="replace").splitlines():
                if line.startswith("MemTotal:"):
                    parts = line.split()
                    if len(parts) >= 2 and parts[1].isdigit():
                        return int(parts[1]) * 1024
    elif sys_name == "Windows":
        class MemoryStatusEx(ctypes.Structure):
            _fields_ = [
                ("dwLength", ctypes.c_ulong),
                ("dwMemoryLoad", ctypes.c_ulong),
                ("ullTotalPhys", ctypes.c_ulonglong),
                ("ullAvailPhys", ctypes.c_ulonglong),
                ("ullTotalPageFile", ctypes.c_ulonglong),
                ("ullAvailPageFile", ctypes.c_ulonglong),
                ("ullTotalVirtual", ctypes.c_ulonglong),
                ("ullAvailVirtual", ctypes.c_ulonglong),
                ("ullAvailExtendedVirtual", ctypes.c_ulonglong),
            ]

        stat = MemoryStatusEx()
        stat.dwLength = ctypes.sizeof(MemoryStatusEx)
        if ctypes.windll.kernel32.GlobalMemoryStatusEx(ctypes.byref(stat)):  # type: ignore[attr-defined]
            return int(stat.ullTotalPhys)
    elif sys_name == "Darwin":
        mem = run_cmd(["sysctl", "-n", "hw.memsize"])
        if mem and mem.isdigit():
            return int(mem)
    return None


def get_pci_gpus() -> list[str]:
    if platform.system() != "Linux":
        return []
    out = run_cmd(["lspci"])
    if not out:
        return []
    gpus: list[str] = []
    for line in out.splitlines():
        parts = line.split(" ", 1)
        if len(parts) < 2:
            continue
        desc = parts[1]
        if any(
            desc.startswith(prefix)
            for prefix in ("VGA compatible controller:", "3D controller:", "Display controller:")
        ):
            gpus.append(desc.split(":", 1)[1].strip())
    return gpus


def get_git_info() -> dict[str, Any]:
    commit_full = run_cmd(["git", "rev-parse", "HEAD"], cwd=REPO_ROOT) or "unknown"
    commit_short = run_cmd(["git", "rev-parse", "--short", "HEAD"], cwd=REPO_ROOT) or "unknown"
    branch = run_cmd(["git", "rev-parse", "--abbrev-ref", "HEAD"], cwd=REPO_ROOT) or "unknown"
    subject = run_cmd(["git", "log", "-1", "--pretty=%s"], cwd=REPO_ROOT) or ""
    status = run_cmd(["git", "status", "--porcelain"], cwd=REPO_ROOT)
    dirty = bool(status)
    return {
        "commit": commit_full,
        "commit_short": commit_short,
        "branch": branch,
        "subject": subject,
        "dirty": dirty,
    }


def get_build_info(build_dir: Path, bench_exe: Path) -> dict[str, str]:
    info: dict[str, str] = {
        "build_dir": str(build_dir),
        "executable": str(bench_exe),
        "build_type": "Unknown",
        "cxx_compiler": "Unknown",
        "generator": "Unknown",
    }
    cache = build_dir / "CMakeCache.txt"
    if cache.is_file():
        for line in cache.read_text(encoding="utf-8", errors="replace").splitlines():
            if line.startswith("CMAKE_BUILD_TYPE:"):
                val = line.split("=", 1)[1].strip()
                if val:
                    info["build_type"] = val
            elif line.startswith("CMAKE_CXX_COMPILER:"):
                val = line.split("=", 1)[1].strip()
                if val:
                    info["cxx_compiler"] = val
            elif line.startswith("CMAKE_GENERATOR:"):
                val = line.split("=", 1)[1].strip()
                if val:
                    info["generator"] = val
    # Multi-config build dirs (e.g. Visual Studio Release/fractal_bench.exe)
    if info["build_type"] == "Unknown" and bench_exe.parent != build_dir:
        info["build_type"] = bench_exe.parent.name
    return info


def find_bench_executable(build_dir: Path) -> Path | None:
    exe_name = "fractal_bench.exe" if platform.system() == "Windows" else "fractal_bench"
    candidates = [
        build_dir / exe_name,
        build_dir / "RelWithDebInfo" / exe_name,
        build_dir / "Release" / exe_name,
        build_dir / "Debug" / exe_name,
        build_dir / "fractal_bench",
        build_dir / "fractal_bench.exe",
    ]
    for cand in candidates:
        if cand.is_file():
            return cand
    return None


def build_bench_executable(build_dir: Path, config: str | None) -> None:
    cmd = ["cmake", "--build", str(build_dir), "--target", "fractal_bench"]
    if config:
        cmd.extend(["--config", config])
    print(f"Building fractal_bench: {' '.join(cmd)}", file=sys.stderr)
    subprocess.run(cmd, cwd=str(REPO_ROOT), check=True)


def format_bytes_gib(num_bytes: int | None) -> str:
    if not num_bytes:
        return "Unknown"
    gib = num_bytes / (1024.0 ** 3)
    return f"{gib:.2f} GiB"


def format_duration(seconds: float) -> str:
    if seconds < 10.0:
        return f"{seconds:.3f} s"
    return f"{seconds:.2f} s"


def render_markdown_report(data: dict[str, Any]) -> str:
    meta = data["metadata"]
    os_info = meta["os"]
    cpu_info = meta["cpu"]
    git_info = meta["git"]
    build_info = meta["build"]
    ocl = data["benchmark"]["opencl"]
    bench = data["benchmark"]
    cases = bench["cases"]

    gpu_display = ocl.get("device_board_name") or ocl.get("device_name") or "Unknown GPU"
    gpu_arch = ocl.get("device_name") or ""
    gpu_full = f"{gpu_display} (`{gpu_arch}`)" if gpu_arch and gpu_arch != gpu_display else gpu_display

    cpu_cores = (
        f"{cpu_info['physical_cores']}C / {cpu_info['logical_threads']}T"
        if cpu_info.get("physical_cores")
        else f"{cpu_info.get('logical_threads', '?')} threads"
    )
    dirty_tag = " (dirty)" if git_info.get("dirty") else ""

    lines: list[str] = []
    lines.append("# GPUtopia2 Benchmark Report")
    lines.append("")
    lines.append(f"- **Date (UTC):** {meta['timestamp_utc']}")
    lines.append(
        f"- **Commit:** `{git_info['commit_short']}` on `{git_info['branch']}`{dirty_tag}"
        + (f" — {git_info['subject']}" if git_info.get("subject") else "")
    )
    lines.append(
        f"- **Run Config:** mode=`{bench['mode']}`, runs/case=`{bench['runs_per_case']}`, "
        f"warmup/case=`{bench['warmup_runs_per_case']}`, device_warmup=`{bench['device_warmup']}`"
    )
    lines.append("")

    lines.append("## Machine, Hardware & OS")
    lines.append("")
    lines.append("| Property | Value |")
    lines.append("| --- | --- |")
    lines.append(f"| Hostname | `{meta['hostname']}` |")
    lines.append(f"| OS | {os_info['pretty_name']} |")
    lines.append(f"| Kernel / Arch | `{os_info['kernel']}` |")
    lines.append(f"| CPU | {cpu_info['model']} ({cpu_cores}) |")
    lines.append(f"| System RAM | {format_bytes_gib(meta['memory_bytes'])} |")
    lines.append(f"| OpenCL GPU | {gpu_full} |")
    lines.append(f"| GPU Vendor | {ocl.get('device_vendor', 'Unknown')} |")
    lines.append(
        f"| GPU Specs | {ocl.get('compute_units', '?')} CU, "
        f"{ocl.get('max_clock_mhz', '?')} MHz, "
        f"{format_bytes_gib(ocl.get('global_mem_bytes'))} VRAM, "
        f"FP64={'yes' if ocl.get('fp64_supported') else 'no'} |"
    )
    lines.append(
        f"| OpenCL Platform | {ocl.get('platform_name', 'Unknown')} "
        f"({ocl.get('platform_version', '')}) |"
    )
    lines.append(
        f"| OpenCL Driver / Device | `{ocl.get('driver_version', 'Unknown')}` / "
        f"{ocl.get('device_version', 'Unknown')} |"
    )
    if meta.get("pci_gpus"):
        lines.append(f"| PCI Display Adapters | {'; '.join(meta['pci_gpus'])} |")
    lines.append(
        f"| Build | `{build_info['build_type']}` (`{build_info['cxx_compiler']}`, "
        f"generator `{build_info['generator']}`) |"
    )
    lines.append("")

    lines.append("## Benchmark Results")
    lines.append("")
    lines.append(
        "Timings are medians across measured runs (`Render` is full wall time including "
        "scheduler preview tonemaps & readbacks; `Kernel` is the sum of GPU kernel batch times; "
        "`1st Sample` is time to first 1-sample preview)."
    )
    lines.append("")
    lines.append(
        "| Case | Res | Mode | Prec | Iter | Samples (Q) | Compile (ms) | "
        "1st Sample (ms) | Render (s) | Kernel (s) | ms/Sample | Mpix·smp/s | Mean Luma |"
    )
    lines.append(
        "| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |"
    )

    total_compile_ms = 0.0
    total_render_s = 0.0
    total_kernel_s = 0.0
    ok_count = 0

    for c in cases:
        if not c.get("ok"):
            lines.append(
                f"| `{c['name']}` | — | — | — | — | — | — | — | **FAILED** | — | — | — | {c.get('error', '')} |"
            )
            continue
        ok_count += 1
        total_compile_ms += float(c["compile_ms"])
        total_render_s += float(c["render_s_median"])
        total_kernel_s += float(c["kernel_s_median"])

        first_str = (
            f"{c['first_sample_ms_median']:.1f}"
            if "first_sample_ms_median" in c
            else "—"
        )
        res = f"{c['width']}x{c['height']}"
        samples_q = f"{c['target_samples']} (Q{c['target_quality']})"
        lines.append(
            f"| `{c['name']}` | {res} | {c['mode_name']} | {c['precision']} | "
            f"{c['max_iter']} | {samples_q} | {c['compile_ms']:.1f} | {first_str} | "
            f"**{c['render_s_median']:.3f}** | {c['kernel_s_median']:.3f} | "
            f"{c['ms_per_sample']:.2f} | {c['mpix_samples_per_sec']:.1f} | "
            f"{c['mean_luma']:.4f} |"
        )

    if ok_count > 0:
        lines.append(
            f"| **Total ({ok_count}/{len(cases)} ok)** | | | | | | **{total_compile_ms:.1f}** | | "
            f"**{total_render_s:.3f}** | **{total_kernel_s:.3f}** | | | |"
        )
    lines.append("")

    lines.append("## Case Details & Run Spread")
    lines.append("")
    lines.append(
        "| Case | Formula | Outside / Inside | Lane Refill | Previews | "
        "Render Min / Med / Max (s) | Non-finite px |"
    )
    lines.append("| --- | --- | --- | --- | ---: | --- | ---: |")

    for c in cases:
        if not c.get("ok"):
            lines.append(f"| `{c['name']}` | FAILED: {c.get('error', '')} | | | | | |")
            continue
        coloring = f"`{c['outside_coloring']}` / `{c['inside_coloring']}`"
        refill = "yes" if c.get("use_lane_refill") else "no"
        spread = (
            f"{c['render_s_min']:.3f} / {c['render_s_median']:.3f} / {c['render_s_max']:.3f}"
        )
        lines.append(
            f"| `{c['name']}` | `{c['formula']}` | {coloring} | {refill} | "
            f"{c['preview_count']} | {spread} | {c['non_finite_pixels']} |"
        )
    lines.append("")

    return "\n".join(lines)


def resolve_cases(bench_dir: Path, requested: list[str] | None) -> list[Path]:
    if not requested:
        if not bench_dir.is_dir():
            raise FileNotFoundError(f"Benchmark directory not found: {bench_dir}")
        files = sorted(p for p in bench_dir.iterdir() if p.is_file() and p.suffix == ".clf")
        if not files:
            raise FileNotFoundError(f"No .clf files found in {bench_dir}")
        return files

    resolved: list[Path] = []
    for item in requested:
        p = Path(item)
        if p.is_file():
            resolved.append(p.resolve())
            continue
        cand = bench_dir / item
        if cand.is_file():
            resolved.append(cand.resolve())
            continue
        cand_clf = bench_dir / f"{item}.clf"
        if cand_clf.is_file():
            resolved.append(cand_clf.resolve())
            continue
        raise FileNotFoundError(f"Benchmark case not found: {item}")
    return resolved


def parse_args() -> argparse.Namespace:
    parser = argparse.ArgumentParser(
        description="Run GPUtopia2 benchmark cases and write a Markdown report with hardware and OS info."
    )
    parser.add_argument(
        "--build-dir",
        type=Path,
        default=DEFAULT_BUILD_DIR,
        help=f"CMake build directory containing fractal_bench (default: {DEFAULT_BUILD_DIR})",
    )
    parser.add_argument(
        "--config",
        type=str,
        default=None,
        help="Optional CMake multi-config build configuration (e.g. Release, RelWithDebInfo)",
    )
    parser.add_argument(
        "--bench-dir",
        type=Path,
        default=DEFAULT_BENCH_DIR,
        help=f"Directory containing .clf benchmark cases (default: {DEFAULT_BENCH_DIR})",
    )
    parser.add_argument(
        "--cases",
        nargs="+",
        default=None,
        help="Specific .clf paths or case names (without .clf) to run",
    )
    parser.add_argument(
        "--runs",
        type=int,
        default=3,
        help="Measured render runs per case (default: 3)",
    )
    parser.add_argument(
        "--warmup-runs",
        type=int,
        default=1,
        help="Untimed warmup render runs per case (default: 1)",
    )
    parser.add_argument(
        "--no-device-warmup",
        action="store_true",
        help="Skip initial 1-sample GPU device warmup",
    )
    parser.add_argument(
        "--mode",
        choices=("scheduler", "batch"),
        default="scheduler",
        help="Render dispatch mode (default: scheduler)",
    )
    parser.add_argument(
        "--build",
        action="store_true",
        help="Always rebuild fractal_bench before running",
    )
    parser.add_argument(
        "--no-build",
        action="store_true",
        help="Do not build fractal_bench automatically if missing",
    )
    parser.add_argument(
        "-o",
        "--output",
        type=Path,
        default=None,
        help="Output Markdown report path (default: benchmarks/results/<date>_<os>_<gpu>_<commit>.md)",
    )
    parser.add_argument(
        "--save-json",
        action="store_true",
        help="Also save full structured JSON alongside the Markdown report (.json)",
    )
    parser.add_argument(
        "--json-out",
        type=Path,
        default=None,
        help="Explicit path to save full structured JSON output",
    )
    return parser.parse_args()


def main() -> int:
    args = parse_args()
    build_dir = args.build_dir.resolve()
    bench_dir = args.bench_dir.resolve()

    bench_exe = find_bench_executable(build_dir)
    if args.build or (bench_exe is None and not args.no_build):
        build_bench_executable(build_dir, args.config)
        bench_exe = find_bench_executable(build_dir)

    if bench_exe is None:
        print(
            f"Error: fractal_bench executable not found in {build_dir}. "
            "Pass --build or build target 'fractal_bench' first.",
            file=sys.stderr,
        )
        return 1

    cases = resolve_cases(bench_dir, args.cases)

    # Asset directory is where clFragments/ lives (build_dir, or exe parent).
    asset_dir = build_dir if (build_dir / "clFragments").is_dir() else bench_exe.parent

    with tempfile.NamedTemporaryFile(prefix="gputopia_bench_", suffix=".json", delete=False) as tf:
        tmp_json = Path(tf.name)

    try:
        cmd = [
            str(bench_exe),
            "--runs",
            str(max(1, args.runs)),
            "--warmup-runs",
            str(max(0, args.warmup_runs)),
            "--mode",
            args.mode,
            "--asset-dir",
            str(asset_dir),
            "--json-out",
            str(tmp_json),
        ]
        if args.no_device_warmup:
            cmd.append("--no-device-warmup")
        cmd.extend(str(c) for c in cases)

        bench_env = os.environ.copy()
        if platform.system() == "Linux" and "RUSTICL_FEATURES" not in bench_env:
            # Mesa's rusticl disables cl_khr_fp64 unless opted in; ignored by other ICDs.
            bench_env["RUSTICL_FEATURES"] = "fp64"

        proc = subprocess.run(cmd, env=bench_env, check=False)
        if proc.returncode == 77:
            print("Benchmark skipped: no usable OpenCL device available.", file=sys.stderr)
            return 77
        if not tmp_json.is_file() or tmp_json.stat().st_size == 0:
            print(f"Error: fractal_bench exited with code {proc.returncode} and wrote no JSON.", file=sys.stderr)
            return proc.returncode or 1

        bench_data = json.loads(tmp_json.read_text(encoding="utf-8"))
    finally:
        try:
            tmp_json.unlink(missing_ok=True)
        except OSError:
            pass

    now_utc = datetime.datetime.now(datetime.timezone.utc)
    os_info = get_os_info()
    cpu_info = get_cpu_info()
    mem_bytes = get_memory_bytes()
    pci_gpus = get_pci_gpus()
    git_info = get_git_info()
    build_info = get_build_info(build_dir, bench_exe)

    combined: dict[str, Any] = {
        "metadata": {
            "timestamp_utc": now_utc.strftime("%Y-%m-%d %H:%M:%S UTC"),
            "hostname": socket.gethostname(),
            "os": os_info,
            "cpu": cpu_info,
            "memory_bytes": mem_bytes,
            "pci_gpus": pci_gpus,
            "git": git_info,
            "build": build_info,
        },
        "benchmark": bench_data,
    }

    ocl = bench_data.get("opencl", {})
    gpu_slug = slugify(ocl.get("device_board_name") or ocl.get("device_name") or "gpu")
    date_slug = now_utc.strftime("%Y-%m-%d")
    commit_slug = git_info["commit_short"]

    if args.output is not None:
        md_path = args.output.resolve()
    else:
        md_path = DEFAULT_RESULTS_DIR / f"{date_slug}_{os_info['os_slug']}_{gpu_slug}_{commit_slug}.md"

    md_path.parent.mkdir(parents=True, exist_ok=True)
    md_text = render_markdown_report(combined)
    md_path.write_text(md_text, encoding="utf-8")
    print(f"\nBenchmark report written to: {md_path}", file=sys.stderr)

    json_path: Path | None = None
    if args.json_out is not None:
        json_path = args.json_out.resolve()
    elif args.save_json:
        json_path = md_path.with_suffix(".json")

    if json_path is not None:
        json_path.parent.mkdir(parents=True, exist_ok=True)
        json_path.write_text(json.dumps(combined, indent=2) + "\n", encoding="utf-8")
        print(f"Benchmark JSON written to:   {json_path}", file=sys.stderr)

    failed = int(bench_data.get("failed_cases", 0))
    return 0 if failed == 0 else 1


if __name__ == "__main__":
    raise SystemExit(main())
