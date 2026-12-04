//@__DOUBLE
//@__MODE
//@__LANE_REFILL
#ifdef USE_DOUBLE
typedef double real;
typedef double2 real2;
typedef double4 real4;
#else
typedef float real;
typedef float2 real2;
typedef float4 real4;
#endif

//@__COLORING
//@__AA
//@__COMPLEX

//@__mappingFunctions
//@__formulaFunctions
//@__coloringInsideFunctions
//@__coloringOutsideFunctions

complex get_complex_coordinates(const real2 xy, const int2 img_size, const real4 cz, const real2 rot)
{
    complex z = (complex)(
        (xy.x / (real)img_size.x - (real)0.5) * cz.z, 
        (xy.y / (real)img_size.y - (real)0.5) * cz.w);
    z = cmul(z, rot);
    return z + cz.xy;
}

inline complex get_complex_coordinates_fast(const real2 xy, const real2 px_scale, const real2 half_span, const real2 center, const real2 rot)
{
    return cmul(xy * px_scale - half_span, rot) + center;
}

int2 revert_complex_coordinates(const real2 z, const int2 img_size, const real4 cz, const real2 rot)
{
    complex z_tmp = z - cz.xy;
    z_tmp = cmul(z_tmp, conj(rot));
    return (int2)(
        floor((z_tmp.x / cz.z + (real)0.5) * (img_size.x - 1)),
        floor((z_tmp.y / cz.w + (real)0.5) * (img_size.y - 1)));
}

inline int2 revert_complex_coordinates_fast(const real2 z, const real2 center, const real2 rot_conj,
    const real2 inv_scale, const real2 half_img_m1)
{
    const complex z_tmp = cmul(z - center, rot_conj);
    return convert_int2(floor(z_tmp * inv_scale + half_img_m1));
}

