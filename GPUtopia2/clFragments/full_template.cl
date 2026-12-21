//@__DOUBLE
//@__MODE
//@__LANE_REFILL
#if defined(FLAME) && defined(FLAME_ACCUM_UINT64)
#pragma OPENCL EXTENSION cl_khr_int64_base_atomics : enable
#endif
#ifdef USE_DOUBLE
typedef double real;
typedef double2 real2;
typedef double4 real4;
#else
typedef float real;
typedef float2 real2;
typedef float4 real4;

// Fast hardware FP32 transcendentals (0 branches): avoids OpenCL's ~150-instruction
// Payne-Hanek software trig and IEEE sqrt refinement in FP32 kernels while leaving
// FP64 mode untouched.
inline float __attribute__((overloadable)) _fast_sincos_f(const float x, __private float* c)
{
    *c = native_cos(x);
    return native_sin(x);
}
inline float2 __attribute__((overloadable)) _fast_sincos_f(const float2 x, __private float2* c)
{
    *c = native_cos(x);
    return native_sin(x);
}
#define sin(x) native_sin(x)
#define cos(x) native_cos(x)
#define sincos(x, c) _fast_sincos_f((x), (c))
#define sqrt(x) native_sqrt(x)
#endif

//@__COLORING
//@__AA
//@__COMPLEX
//@__funcSpecializations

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

inline float2 revert_complex_coordinates_f(const real2 z, const real2 center, const real2 rot_conj,
    const real2 inv_scale, const real2 half_img_m1)
{
    const float2 dz = convert_float2(z - center);
    const float2 row0 = (float2)((float)(rot_conj.x * inv_scale.x), (float)(-rot_conj.y * inv_scale.x));
    const float2 row1 = (float2)((float)(rot_conj.y * inv_scale.y), (float)(rot_conj.x * inv_scale.y));
    const float2 hm = convert_float2(half_img_m1);
    return floor((float2)(dot(dz, row0), dot(dz, row1)) + hm);
}

inline int2 revert_complex_coordinates_fast(const real2 z, const real2 center, const real2 rot_conj,
    const real2 inv_scale, const real2 half_img_m1)
{
    return convert_int2(revert_complex_coordinates_f(z, center, rot_conj, inv_scale, half_img_m1));
}

