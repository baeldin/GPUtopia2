//@__DOUBLE
//@__MODE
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
    // 2D 8x8 work-groups give compact 8x4 waves for lower divergence and
    // 128-byte coalesced writes, with zero integer division for (x, row).
    const int x = (int)get_global_id(0);
    const int localY = (int)get_global_id(1);
    const int localTileRow = localY >> 3;
    const int ty = localY & 7;
    const int seqTileRow = band_info.x + localTileRow;
    const int numTileRows = (image_size.y + 7) >> 3;
    const int tileRow = (band_info.z == 1)
        ? seqTileRow
        : (int)(((uint)seqTileRow * (uint)band_info.z) % (uint)numTileRows);
    const int row = (tileRow << 3) + ty;
    if (x >= image_size.x || row >= image_size.y)
        return;
    const int pixelIdx = row * image_size.x + x;
    const int y = (image_size.y - 1) - row;
    const int sample_count = sampling.y - sampling.x;
    const int offset_fac = min(1, sampling.z - 1);
    const real2 px_scale = (real2)(complex_subplane.z / (real)image_size.x, complex_subplane.w / (real)image_size.y);
    const real2 half_span = (real2)(complex_subplane.z * (real)0.5, complex_subplane.w * (real)0.5);
    const real2 rot_conj = conj(rot);
    const real2 inv_cz_scale = (real2)((real)(image_size.x - 1) / complex_subplane.z, (real)(image_size.y - 1) / complex_subplane.w);
    const real2 half_img_m1 = (real2)((real)0.5 * (real)(image_size.x - 1), (real)0.5 * (real)(image_size.y - 1));
    bool use_point = true;
#ifdef FLAME
    // Precompute gaussian sampling parameters for mode 2
    // sigma = image diagonal in pixels (which equals diagonal in complex space,
    // since the pixel-to-complex scale is uniform)
    const real gaussian_sigma = sqrt((real)(image_size.x * image_size.x + image_size.y * image_size.y));
    const real2 image_center_px = (real2)(image_size.x * (real)0.5, image_size.y * (real)0.5);
#endif
    // Hoist the per-pixel R2 base hash out of the sample loop; skip entirely
    // when single-sample escape time / non-gaussian flame needs no jitter.
    const bool need_r2 = (offset_fac != 0)
#ifdef FLAME
        || (mode == 2)
#endif
        ;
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
            const real2 z0 = get_complex_coordinates_fast(sample_position, px_scale, half_span, complex_subplane.xy, rot);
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
}