__kernel void computeLoop(
    const int2 image_size,             // 0:  image sizeX, image sizeY
    const real4 complex_subplane,      // 1:  {centerX, centerY, width, width / aspectRatio}
    const real2 rot,                   // 2:  complex rotation
    const int3 sampling,               // 3:  {sampleStart, sampleEnd, nSamplesTotal}
    const int maxIterations,           // 4:  maxIterations
    const float bailout,               // 5:  bailout value
    const int nColors,                 // 6:  colors in gradient
    __constant const float4* gradient, // 7:  pre-linearized gradient scaled by 256
#ifdef FLAME
    __global atomic_uint* colorsRGBA,  // 8:  output R
#else
    __global uint* colorsRGBA,  // 8:  output R
#endif
    const int flamePointSelection,     // 9: discard points, used for flame
    const int flameWarmup,             // 10: warmup before splatting flame samples
    const int mode,                    // 11: mode (0 = escape time, 1 = flame)
    const int3 band_info,              // 12: {firstTileRow, tileRowCount, tileRowStride} (8 rows/tile-row)
//@__kernelArguments)
{
//@__enumSpecializations
    const int sample_count = sampling.y - sampling.x;
    const int offset_fac = min(1, sampling.z - 1);
    const real2 px_scale = (real2)(complex_subplane.z / (real)image_size.x, complex_subplane.w / (real)image_size.y);
    const real2 half_span = (real2)(complex_subplane.z * (real)0.5, complex_subplane.w * (real)0.5);
    const real2 rot_conj = conj(rot);
    const real2 inv_cz_scale = (real2)((real)(image_size.x - 1) / complex_subplane.z, (real)(image_size.y - 1) / complex_subplane.w);
    const real2 half_img_m1 = (real2)((real)0.5 * (real)(image_size.x - 1), (real)0.5 * (real)(image_size.y - 1));
    const int numTileRows = (image_size.y + 7) >> 3;
#ifdef FLAME
    // Precompute gaussian sampling parameters for mode 2
    // sigma = image diagonal in pixels (which equals diagonal in complex space,
    // since the pixel-to-complex scale is uniform)
    const real gaussian_sigma = sqrt((real)(image_size.x * image_size.x + image_size.y * image_size.y));
    const real2 image_center_px = (real2)(image_size.x * (real)0.5, image_size.y * (real)0.5);
#endif
    const bool need_r2 = (offset_fac != 0)
#ifdef FLAME
        || (mode == 2)
#endif
        ;

#ifdef USE_LANE_REFILL
    // Persistent workgroup-local lane refill for flame mode: each workgroup
    // owns a slice of this band's sample-items and refills finished lanes via
    // on-chip LDS atomics, eliminating SIMT idle time when trapped interior
    // orbits share a wave with fast-escaping orbits.
    __local atomic_uint wgNext;
    if (get_local_id(0) == 0)
        atomic_init(&wgNext, 0u);
    barrier(CLK_LOCAL_MEM_FENCE);

    const ulong bandSlots = (ulong)(band_info.y << 3) * (ulong)image_size.x;
    const ulong totalWork = bandSlots * (ulong)sample_count;
    const ulong numGroups = (ulong)get_num_groups(0);
    const ulong gid = (ulong)get_group_id(0);
    const ulong groupStart = (totalWork * gid) / numGroups;
    const ulong groupEnd = (totalWork * (gid + 1ul)) / numGroups;
    const uint groupCount = (uint)(groupEnd - groupStart);

    bool active = false;
    bool splatting = false;
    bool bailedOut = false;
    int iter = 0;
    int pixelIdx = 0;
    int x = 0;
    int y = 0;
    real2 z0 = (real2)((real)0, (real)0);
//@__formulaInitDecls
//@__coloringInsideInitDecls
//@__coloringOutsideInitDecls

    while (true)
    {
        if (!active)
        {
            bool gotWork = false;
            while (true)
            {
                const uint localIdx = atomic_fetch_add_explicit(&wgNext, 1u, memory_order_relaxed, memory_scope_work_group);
                if (localIdx >= groupCount)
                    break;
                const ulong workIdx = groupStart + (ulong)localIdx;
                uint pSlot;
                int s;
                if (sample_count == 1)
                {
                    pSlot = (uint)workIdx;
                    s = sampling.x;
                }
                else if (totalWork <= 0xFFFFFFFFul)
                {
                    const uint w32 = (uint)workIdx;
                    pSlot = w32 / (uint)sample_count;
                    s = sampling.x + (int)(w32 - pSlot * (uint)sample_count);
                }
                else
                {
                    const ulong p64 = workIdx / (ulong)sample_count;
                    pSlot = (uint)p64;
                    s = sampling.x + (int)(workIdx - p64 * (ulong)sample_count);
                }
                const int localY = (int)(pSlot / (uint)image_size.x);
                x = (int)(pSlot - (uint)localY * (uint)image_size.x);
                const int localTileRow = localY >> 3;
                const int ty = localY & 7;
                const int seqTileRow = band_info.x + localTileRow;
                const int tileRow = (band_info.z == 1)
                    ? seqTileRow
                    : (int)(((uint)seqTileRow * (uint)band_info.z) % (uint)numTileRows);
                const int row = (tileRow << 3) + ty;
                if (row >= image_size.y)
                    continue;
                pixelIdx = row * image_size.x + x;
                y = (image_size.y - 1) - row;
                real2 sample_position;
                if (need_r2)
                {
                    const real2 R2 = R2_offset((uint)pixelIdx, (uint)s);
                    if (mode == 2)
                        sample_position = image_center_px + gaussian_sigma * gaussian_tent(R2);
                    else
                        sample_position = (real2)(x, y) + (real2)(tent(R2.x), tent(R2.y));
                }
                else
                {
                    sample_position = (real2)(x, y);
                }
                z0 = get_complex_coordinates_fast(sample_position, px_scale, half_span, complex_subplane.xy, rot);
                //@__mappingCode
//@__formulaInitAssigns
                if (flamePointSelection > 0)
                {
                    splatting = false;
                }
                else
                {
//@__coloringInsideInitAssigns
//@__coloringOutsideInitAssigns
                    splatting = true;
                }
                iter = 0;
                bailedOut = false;
                gotWork = true;
                break;
            }
            if (!gotWork)
                break;
            active = true;
        }

        if (iter < maxIterations)
        {
            //@__formulaLoop
            if (splatting)
            {
                if (flamePointSelection != 1)
                {
                    //@__coloringInsideLoop
                }
                if (flamePointSelection != 2)
                {
                    //@__coloringOutsideLoop
                }
            }
            //@__bailout
            iter++;
        }

        if (bailedOut || iter >= maxIterations)
        {
            if (!splatting)
            {
                const bool keep = bailedOut ? (flamePointSelection == 1) : (flamePointSelection == 2);
                if (keep)
                {
//@__formulaInitAssigns
//@__coloringInsideInitAssigns
//@__coloringOutsideInitAssigns
                    iter = 0;
                    bailedOut = false;
                    splatting = true;
                }
                else
                {
                    active = false;
                }
            }
            else
            {
                int4 outColor = (int4)(0);
                if (bailedOut)
                {
                    //@__coloringOutsideFinal
                }
                else
                {
                    //@__coloringInsideFinal
                }
                if (any(outColor != 0))
                    setColor(colorsRGBA, outColor, pixelIdx);
                active = false;
            }
        }
    }
#else
    // 2D 8x8 work-groups give compact 8x4 waves for lower divergence and
    // 128-byte coalesced writes, with zero integer division for (x, row).
    const int x = (int)get_global_id(0);
    const int localY = (int)get_global_id(1);
    const int localTileRow = localY >> 3;
    const int ty = localY & 7;
    const int seqTileRow = band_info.x + localTileRow;
    const int tileRow = (band_info.z == 1)
        ? seqTileRow
        : (int)(((uint)seqTileRow * (uint)band_info.z) % (uint)numTileRows);
    const int row = (tileRow << 3) + ty;
    if (x >= image_size.x || row >= image_size.y)
        return;
    const int pixelIdx = row * image_size.x + x;
    const int y = (image_size.y - 1) - row;
    bool use_point = true;
    // Hoist the per-pixel R2 base hash out of the sample loop; skip entirely
    // when single-sample escape time / non-gaussian flame needs no jitter.
    ulong2 r2_state = need_r2 ? R2_init(pixelIdx, sampling.x) : (ulong2)(0ul, 0ul);
    // check if point is to be used
    {
        int4 outColor = { 0, 0, 0, 0 };
        for (int s = sampling.x; s < sampling.y; s++)
        {
            real2 sample_position;
            if (need_r2)
            {
                const real2 R2 = R2_from_state(r2_state);
                r2_state += (ulong2)(R2_STEP_X, R2_STEP_Y);
#ifdef FLAME
                if (mode == 2)
                {
                    // Gaussian importance sampling: sample from a single gaussian
                    // centered on the image, with sigma = image diagonal length
                    sample_position = image_center_px + gaussian_sigma * gaussian_tent(R2);
                }
                else
                {
                    sample_position = (real2)(x, y) + (real2)(tent(R2.x), tent(R2.y));
                }
#else
                sample_position = (real2)(x, y) + (real2)(tent(R2.x), tent(R2.y));
#endif
            }
            else
            {
                sample_position = (real2)(x, y);
            }
            real2 z0 = get_complex_coordinates_fast(sample_position, px_scale, half_span, complex_subplane.xy, rot);
            //@__mappingCode
#ifdef FLAME
            if (flamePointSelection > 0)
            {
                int iter = 0;
                //@__formulaInit
                bool bailedOut = false;
                while (!bailedOut && iter < maxIterations)
                {
                    //@__formulaLoop
                    //@__bailout
                    iter++;
                }
                use_point = bailedOut ? (flamePointSelection == 1) : (flamePointSelection == 2);
            }
#endif
            if (use_point)
            {
                int iter = 0;
                //@__formulaInit
                //@__coloringInsideInit
                //@__coloringOutsideInit

                bool bailedOut = false;
                while (!bailedOut && iter < maxIterations)
                {
                    //@__formulaLoop
#ifdef FLAME
                    if (flamePointSelection != 1)
                    {
                        //@__coloringInsideLoop
                    }
                    if (flamePointSelection != 2)
                    {
                        //@__coloringOutsideLoop
                    }
#else
                    //@__coloringInsideLoop
                    //@__coloringOutsideLoop
#endif
                    //@__bailout
                    iter++;
                }
                if (bailedOut)
                {
                    //@__coloringOutsideFinal
		        }
                else
                {
                    //@__coloringInsideFinal
		        }
            }
        }
        if (any(outColor != 0))
            setColor(colorsRGBA, outColor, pixelIdx);
    }
#endif
}


