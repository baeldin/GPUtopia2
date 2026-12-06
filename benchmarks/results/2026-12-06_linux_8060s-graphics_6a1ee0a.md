# GPUtopia2 Benchmark Report

- **Date (UTC):** 2026-12-06 11:45:51 UTC
- **Commit:** `6a1ee0a` on `master` (dirty) — Use range-reduced hardware trig and native_sqrt in FP32 kernels
- **Run Config:** mode=`scheduler`, runs/case=`3`, warmup/case=`1`, device_warmup=`True`

## Machine, Hardware & OS

| Property | Value |
| --- | --- |
| Hostname | `strix-halo` |
| OS | CachyOS |
| Kernel / Arch | `Linux 7.3.7-2-cachyos (x86_64)` |
| CPU | AMD RYZEN AI MAX+ 395 w/ Radeon 8060S (16C / 32T) |
| System RAM | 124.44 GiB |
| OpenCL GPU | AMD Radeon 8060S Graphics (`gfx1151`) |
| GPU Vendor | Advanced Micro Devices, Inc. |
| GPU Specs | 20 CU, 2900 MHz, 120.00 GiB VRAM, FP64=yes |
| OpenCL Platform | AMD Accelerated Parallel Processing (OpenCL 2.1 AMD-APP.dbg (3686.0)) |
| OpenCL Driver / Device | `3686.0 (HSA1.1,LC)` / OpenCL 2.0 AMD-APP.dbg (3686.0) |
| PCI Display Adapters | Advanced Micro Devices, Inc. [AMD/ATI] Strix Halo [Radeon Graphics / Radeon 8050S Graphics / Radeon 8060S Graphics] (rev c1) |
| Build | `Release` (`/usr/bin/c++`, generator `Ninja`) |

## Benchmark Results

Timings are medians across measured runs (`Render` is full wall time including scheduler preview tonemaps & readbacks; `Kernel` is the sum of GPU kernel batch times; `1st Sample` is time to first 1-sample preview).

| Case | Res | Mode | Prec | Iter | Samples (Q) | Compile (ms) | 1st Sample (ms) | Render (s) | Kernel (s) | ms/Sample | Mpix·smp/s | Mean Luma |
| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `buddha_test` | 1280x720 | Flame (Gaussian) | fp32 | 1000 | 1597 (Q16) | 7.7 | 4.0 | **0.800** | 0.796 | 0.50 | 1839.2 | 0.3917 |
| `fast_hq_mb` | 1280x720 | Escape Time | fp32 | 100 | 6765 (Q19) | 5.8 | 2.1 | **0.495** | 0.490 | 0.07 | 12601.4 | 0.6452 |
| `high_iter_gnarls` | 1280x720 | Escape Time | fp32 | 4000 | 21 (Q7) | 8.1 | 127.3 | **2.642** | 2.636 | 125.79 | 7.3 | 0.3359 |
| `low_iter_gnarls` | 1280x720 | Escape Time | fp32 | 15 | 377 (Q13) | 17.7 | 3.0 | **0.199** | 0.195 | 0.53 | 1745.8 | 0.3286 |
| `slow` | 1280x720 | Flame (Gaussian) | fp64 | 100 | 89 (Q10) | 15.8 | 4.4 | **0.123** | 0.121 | 1.39 | 665.1 | 0.0836 |
| `slower` | 1280x720 | Flame (Gaussian) | fp64 | 1000 | 89 (Q10) | 7.2 | 11.6 | **0.638** | 0.633 | 7.17 | 128.6 | 0.0076 |
| `slowest` | 1280x720 | Flame (Gaussian) | fp64 | 5000 | 3 (Q3) | 7.5 | 36.4 | **0.101** | 0.099 | 33.66 | 27.4 | 0.0027 |
| **Total (7/7 ok)** | | | | | | **69.9** | | **4.998** | **4.971** | | | |

## Case Details & Run Spread

| Case | Formula | Outside / Inside | Lane Refill | Previews | Render Min / Med / Max (s) | Non-finite px |
| --- | --- | --- | --- | ---: | --- | ---: |
| `buddha_test` | `mandelbrot.cl` | `buddha.cl` / `buddha.cl` | yes | 6 | 0.792 / 0.800 / 0.803 | 0 |
| `fast_hq_mb` | `mandelbrot.cl` | `by_iteration.cl` / `gaussian_integer.cl` | no | 6 | 0.494 / 0.495 / 0.496 | 0 |
| `high_iter_gnarls` | `gnarl_switch4scaleD.cl` | `by_iteration.cl` / `dist.cl` | no | 6 | 2.638 / 2.642 / 2.665 | 0 |
| `low_iter_gnarls` | `gnarl_switch4scaleD.cl` | `by_iteration.cl` / `dist.cl` | no | 4 | 0.198 / 0.199 / 0.199 | 0 |
| `slow` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 3 | 0.123 / 0.123 / 0.124 | 0 |
| `slower` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 6 | 0.638 / 0.638 / 0.641 | 0 |
| `slowest` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 2 | 0.101 / 0.101 / 0.103 | 0 |
