# GPUtopia2 Benchmark Report

- **Date (UTC):** 2026-12-06 09:33:16 UTC
- **Commit:** `f9bb5eb` on `master` — Merge branch 'vibing' (headless benchmarks and RX 9070 XT results)
- **Run Config:** mode=`scheduler`, runs/case=`3`, warmup/case=`1`, device_warmup=`True`

## Machine, Hardware & OS

| Property | Value |
| --- | --- |
| Hostname | `strix-halo` |
| OS | CachyOS |
| Kernel / Arch | `Linux 7.3.7-2-cachyos (x86_64)` |
| CPU | AMD RYZEN AI MAX+ 395 w/ Radeon 8060S (16C / 32T) |
| System RAM | 124.44 GiB |
| OpenCL GPU | AMD Radeon 8060S Graphics (radeonsi, strix_halo, ACO, DRM 3.64, 7.3.7-2-cachyos) |
| GPU Vendor | AMD |
| GPU Specs | 40 CU, 2900 MHz, 121.00 GiB VRAM, FP64=yes |
| OpenCL Platform | rusticl (OpenCL 3.1) |
| OpenCL Driver / Device | `26.3.1-arch3.5` / OpenCL 3.1 |
| PCI Display Adapters | Advanced Micro Devices, Inc. [AMD/ATI] Strix Halo [Radeon Graphics / Radeon 8050S Graphics / Radeon 8060S Graphics] (rev c1) |
| Build | `RelWithDebInfo` (`/usr/bin/c++`, generator `Ninja`) |

## Benchmark Results

Timings are medians across measured runs (`Render` is full wall time including scheduler preview tonemaps & readbacks; `Kernel` is the sum of GPU kernel batch times; `1st Sample` is time to first 1-sample preview).

| Case | Res | Mode | Prec | Iter | Samples (Q) | Compile (ms) | 1st Sample (ms) | Render (s) | Kernel (s) | ms/Sample | Mpix·smp/s | Mean Luma |
| --- | --- | --- | --- | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: | ---: |
| `buddha_test` | 1280x720 | Flame (Gaussian) | fp32 | 1000 | 1597 (Q16) | 22.5 | 8.9 | **2.860** | 2.836 | 1.79 | 514.7 | 0.3915 |
| `fast_hq_mb` | 1280x720 | Escape Time | fp32 | 100 | 6765 (Q19) | 16.6 | 4.3 | **1.010** | 0.998 | 0.15 | 6175.9 | 0.6452 |
| `high_iter_gnarls` | 1280x720 | Escape Time | fp32 | 4000 | 21 (Q7) | 39.8 | 360.4 | **7.357** | 7.334 | 350.34 | 2.6 | 0.3359 |
| `low_iter_gnarls` | 1280x720 | Escape Time | fp32 | 15 | 377 (Q13) | 29.2 | 5.2 | **0.520** | 0.509 | 1.38 | 668.3 | 0.3286 |
| `slow` | 1280x720 | Flame (Gaussian) | fp64 | 100 | 89 (Q10) | 98.4 | 7.8 | **0.307** | 0.299 | 3.44 | 267.6 | 0.0835 |
| `slower` | 1280x720 | Flame (Gaussian) | fp64 | 1000 | 89 (Q10) | 10.6 | 24.2 | **1.414** | 1.400 | 15.89 | 58.0 | 0.0076 |
| `slowest` | 1280x720 | Flame (Gaussian) | fp64 | 5000 | 3 (Q3) | 10.5 | 79.8 | **0.221** | 0.215 | 73.56 | 12.5 | 0.0026 |
| **Total (7/7 ok)** | | | | | | **227.6** | | **13.688** | **13.591** | | | |

## Case Details & Run Spread

| Case | Formula | Outside / Inside | Lane Refill | Previews | Render Min / Med / Max (s) | Non-finite px |
| --- | --- | --- | --- | ---: | --- | ---: |
| `buddha_test` | `mandelbrot.cl` | `buddha.cl` / `buddha.cl` | yes | 9 | 2.658 / 2.860 / 2.873 | 0 |
| `fast_hq_mb` | `mandelbrot.cl` | `by_iteration.cl` / `gaussian_integer.cl` | no | 6 | 1.009 / 1.010 / 1.013 | 0 |
| `high_iter_gnarls` | `gnarl_switch4scaleD.cl` | `by_iteration.cl` / `dist.cl` | no | 10 | 7.347 / 7.357 / 7.375 | 0 |
| `low_iter_gnarls` | `gnarl_switch4scaleD.cl` | `by_iteration.cl` / `dist.cl` | no | 6 | 0.517 / 0.520 / 0.521 | 0 |
| `slow` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 5 | 0.304 / 0.307 / 0.309 | 0 |
| `slower` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 7 | 1.411 / 1.414 / 1.423 | 0 |
| `slowest` | `burningship.cl` | `buddha.cl` / `buddha.cl` | yes | 3 | 0.218 / 0.221 / 0.226 | 0 |