__kernel void computeLoop(
    const int2 image_size,             // 0:  image sizeX, image sizeY
    const real4 complex_subplane,      // 1:  {centerX, centerY, width, width / aspectRatio}
    const real2 rot,                   // 2:  complex rotation
    const int3 sampling,               // 3:  {sampleStart, sampleEnd, nSamplesTotal}
    const int maxIterations,           // 4:  maxIterations
    const float bailout,               // 5:  bailout value
    const int nColors,                 // 6:  colors in gradient
    __constant const float4* gradient, // 7:  pre-linearized premultiplied gradient in [0, 1]
#ifdef FLAME
#ifdef FLAME_ACCUM_UINT64
    __global ulong* colorsRGBA,        // 8:  output RGBA (65536x fixed-point)
#else
    __global uint* colorsRGBA,         // 8:  output RGBA (256x fixed-point)
#endif
#else
    __global float* colorsRGBA,        // 8:  output RGBA (premultiplied linear float)
#endif
    const int flamePointSelection_arg, // 9: discard points, used for flame
    const int flameWarmup,             // 10: warmup before splatting flame samples
    const int mode_arg,                // 11: mode (0 = escape time, 1 = flame)
    const int3 band_info,              // 12: {firstTileRow, tileRowCount, tileRowStride} (8 rows/tile-row)
    const float2 gradient_shift,       // 13: {insideShift, outsideShift} in [0, 1)
    const int2 transfer_func_arg,      // 14: {insideTransfer, outsideTransfer}
    const float4 inside_solid_color,   // 15: premultiplied linear RGBA for inside solid color
    const float4 outside_solid_color,  // 16: premultiplied linear RGBA for outside solid color
    const float2 color_density,        // 17: {insideColorDensity, outsideColorDensity}
    const float4 mapping_solid_color   // 18: premultiplied linear RGBA for masked mappings
//@__kernelArguments)
{
#ifdef SPEC_FLAME_POINT_SELECTION
    const int flamePointSelection = SPEC_FLAME_POINT_SELECTION;
#else
    const int flamePointSelection = flamePointSelection_arg;
#endif
#ifdef SPEC_FRACTAL_MODE
    const int mode = SPEC_FRACTAL_MODE;
#else
    const int mode = mode_arg;
#endif
#ifndef SPEC_CALC_PURPOSE
#define SPEC_CALC_PURPOSE 0
#endif
    const int calcPurpose = SPEC_CALC_PURPOSE;
#ifdef SPEC_INSIDE_TRANSFER
    const int insideTransfer = SPEC_INSIDE_TRANSFER;
#else
    const int insideTransfer = transfer_func_arg.x;
#endif
#ifdef SPEC_OUTSIDE_TRANSFER
    const int outsideTransfer = SPEC_OUTSIDE_TRANSFER;
#else
    const int outsideTransfer = transfer_func_arg.y;
#endif
//@__enumSpecializations
    const int sample_count = sampling.y - sampling.x;
    const int offset_fac = min(1, sampling.z - 1);
    const float inv_max_iter = 1.f / (float)maxIterations;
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
    const float2 gauss_col0 = (float2)((float)(gaussian_sigma * px_scale.x * rot.x), (float)(gaussian_sigma * px_scale.x * rot.y));
    const float2 gauss_col1 = (float2)((float)(-gaussian_sigma * px_scale.y * rot.y), (float)(gaussian_sigma * px_scale.y * rot.x));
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
    __local uint wgNext;
    if (get_local_id(0) == 0)
        wgNext = 0u;
    barrier(CLK_LOCAL_MEM_FENCE);

    const ulong bandSlots = (ulong)(band_info.y << 3) * (ulong)image_size.x;
    const int chunk_size = max(1, min(sample_count, 8));
    const uint chunks_per_pixel = (uint)((sample_count + chunk_size - 1) / chunk_size);
    const ulong totalChunks = bandSlots * (ulong)chunks_per_pixel;
    const ulong numGroups = (ulong)get_num_groups(0);
    const ulong gid = (ulong)get_group_id(0);
    const ulong groupStart = (totalChunks * gid) / numGroups;
    const ulong groupEnd = (totalChunks * (gid + 1ul)) / numGroups;
    const uint groupCount = (uint)(groupEnd - groupStart);
    const int totalPixels = image_size.x * image_size.y;
    const int bandBasePixel = (band_info.x << 3) * image_size.x;

    bool active = false;
    bool splatting = false;
    bool bailedOut = false;
    int iter = 0;
    int pixelIdx = 0;
    int x = 0;
    int y = 0;
    int s_cur = 0;
    int s_end = 0;
    ulong2 r2_state = (ulong2)(0ul, 0ul);
    real2 z0 = (real2)((real)0, (real)0);
//@__formulaInitDecls
//@__coloringInsideInitDecls
//@__coloringOutsideInitDecls

    while (true)
    {
        if (!active)
        {
            bool gotWork = false;
            if (s_cur < s_end)
            {
                gotWork = true;
            }
            else
            {
                while (true)
                {
                    const uint localIdx = atomic_add(&wgNext, 1u);
                    if (localIdx >= groupCount)
                        break;
                    const ulong chunkIdx = groupStart + (ulong)localIdx;
                    uint pSlot;
                    if (chunks_per_pixel == 1u)
                    {
                        pSlot = (uint)chunkIdx;
                        s_cur = sampling.x;
                        s_end = sampling.y;
                    }
                    else if (totalChunks <= 0xFFFFFFFFul)
                    {
                        const uint c32 = (uint)chunkIdx;
                        pSlot = c32 / chunks_per_pixel;
                        const int cIdx = (int)(c32 - pSlot * chunks_per_pixel);
                        s_cur = sampling.x + cIdx * chunk_size;
                        s_end = min(sampling.y, s_cur + chunk_size);
                    }
                    else
                    {
                        const ulong p64 = chunkIdx / (ulong)chunks_per_pixel;
                        pSlot = (uint)p64;
                        const int cIdx = (int)(chunkIdx - p64 * (ulong)chunks_per_pixel);
                        s_cur = sampling.x + cIdx * chunk_size;
                        s_end = min(sampling.y, s_cur + chunk_size);
                    }
                    if (band_info.z == 1)
                    {
                        pixelIdx = bandBasePixel + (int)pSlot;
                        if (pixelIdx >= totalPixels)
                            continue;
                        if (mode != 2)
                        {
                            const int row = pixelIdx / image_size.x;
                            x = pixelIdx - row * image_size.x;
                            y = (image_size.y - 1) - row;
                        }
                    }
                    else
                    {
                        const int localY = (int)(pSlot / (uint)image_size.x);
                        x = (int)(pSlot - (uint)localY * (uint)image_size.x);
                        const int localTileRow = localY >> 3;
                        const int ty = localY & 7;
                        const int seqTileRow = band_info.x + localTileRow;
                        const int tileRow = (int)(((uint)seqTileRow * (uint)band_info.z) % (uint)numTileRows);
                        const int row = (tileRow << 3) + ty;
                        if (row >= image_size.y)
                            continue;
                        pixelIdx = row * image_size.x + x;
                        y = (image_size.y - 1) - row;
                    }
                    if (need_r2)
                        r2_state = R2_init((uint)pixelIdx, (uint)s_cur);
                    gotWork = true;
                    break;
                }
            }
            if (!gotWork)
                break;
            s_cur++;
            if (mode == 2)
            {
                const float2 g = gaussian_tent_f(R2_from_state_f(r2_state));
                r2_state += (ulong2)(R2_STEP_X, R2_STEP_Y);
                const float2 off = gauss_col0 * g.x + gauss_col1 * g.y;
                z0 = (real2)((real)off.x, (real)off.y) + complex_subplane.xy;
            }
            else
            {
                real2 sample_position;
                if (need_r2)
                {
                    const real2 R2 = R2_from_state(r2_state);
                    r2_state += (ulong2)(R2_STEP_X, R2_STEP_Y);
                    sample_position = (real2)(x, y) + (real2)(tent(R2.x), tent(R2.y));
                }
                else
                {
                    sample_position = (real2)(x, y);
                }
                z0 = get_complex_coordinates_fast(sample_position, px_scale, half_span, complex_subplane.xy, rot);
            }
            bool mappingSolid = false;
            //@__mappingCode
            if (mappingSolid)
            {
                active = false;
                continue;
            }
//@__formulaInitAssigns
            if (flamePointSelection > 0)
            {
                splatting = false;
            }
            else
            {
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.x, gradient_shift.x, insideTransfer, inside_solid_color)
#define solidColor toColor4(inside_solid_color)
//@__coloringInsideInitAssigns
#undef solidColor
#undef getColor
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.y, gradient_shift.y, outsideTransfer, outside_solid_color)
#define solidColor toColor4(outside_solid_color)
//@__coloringOutsideInitAssigns
#undef solidColor
#undef getColor
                splatting = true;
            }
            iter = 0;
            bailedOut = false;
            active = true;
        }

        if (!splatting)
        {
            const int stepEnd = min(maxIterations, iter + 8);
            while (!bailedOut && iter < stepEnd)
            {
                //@__formulaLoop
                //@__bailout
                iter++;
            }
        }
        else
        {
            const int stepEnd = min(maxIterations, iter + 4);
            while (!bailedOut && iter < stepEnd)
            {
                //@__formulaLoop
                if (flamePointSelection != 1)
                {
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.x, gradient_shift.x, insideTransfer, inside_solid_color)
#define solidColor toColor4(inside_solid_color)
                    //@__coloringInsideLoop
#undef solidColor
#undef getColor
                }
                if (flamePointSelection != 2)
                {
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.y, gradient_shift.y, outsideTransfer, outside_solid_color)
#define solidColor toColor4(outside_solid_color)
                    //@__coloringOutsideLoop
#undef solidColor
#undef getColor
                }
                //@__bailout
                iter++;
            }
        }

        if (bailedOut || iter >= maxIterations)
        {
            if (!splatting)
            {
                const bool keep = bailedOut
                    ? (flamePointSelection == 1
#ifdef OUTSIDE_WARMUP_ONLY
                        && iter > flameWarmup
#endif
                      )
                    : (flamePointSelection == 2
#ifdef INSIDE_WARMUP_ONLY
                        && iter > flameWarmup
#endif
                      );
                if (keep)
                {
//@__formulaInitAssigns
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.x, gradient_shift.x, insideTransfer, inside_solid_color)
#define solidColor toColor4(inside_solid_color)
//@__coloringInsideInitAssigns
#undef solidColor
#undef getColor
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.y, gradient_shift.y, outsideTransfer, outside_solid_color)
#define solidColor toColor4(outside_solid_color)
//@__coloringOutsideInitAssigns
#undef solidColor
#undef getColor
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
                color4 outColor = (color4)(0);
                if (bailedOut)
                {
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.y, gradient_shift.y, outsideTransfer, outside_solid_color)
#define solidColor toColor4(outside_solid_color)
                    //@__coloringOutsideFinal
#undef solidColor
#undef getColor
                }
                else
                {
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.x, gradient_shift.x, insideTransfer, inside_solid_color)
#define solidColor toColor4(inside_solid_color)
                    //@__coloringInsideFinal
