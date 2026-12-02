float clampZeroToOne(const float x)
{
    return (x > 0.f) ? fmin(1.f, x) : 0.f;
}


__constant float a = 1.f / 12.92f;
__constant float b = 1.f / 1.055f;
__constant float inv256 = 1.f / 256.f;
__constant float invGamma = 1.f / 2.4f;

float fsRGBtoLinear(const float x) {
    const float c = clampZeroToOne(x);
    return (c <= 0.04045f) ? c * a : pow((c + 0.055f) * b, 2.4f);
}

float4 sRGBtoLinear(const float4 v) {
    // Alpha is coverage, not a colour channel: clamp it, do not gamma it.
    return (float4)(fsRGBtoLinear(v.x), fsRGBtoLinear(v.y), fsRGBtoLinear(v.z), clampZeroToOne(v.w));
}

//log density scaling
float4 logscale(float4 acc, float brightness, float max_density)
{
    float ls = log10(1.0 + brightness * acc.w / max_density) / acc.w;
    float4 lh = acc * ls;
    return lh;
}

__kernel void imgProcessing(
    __global const int4* inColorsRGBA, // 0 accumulated int R
    const int inColorsMaxValues,       // 1 guessed max value for flames
    __global half* outColors,          // 2 output half4 (RGBA16F) linear colors
    const int3 sampling,               // 3 sampling info
    const int mode,                    // 4 mode (0 = escape time, 1 = flame)
    const float brightness,            // 5 flame brightness
    const float gamma,                 // 6 flame gamma
    const float vibrancy,              // 7 flame vibrancy
    const int nPixels)                 // 8 number of pixels in the image
{
    unsigned int i = get_global_id(0);
    // the global size is rounded up to a multiple of the work-group size
    if (i >= (unsigned int)nPixels)
        return;

    // define some default values for now
    const float inv_gamma = 1.f / gamma;

    if (mode == 0)
    {
        // Escape time already accumulates linear light; output linear RGBA16F
        // directly for the GPU compositor to halve PCIe/VRAM bandwidth.
        const float invFactor = 1.f / (float)(256 * sampling.x);
        vstore_half4(clamp(invFactor * convert_float4(inColorsRGBA[i]), 0.f, 1.f), i, outColors);
    }
    else if (mode >= 1) // flame / flame gaussian - log density
    {

        float4 tmpColor = inv256 * convert_float4(inColorsRGBA[i]);
        // A pixel no orbit point landed on: nothing to show. The log-density
        // scale below would divide 0 by 0 and make it NaN.
        if (tmpColor.w <= 0.f)
        {
            vstore_half4((float4)(0.f, 0.f, 0.f, 0.f), i, outColors);
            return;
        }
        float ls = log10(1.f + brightness * tmpColor.w / (float)inColorsMaxValues) / (float)tmpColor.w;
        tmpColor = ls * tmpColor;
        tmpColor = pow(tmpColor, inv_gamma);
        float alpha = pow(tmpColor.w, inv_gamma);
        float lsv = vibrancy * alpha / tmpColor.w;
        tmpColor.xyz = lsv * tmpColor.xyz + (1.f - vibrancy) * pow(tmpColor.xyz, inv_gamma);
        // Alpha is coverage and has to stay within [0, 1] like the colours:
        // the log-density scale takes it well above 1 at high brightness
        // (log10(1 + 400000) = 5.6), and a coverage above 1 makes a layer
        // subtract the layers beneath it when composited.
        // Convert the display-referred flame tone curve to linear light on the GPU.
        vstore_half4(sRGBtoLinear(tmpColor), i, outColors);
    }
}