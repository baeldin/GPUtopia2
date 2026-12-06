# GPUtopia2 Benchmark Report

- **Date (UTC):** 2026-12-06 11:07:15 UTC
- **Commit:** `b408cc0` on `vibing` (dirty) — Add Linux RX 9070 XT benchmark results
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
| `buddha_test` | 1280x720 | Flame (Gaussian) | fp32 | 1000 | 1597 (Q16) | 140.1 | 5.1 | **1.448** | 1.442 | 0.91 | 1016.4 | 0.3916 |
| `fast_hq_mb` | 1280x720 | Escape Time | fp32 | 100 | 6765 (Q19) | 13.0 | 2.3 | **1.302** | 1.295 | 0.19 | 4788.5 | 0.6452 |
| `high_iter_gnarls` | 1280x720 | Escape Time | fp32 | 4000 | 21 (Q7) | 316.2 | 450.0 | **9.414** | 9.403 | 448.30 | 2.1 | 0.3359 |
| `low_iter_gnarls` | 1280x720 | Escape Time | fp32 | 15 | 377 (Q13) | 10.3 | 3.7 | **0.658** | 0.653 | 1.75 | 527.8 | 0.3286 |
| `slow` | 1280x720 | Flame (Gaussian) | fp64 | 100 | 89 (Q10) | 245.8 | 5.4 | **0.258** | 0.254 | 2.90 | 318.3 | 0.0835 |
| `slower` | 1280x720 | Flame (Gaussian) | fp64 | 1000 | 89 (Q10) | 8.0 | 17.7 | **1.227** | 1.222 | 13.79 | 66.8 | 0.0076 |
| `slowest` | 1280x720 | Flame (Gaussian) | fp64 | 5000 | 3 (Q3) | 8.1 | 58.2 | **0.168** | 0.166 | 55.98 | 16.5 | 0.0025 |
| **Total (7/7 ok)** | | | | | | **741.6** | | **14.475** | **14.435** | | | |

## Case Details & Run Spread

| Case | Formula | Outside / Inside | Lane Refill | Previews | Render Min / Med / Max (s) | Non-finite px |
| --- | --- | --- | --- | ---: | --- | ---: |
| `buddha_test` | `mandelbrot.cl` | `buddha.cl` / `buddha.cl` | yes | 7 | 1.438 / 1.448 / 1.449 | 0 |
| `fast_hq_mb` | `mandelbrot.cl` | `by_iteration.cl` / `gaussian_integer.cl` | no | 7 | 1.300 / 1.302 / 1.305 | 0 |
| `high_iter_gnarls` | `gnarl_switch4scaleD.cl` | `by_iteration.cl` / `dist.cl` | no | 10 | 9.394 / 9.414 / 9.431 | 0 |
| `low_iter_gnarls` | `gnarl_switch4scaleD.cl` | `by_iteration.cl` / `dist.cl` | no | 6 | 0.654 / 0.658 / 0.665 | 0 |
| `slow` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 5 | 0.256 / 0.258 / 0.261 | 0 |
| `slower` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 7 | 1.227 / 1.227 / 1.232 | 0 |
| `slowest` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 3 | 0.158 / 0.168 / 0.169 | 0 |