#undef solidColor
#undef getColor
                }
                if (any(outColor != (color4)(0)))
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
    // Hoist the per-pixel base coordinate, Jacobian columns, and R2 base hash
    // out of the sample loop so each sample only adds the subpixel jitter delta.
    const real2 pixel_center_z = get_complex_coordinates_fast((real2)(x, y), px_scale, half_span, complex_subplane.xy, rot);
    const real2 dx_z = (real2)(px_scale.x * rot.x, px_scale.x * rot.y);
    const real2 dy_z = (real2)(-px_scale.y * rot.y, px_scale.y * rot.x);
    ulong2 r2_state = need_r2 ? R2_init(pixelIdx, sampling.x) : (ulong2)(0ul, 0ul);
    // check if point is to be used
    {
        color4 outColor = (color4)(0);
        for (int s = sampling.x; s < sampling.y; s++)
        {
            real2 z0;
#ifdef FLAME
            if (mode == 2)
            {
                const float2 g = gaussian_tent_f(R2_from_state_f(r2_state));
                r2_state += (ulong2)(R2_STEP_X, R2_STEP_Y);
                const float2 off = gauss_col0 * g.x + gauss_col1 * g.y;
                z0 = (real2)((real)off.x, (real)off.y) + complex_subplane.xy;
            }
            else
#endif
            {
                if (need_r2)
                {
                    const real2 R2 = R2_from_state(r2_state);
                    r2_state += (ulong2)(R2_STEP_X, R2_STEP_Y);
                    z0 = pixel_center_z + dx_z * tent(R2.x) + dy_z * tent(R2.y);
                }
                else
                {
                    z0 = pixel_center_z;
                }
            }
            bool mappingSolid = false;
            //@__mappingCode
            if (mappingSolid)
            {
#ifndef FLAME
                outColor += toColor4(mapping_solid_color);
#endif
                continue;
            }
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
                use_point = bailedOut
                    ? (flamePointSelection == 1
#ifdef OUTSIDE_WARMUP_ONLY
                        && iter > flameWarmup
#endif
                      )
                    : (flamePointSelection == 2
#ifdef INSIDE_WARMUP_ONLY
                        && iter > flameWarmup
#endif
                      );
            }
#endif
            if (use_point)
            {
                int iter = 0;
                //@__formulaInit
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.x, gradient_shift.x, insideTransfer, inside_solid_color)
#define solidColor toColor4(inside_solid_color)
                //@__coloringInsideInit
#undef solidColor
#undef getColor
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.y, gradient_shift.y, outsideTransfer, outside_solid_color)
#define solidColor toColor4(outside_solid_color)
                //@__coloringOutsideInit
