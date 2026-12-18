float clampZeroToOne(const float x)
{
    return (x > 0.f) ? fmin(1.f, x) : 0.f;
}

float safePow(const float x, const float p)
{
    return (x > 0.f) ? pow(x, p) : 0.f;
}

__constant float a = 1.f / 12.92f;
__constant float b = 1.f / 1.055f;
#ifdef FLAME_ACCUM_UINT64
__constant float invFlameScale = 1.f / 65536.f;
#else
__constant float invFlameScale = 1.f / 256.f;
#endif
__constant float invGamma = 1.f / 2.4f;

float fsRGBtoLinear(const float x) {
    const float c = clampZeroToOne(x);
    return (c <= 0.04045f) ? c * a : pow((c + 0.055f) * b, 2.4f);
}

float flinearToSRGB(const float x) {
    const float c = clampZeroToOne(x);
    return (c <= 0.0031308f) ? c * 12.92f : 1.055f * pow(c, invGamma) - 0.055f;
}

// Smoothly blends x^(1/gamma) into a linear ramp below gammaThreshold
// (flam3 / Chaotica toe) so low-density noise is not amplified by the
// infinite slope of x^(1/gamma) at x = 0.
float applyGammaCurve(const float x, const float invGammaVal, const float gammaThresh)
{
    if (x <= 0.f)
        return 0.f;
    if (gammaThresh <= 0.f || x >= gammaThresh)
        return pow(x, invGammaVal);
    const float t = x / gammaThresh;
    const float threshVal = pow(gammaThresh, invGammaVal);
    return (1.f - t) * (t * threshVal) + t * pow(x, invGammaVal);
}

__kernel void imgProcessing(
    __global const uint4* inColorsRGBA, // 0 accumulated RGBA (float4 bit-pattern for escape time, fixed-point uint4/ulong4 for flame)
    const int inColorsDensityScale,    // 1 sample-count density normalization for flames
    __global half* outColors,          // 2 output half4 (RGBA16F) linear colors
    const int3 sampling,               // 3 sampling info
    const int mode,                    // 4 mode (0 = escape time, 1 = flame)
    const float brightness,            // 5 flame brightness
    const float gamma,                 // 6 flame gamma
    const float vibrancy,              // 7 flame vibrancy (unclamped)
    const int nPixels,                 // 8 number of pixels in the image
    const float gammaThreshold,        // 9 linear toe threshold for gamma curve
    const float highlightPower)        // 10 over-bright highlight roll-off (-1 legacy, 0 hue-clamp, >0 white)
{
    unsigned int i = get_global_id(0);
    // the global size is rounded up to a multiple of the work-group size
    if (i >= (unsigned int)nPixels)
        return;

    if (mode == 0)
    {
        // Escape time accumulates premultiplied linear light in float4;
        // un-premultiply back to straight linear RGBA16F for the GPU compositor.
        const float invFactor = 1.f / (float)sampling.x;
        const float4 premul = clamp(invFactor * as_float4(inColorsRGBA[i]), 0.f, 1.f);
        float4 straight = (float4)(0.f, 0.f, 0.f, 0.f);
        if (premul.w > 0.f)
        {
            const float invA = 1.f / premul.w;
            straight = (float4)(
                clampZeroToOne(premul.x * invA),
                clampZeroToOne(premul.y * invA),
                clampZeroToOne(premul.z * invA),
                premul.w);
        }
        vstore_half4(straight, i, outColors);
    }
    else if (mode >= 1) // flame / flame gaussian - log density
    {
#ifdef FLAME_ACCUM_UINT64
        const __global ulong4* inColorsU64 = (const __global ulong4*)inColorsRGBA;
        const float4 acc = invFlameScale * convert_float4(inColorsU64[i]);
#else
        const float4 acc = invFlameScale * convert_float4(inColorsRGBA[i]);
#endif
        // A pixel no orbit point landed on (or non-positive brightness): nothing to show.
        if (acc.w <= 0.f || brightness <= 0.f)
        {
            vstore_half4((float4)(0.f, 0.f, 0.f, 0.f), i, outColors);
            return;
        }

        // The accumulation buffer mixes gradient colors in linear light;
        // encode the average color to sRGB for the display-referred flame curve.
        const float invW = 1.f / acc.w;
        const float3 avgSRGB = (float3)(
            flinearToSRGB(acc.x * invW),
            flinearToSRGB(acc.y * invW),
            flinearToSRGB(acc.z * invW));

        // Log-density scaling: brightness sits outside log10, and hit count is
        // normalized by sample count so brightness stays stable as samples accumulate.
        const float k2 = 1.f / fmax((float)inColorsDensityScale, 1.f);
        const float L = brightness * log10(1.f + acc.w * k2);
        if (L <= 0.f)
        {
            vstore_half4((float4)(0.f, 0.f, 0.f, 0.f), i, outColors);
            return;
        }

        // Single gamma pass with linear toe below gammaThreshold.
        const float inv_gamma = 1.f / fmax(gamma, 1e-4f);
        const float safeThresh = fmax(gammaThreshold, 0.f);
        const float alphaRaw = applyGammaCurve(L, inv_gamma, safeThresh);
        const float cov = clampZeroToOne(alphaRaw);
        if (cov <= 0.f)
        {
            vstore_half4((float4)(0.f, 0.f, 0.f, 0.f), i, outColors);
            return;
        }

        // Classic flam3 vibrancy blend (unclamped):
        //   vibrancy = 1 -> alpha-driven gamma (preserves channel ratios)
        //   vibrancy = 0 -> independent per-channel gamma (softer/pastel)
        const float3 indSRGB = (float3)(
            safePow(avgSRGB.x, inv_gamma),
            safePow(avgSRGB.y, inv_gamma),
            safePow(avgSRGB.z, inv_gamma));
        float3 outSRGB = alphaRaw * (vibrancy * avgSRGB + (1.f - vibrancy) * indSRGB);

        // Highlight power (flam3 v2.8 / Chaotica) for over-bright cores (peak > 1):
        //   highlightPower > 0 : smooth desaturation toward white
        //   highlightPower = 0 : hue-preserving clamp (max channel = 1)
        //   highlightPower < 0 : blend toward legacy naive channel clipping (-1 = full legacy)
        const float peak = fmax(fmax(outSRGB.x, outSRGB.y), outSRGB.z);
        if (peak > 1.f)
        {
            const float invPeak = 1.f / peak;
            if (highlightPower > 0.f)
            {
                const float3 normRGB = fmax(outSRGB, 0.f) * invPeak;
                const float k = pow(invPeak, highlightPower);
                outSRGB = (float3)(1.f) - ((float3)(1.f) - normRGB) * k;
            }
            else
            {
                const float t = fmin(-highlightPower, 1.f);
                outSRGB = mix(outSRGB * invPeak, outSRGB, t);
            }
        }

        // Un-premultiply by the clamped coverage before handing straight linear
        // RGBA to the compositor (which multiplies RGB by alpha). Both RGB and
        // coverage are converted from the display-referred flame curve to linear
        // light so compositing over black matches the flame curve directly and
        // compositing over bright backdrops produces no dark fringe.
        outSRGB /= cov;
        const float4 linearOut = (float4)(
            fsRGBtoLinear(outSRGB.x),
            fsRGBtoLinear(outSRGB.y),
            fsRGBtoLinear(outSRGB.z),
            fsRGBtoLinear(cov));
        vstore_half4(linearOut, i, outColors);
    }
}