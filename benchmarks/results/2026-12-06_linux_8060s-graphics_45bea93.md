# GPUtopia2 Benchmark Report

- **Date (UTC):** 2026-12-06 11:52:00 UTC
- **Commit:** `45bea93` on `master` (dirty) — Use direct native FP32 trig, minimax fast_atan2, hoisted pixel Jacobian, and gnarl_xform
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
| `buddha_test` | 1280x720 | Flame (Gaussian) | fp32 | 1000 | 1597 (Q16) | 8.3 | 3.8 | **0.610** | 0.606 | 0.38 | 2412.4 | 0.3917 |
| `fast_hq_mb` | 1280x720 | Escape Time | fp32 | 100 | 6765 (Q19) | 5.8 | 1.8 | **0.452** | 0.447 | 0.07 | 13800.6 | 0.6452 |
| `high_iter_gnarls` | 1280x720 | Escape Time | fp32 | 4000 | 21 (Q7) | 9.0 | 76.3 | **1.627** | 1.621 | 77.46 | 11.9 | 0.3359 |
| `low_iter_gnarls` | 1280x720 | Escape Time | fp32 | 15 | 377 (Q13) | 16.1 | 2.5 | **0.123** | 0.121 | 0.33 | 2816.0 | 0.3286 |
| `slow` | 1280x720 | Flame (Gaussian) | fp64 | 100 | 89 (Q10) | 15.7 | 4.4 | **0.123** | 0.121 | 1.39 | 664.5 | 0.0836 |
| `slower` | 1280x720 | Flame (Gaussian) | fp64 | 1000 | 89 (Q10) | 9.0 | 11.6 | **0.638** | 0.634 | 7.17 | 128.6 | 0.0076 |
| `slowest` | 1280x720 | Flame (Gaussian) | fp64 | 5000 | 3 (Q3) | 7.3 | 36.5 | **0.101** | 0.100 | 33.71 | 27.3 | 0.0027 |
| **Total (7/7 ok)** | | | | | | **71.3** | | **3.674** | **3.649** | | | |

## Case Details & Run Spread

| Case | Formula | Outside / Inside | Lane Refill | Previews | Render Min / Med / Max (s) | Non-finite px |
| --- | --- | --- | --- | ---: | --- | ---: |
| `buddha_test` | `mandelbrot.cl` | `buddha.cl` / `buddha.cl` | yes | 6 | 0.605 / 0.610 / 0.611 | 0 |
| `fast_hq_mb` | `mandelbrot.cl` | `by_iteration.cl` / `gaussian_integer.cl` | no | 6 | 0.452 / 0.452 / 0.453 | 0 |
| `high_iter_gnarls` | `gnarl_switch4scaleD.cl` | `by_iteration.cl` / `dist.cl` | no | 6 | 1.626 / 1.627 / 1.631 | 0 |
| `low_iter_gnarls` | `gnarl_switch4scaleD.cl` | `by_iteration.cl` / `dist.cl` | no | 3 | 0.122 / 0.123 / 0.124 | 0 |
| `slow` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 3 | 0.122 / 0.123 / 0.124 | 0 |
| `slower` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 6 | 0.634 / 0.638 / 0.644 | 0 |
| `slowest` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 2 | 0.101 / 0.101 / 0.102 | 0 |