#undef solidColor
#undef getColor

                bool bailedOut = false;
                while (!bailedOut && iter < maxIterations)
                {
                    //@__formulaLoop
#ifdef FLAME
                    if (flamePointSelection != 1)
                    {
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.x, gradient_shift.x, insideTransfer, inside_solid_color)
#define solidColor toColor4(inside_solid_color)
                        //@__coloringInsideLoop
#undef solidColor
#undef getColor
                    }
                    if (flamePointSelection != 2)
                    {
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.y, gradient_shift.y, outsideTransfer, outside_solid_color)
#define solidColor toColor4(outside_solid_color)
                        //@__coloringOutsideLoop
#undef solidColor
#undef getColor
                    }
#else
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.x, gradient_shift.x, insideTransfer, inside_solid_color)
#define solidColor toColor4(inside_solid_color)
                    //@__coloringInsideLoop
#undef solidColor
#undef getColor
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.y, gradient_shift.y, outsideTransfer, outside_solid_color)
#define solidColor toColor4(outside_solid_color)
                    //@__coloringOutsideLoop
#undef solidColor
#undef getColor
#endif
                    //@__bailout
                    iter++;
                }
                if (bailedOut)
                {
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.y, gradient_shift.y, outsideTransfer, outside_solid_color)
#define solidColor toColor4(outside_solid_color)
                    //@__coloringOutsideFinal
#undef solidColor
#undef getColor
		        }
                else
                {
#define getColor(g, idx, n) getColorMapped((g), (idx), (n), color_density.x, gradient_shift.x, insideTransfer, inside_solid_color)
#define solidColor toColor4(inside_solid_color)
                    //@__coloringInsideFinal
#undef solidColor
#undef getColor
		        }
            }
        }
        if (any(outColor != (color4)(0)))
            setColor(colorsRGBA, outColor, pixelIdx);
    }
#endif
}


