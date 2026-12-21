// define some auxiliary functions for the use with colors, like gamma correction,
// clamping, etc...

float clampZeroToOne(const float x)
{
	return fmax(0.f, fmin(1.f, x));
}

__constant float a = 1.f / 12.92f;
__constant float b = 1.f / 1.055f;
float fsRGBtoLinear(const float x) {
	return (clampZeroToOne(x) <= 0.04045f) ? clampZeroToOne(x) * a : pow((clampZeroToOne(x) + 0.055f) * b, 2.4f);
}

__constant float invGamma = 1.f / 2.4f;
float flinearToSRGB(const float x) {
	return (clampZeroToOne(x) <= 0.0031308f) ? clampZeroToOne(x) * 12.92f : 1.055f * pow(clampZeroToOne(x), invGamma) - 0.055f;
}

float4 sRGBtoLinear(const float4 v) {
	return (float4)(fsRGBtoLinear(v.x), fsRGBtoLinear(v.y), fsRGBtoLinear(v.z), clampZeroToOne(v.w));
}

float4 sRGBtoPremulLinear(const float4 v) {
	const float4 lin = sRGBtoLinear(v);
	return (float4)(lin.xyz * lin.w, lin.w);
}

float4 linearToSRGB(const float4 v) {
	return (float4)(flinearToSRGB(v.x), flinearToSRGB(v.y), flinearToSRGB(v.z), clampZeroToOne(v.w));
}

float lerp(const float x, const float x0, const float x1,
	const float y0, const float y1)
{
	return ((x - x0) * y1 + (x1 - x) * y0) / (x1 - x0);
}

float4 f4lerp(const float x, const float x0, const float x1,
	const float4 y0, const float4 y1)
{
	return (float4)(
		lerp(x, x0, x1, y0.x, y1.x), lerp(x, x0, x1, y0.y, y1.y),
		lerp(x, x0, x1, y0.z, y1.z), lerp(x, x0, x1, y0.w, y1.w));
}

// turn a float4 color into an 8 bit int4 color which is suitable for
// use with atomic_add
int4 toIntColor(const float4 color)
{
	return (int4)(
		(int)(256 * color.x),
		(int)(256 * color.y),
		(int)(256 * color.z),
		(int)(256 * color.w));
}

#ifdef FLAME
typedef uint4 color4;
#ifdef FLAME_ACCUM_UINT64
color4 toColor4(const float4 color)
{
	const float4 c = fmax(color, 0.f);
	return (uint4)(
		(uint)(65536.f * c.x + 0.5f),
		(uint)(65536.f * c.y + 0.5f),
		(uint)(65536.f * c.z + 0.5f),
		(uint)(65536.f * c.w + 0.5f));
}
#else
color4 toColor4(const float4 color)
{
	const float4 c = fmax(color, 0.f);
	return (uint4)(
		(uint)(256.f * c.x + 0.5f),
		(uint)(256.f * c.y + 0.5f),
		(uint)(256.f * c.z + 0.5f),
		(uint)(256.f * c.w + 0.5f));
}
#endif
#else
typedef float4 color4;
color4 toColor4(const float4 color)
{
	return color;
}
#endif

// get a color from a pre-linearized, premultiplied [0, 1] gradient via linear
// interpolation. Each segment i in [0, nColors) stores two endpoints:
// colors[2*i] = c(i+) and colors[2*i+1] = c((i+1)-), allowing exact sharp cuts
// at coincident nodes.
color4 getColor(__constant const float4* colors, const float idxIn, const int nColors)
{
	float t = idxIn - floor(idxIn);
	// Guard against tiny negative idxIn rounding to 1.0f in FP32, or NaN/Inf.
	if (!(t >= 0.f && t < 1.f))
		t = 0.f;
	const float scaled = t * (float)nColors;
	const float f = floor(scaled);
	const int seg = clamp((int)f, 0, nColors - 1);
	const float frac = scaled - f;
	const float4 c = mix(colors[2 * seg], colors[2 * seg + 1], frac);
	return toColor4(c);
}

// Transfer functions applied to the coloring index before gradient shift and wrap:
// 0 = None (solid color), 1 = Linear, 2 = Sqr, 3 = Cube, 4 = Sqrt, 5 = CubeRoot,
// 6 = Exp, 7 = Log, 8 = Sine, 9 = Tanh.
float applyColorTransfer(const float x, const int transfer)
{
	switch (transfer)
	{
	default:
	case 1: // Linear
		return x;
	case 2: // Sqr
		return x * x;
	case 3: // Cube
		return x * x * x;
	case 4: // Sqrt
		return sqrt(fabs(x));
	case 5: // CubeRoot
		return cbrt(x);
	case 6: // Exp
		return (x < 88.f) ? expm1(x) : 0.f;
	case 7: // Log: log(x + 1) for x >= 0, odd C^1 extension for x < 0
		return copysign(log1p(fabs(x)), x);
	case 8: // Sine
		return fmin(sin(x), 0x1.fffffep-1f);
	case 9: // Tanh
		return fmin(tanh(x), 0x1.fffffep-1f);
	}
}

// Shift-aware gradient lookup: shifts the gradient right by `shift` in [0, 1)
// so index `idxIn` samples at `idxIn - shift` (wrapping periodically).
color4 getColorShifted(__constant const float4* colors, const float idxIn, const int nColors, const float shift)
{
	return getColor(colors, idxIn - shift, nColors);
}

// Transfer-, density-, and shift-aware gradient lookup: when `transfer == 0`
// (None), returns the pre-linearized premultiplied `solidColor` directly;
// otherwise applies the coloring transfer function to `idxIn`, multiplies by
// `density`, shifts the gradient right by `shift` in [0, 1), and wraps
// periodically.
color4 getColorMapped(__constant const float4* colors, const float idxIn, const int nColors,
	const float density, const float shift, const int transfer, const float4 solidColor)
{
	if (transfer == 0) // None (solid color)
		return toColor4(solidColor);
	return getColor(colors, applyColorTransfer(idxIn, transfer) * density - shift, nColors);
}

#ifdef FLAME
#ifdef FLAME_ACCUM_UINT64
void setColor(__global ulong* colorsRGBA, const color4 col, const int pixelIndex)
{
	const ulong base = 4ul * (ulong)(uint)pixelIndex;
	atom_add(&colorsRGBA[base    ], (ulong)col.x);
	atom_add(&colorsRGBA[base + 1], (ulong)col.y);
	atom_add(&colorsRGBA[base + 2], (ulong)col.z);
	atom_add(&colorsRGBA[base + 3], (ulong)col.w);
}
#else
void setColor(__global uint* colorsRGBA, const color4 col, const int pixelIndex)
{
	const uint base = 4u * (uint)pixelIndex;
	atomic_add(&colorsRGBA[base    ], col.x);
	atomic_add(&colorsRGBA[base + 1], col.y);
	atomic_add(&colorsRGBA[base + 2], col.z);
	atomic_add(&colorsRGBA[base + 3], col.w);
}
#endif
#else
void setColor(__global float* colorsRGBA, const color4 col, const int pixelIndex)
{
	colorsRGBA[4 * pixelIndex    ] += col.x;
	colorsRGBA[4 * pixelIndex + 1] += col.y;
	colorsRGBA[4 * pixelIndex + 2] += col.z;
	colorsRGBA[4 * pixelIndex + 3] += col.w; 
}
#endif

