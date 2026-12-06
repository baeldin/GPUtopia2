# GPUtopia2 Benchmark Report

- **Date (UTC):** 2026-12-06 11:41:00 UTC
- **Commit:** `fbd974a` on `master` (dirty) — Split flame lane-refill passes, add FMA csqr_add, and eliminate FP64 overhead in sampling and revert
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
| `buddha_test` | 1280x720 | Flame (Gaussian) | fp32 | 1000 | 1597 (Q16) | 7.8 | 3.8 | **1.059** | 1.054 | 0.66 | 1389.4 | 0.3916 |
| `fast_hq_mb` | 1280x720 | Escape Time | fp32 | 100 | 6765 (Q19) | 6.9 | 2.2 | **0.499** | 0.493 | 0.07 | 12493.3 | 0.6452 |
| `high_iter_gnarls` | 1280x720 | Escape Time | fp32 | 4000 | 21 (Q7) | 17.8 | 393.8 | **8.162** | 8.152 | 388.68 | 2.4 | 0.3359 |
| `low_iter_gnarls` | 1280x720 | Escape Time | fp32 | 15 | 377 (Q13) | 18.7 | 3.5 | **0.571** | 0.565 | 1.51 | 608.6 | 0.3286 |
| `slow` | 1280x720 | Flame (Gaussian) | fp64 | 100 | 89 (Q10) | 15.5 | 4.5 | **0.123** | 0.121 | 1.38 | 667.1 | 0.0836 |
| `slower` | 1280x720 | Flame (Gaussian) | fp64 | 1000 | 89 (Q10) | 7.1 | 11.7 | **0.647** | 0.642 | 7.27 | 126.7 | 0.0076 |
| `slowest` | 1280x720 | Flame (Gaussian) | fp64 | 5000 | 3 (Q3) | 11.6 | 36.2 | **0.100** | 0.099 | 33.39 | 27.6 | 0.0027 |
| **Total (7/7 ok)** | | | | | | **85.5** | | **11.162** | **11.126** | | | |

## Case Details & Run Spread

| Case | Formula | Outside / Inside | Lane Refill | Previews | Render Min / Med / Max (s) | Non-finite px |
| --- | --- | --- | --- | ---: | --- | ---: |
| `buddha_test` | `mandelbrot.cl` | `buddha.cl` / `buddha.cl` | yes | 7 | 1.055 / 1.059 / 1.063 | 0 |
| `fast_hq_mb` | `mandelbrot.cl` | `by_iteration.cl` / `gaussian_integer.cl` | no | 6 | 0.498 / 0.499 / 0.540 | 0 |
| `high_iter_gnarls` | `gnarl_switch4scaleD.cl` | `by_iteration.cl` / `dist.cl` | no | 10 | 8.139 / 8.162 / 8.177 | 0 |
| `low_iter_gnarls` | `gnarl_switch4scaleD.cl` | `by_iteration.cl` / `dist.cl` | no | 6 | 0.571 / 0.571 / 0.583 | 0 |
| `slow` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 3 | 0.121 / 0.123 / 0.124 | 0 |
| `slower` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 6 | 0.641 / 0.647 / 0.649 | 0 |
| `slowest` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 2 | 0.100 / 0.100 / 0.102 | 0 |
