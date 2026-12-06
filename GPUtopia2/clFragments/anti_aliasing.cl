// constants and functions used for anti-aliasing and
// calculating subpixel coordinates of samples

real fracf(const real x) { return x - floor(x); }
real absf(const real x) { return fabs(x); }
real2 absf2(const real2 x) { return fabs(x); }

real __attribute__((overloadable)) tent(real x) {
    x = (real)2.f * x - (real)1.f;
    if (x == (real)0.f) { return (real)0.f; }
#ifdef USE_DOUBLE
    return copysign((real)1.f - sqrt(fabs(x)), -x);
#else
    return copysign(1.f - native_sqrt(fabs(x)), -x);
#endif
}

real2 __attribute__((overloadable)) tent(const real2 v) {
    return (real2)(tent(v.x), tent(v.y));
}

real half_tent(const real x) {
    return x == 0. ? 0. : 1. - x / sqrt(x);
}

real2 disc(const real2 v) {
    const real r = sqrt(half_tent(v.x));
    const real PI2 =  2. * 3.1415926535897932384626433;
    const real phi = PI2 * v.y;
    return (real2)(r * cos(phi), r * sin(phi));
}

// Rational approximation of the inverse error function
// Based on the approximation by J.M. Blair (1976).
// Coefficients are single-precision; always compute in float to avoid slow
// FP64 log/sqrt/polynomial ops during subpixel/Gaussian sample generation.
float erfinv_f(float x) {
    float w = -native_log((1.f - x) * (1.f + x));
    float p;
    if (w < 5.f) {
        w = w - 2.5f;
        p = 2.81022636e-08f;
        p = 3.43273939e-07f + p * w;
        p = -3.5233877e-06f + p * w;
        p = -4.39150654e-06f + p * w;
        p = 0.00021858087f + p * w;
        p = -0.00125372503f + p * w;
        p = -0.00417768164f + p * w;
        p = 0.246640727f + p * w;
        p = 1.50140941f + p * w;
    } else {
        w = native_sqrt(w) - 3.f;
        p = -0.000200214257f;
        p = 0.000100950558f + p * w;
        p = 0.00134934322f + p * w;
        p = -0.00367342844f + p * w;
        p = 0.00573950773f + p * w;
        p = -0.0076224613f + p * w;
        p = 0.00943887047f + p * w;
        p = 1.00167406f + p * w;
        p = 2.83297682f + p * w;
    }
    return p * x;
}

real erfinv(real x) {
    return (real)erfinv_f((float)x);
}

// Maps uniform [0,1] to a standard normal sample via inverse CDF
// Analogous to tent() but produces gaussian-distributed samples
real __attribute__((overloadable)) gaussian_tent(real x) {
    float fx = clamp(2.f * (float)x - 1.f, -0.9999f, 0.9999f);
    if (fx == 0.f) { return (real)0.f; }
    return (real)(1.41421356237f * erfinv_f(fx)); // sqrt(2) * erfinv(x)
}

real2 __attribute__((overloadable)) gaussian_tent(const real2 v) {
    return (real2)(gaussian_tent(v.x), gaussian_tent(v.y));
}

inline float2 gaussian_tent_f(const float2 v) {
    // Box-Muller transform: branchless exact 2D N(0, I) from uniform (v.x, v.y) in [0,1)^2.
    // Clamping v.x >= 5e-4f matches the ~3.9-sigma truncation of erfinv_f clamp(±0.9999).
    const float r = native_sqrt(-2.f * native_log(fmax(v.x, 5e-4f)));
    const float phi = 6.28318530718f * v.y;
    return (float2)(r * native_cos(phi), r * native_sin(phi));
}

// Hash function for 64 bit uint
// Found here: https://gist.github.com/degski/6e2069d6035ae04d5d6f64981c995ec2
ulong lowbias64(ulong x)
{
    x ^= x >> 32;
    x *= 0xd6e8feb86659fd93U;
    x ^= x >> 32;
    x *= 0xd6e8feb86659fd93U;
    x ^= x >> 32;
    return x;
}

#ifdef USE_DOUBLE
__constant double R2scale = 1.0 / (1ul << 53);
__constant int bit_offset = 11;
#else
__constant float R2scale = 1.0f / (1 << 24);
__constant int bit_offset = 40;
#endif
#define R2_STEP_X 13925035116211876495ul
#define R2_STEP_Y 10511698010929265437ul

inline ulong2 R2_init(const uint idx, const uint s)
{
    return (ulong2)(
        R2_STEP_X * (ulong)s + lowbias64(2 * (ulong)idx),
        R2_STEP_Y * (ulong)s + lowbias64(2 * (ulong)idx + 1));
}

inline real2 R2_from_state(const ulong2 state)
{
    return (real2)((state.x >> bit_offset) * R2scale, (state.y >> bit_offset) * R2scale);
}

inline float2 R2_from_state_f(const ulong2 state)
{
    return (float2)((float)(uint)(state.x >> 40) * (1.0f / 16777216.0f),
                    (float)(uint)(state.y >> 40) * (1.0f / 16777216.0f));
}

real2 R2_offset(const uint idx, const uint s)
{
    return R2_from_state(R2_init(idx, s));
}
