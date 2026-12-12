
typedef real2 complex;
// typedef float2 complex;

#define i1 ((complex)((real)0, (real)1))
#define half_pi ((real)1.570796326794896619231321691639751442)

#ifdef USE_DOUBLE
inline real _fast_atan2(const real y, const real x) { return atan2(y, x); }
#else
inline float _fast_atan2(const float y, const float x)
{
	const float ax = fabs(x);
	const float ay = fabs(y);
	const float mn = fmin(ax, ay);
	const float mx = fmax(ax, ay);
	const float a = mn * native_recip(mx + 1e-30f);
	const float s = a * a;
	float r = fma(s, fma(s, fma(s, fma(s, fma(s, -0.013480470f, 0.057477314f), -0.121239071f), 0.195635925f), -0.332994597f) * a, a);
	if (ay > ax) r = 1.57079632679f - r;
	if (x < 0.f) r = 3.14159265359f - r;
	return copysign(r, y);
}
#endif

// ============================================================================
// ACCESSORS, COMPONENTS, AND BASIC UTILITIES
// ============================================================================
inline real re(const complex z) { return z.x; }
inline real im(const complex z) { return z.y; }
inline real creal(const complex z) { return z.x; }
inline real cimag(const complex z) { return z.y; }
inline real imag(const complex z) { return z.y; }

inline real __attribute__((overloadable)) abs(const real x) { return fabs(x); }
inline real __attribute__((overloadable)) abs(const complex z) { return sqrt(dot(z, z)); }
inline real cabs2(const complex z) { return dot(z, z); }
inline real carg(const complex z) { return _fast_atan2(z.y, z.x); }
inline real angle(const complex z) { return _fast_atan2(z.y, z.x); }
inline complex __attribute__((overloadable)) flip(const complex z) { return (complex)(z.y, z.x); }
inline complex __attribute__((overloadable)) flip(const real x) { return (complex)((real)0, x); }
inline complex conj(const complex z) { return (complex)(z.x, -z.y); }
inline complex abs_squared(const complex z) { return (complex)(z.x * z.x, z.y * z.y); }
// Note: unlike Ultra Fractal (where abs is component-wise and cabs is modulus),
// GPUtopia2 keeps abs(complex) as modulus and cabs(complex) as component-wise |z|.
inline complex cabs(const complex z) { return (complex)(absf(z.x), absf(z.y)); }
inline complex rabs(const complex z) { return (complex)(absf(z.x), z.y); }
inline complex iabs(const complex z) { return (complex)(z.x, absf(z.y)); }

// Structural helpers & floating-point predicates (Ultra Fractal compatibility)
inline real __attribute__((overloadable)) ident(const real x) { return x; }
inline complex __attribute__((overloadable)) ident(const complex z) { return z; }
inline complex cident(const complex z) { return z; }
inline real __attribute__((overloadable)) zero(const real x) { (void)x; return (real)0; }
inline complex __attribute__((overloadable)) zero(const complex z) { (void)z; return (complex)((real)0, (real)0); }
inline complex czero(const complex z) { (void)z; return (complex)((real)0, (real)0); }
inline real __attribute__((overloadable)) one(const real x) { (void)x; return (real)1; }
inline complex __attribute__((overloadable)) one(const complex z) { (void)z; return (complex)((real)1, (real)0); }
inline complex cone(const complex z) { (void)z; return (complex)((real)1, (real)0); }
inline bool __attribute__((overloadable)) isInf(const real x) { return isinf(x) != 0; }
inline bool __attribute__((overloadable)) isInf(const complex z) { return isinf(z.x) != 0 || isinf(z.y) != 0; }
inline bool __attribute__((overloadable)) isNaN(const real x) { return isnan(x) != 0; }
inline bool __attribute__((overloadable)) isNaN(const complex z) { return isnan(z.x) != 0 || isnan(z.y) != 0; }

// Component-wise rounding, fractional part, min/max, complex signum
inline complex cfloor(const complex z) { return floor(z); }
inline complex cceil(const complex z) { return ceil(z); }
inline complex ctrunc(const complex z) { return trunc(z); }
inline complex cround(const complex z) { return round(z); }
inline real __attribute__((overloadable)) frac(const real x) { return x - floor(x); }
inline complex __attribute__((overloadable)) frac(const complex z) { return z - floor(z); }
inline complex cfrac(const complex z) { return z - floor(z); }
inline complex cmin(const complex z1, const complex z2) { return fmin(z1, z2); }
inline complex cmax(const complex z1, const complex z2) { return fmax(z1, z2); }
inline complex csign(const complex z)
{
	const real r = hypot(z.x, z.y);
	return (r == (real)0) ? (complex)((real)0, (real)0) : (z / r);
}

// Stateless deterministic pseudo-random numbers in [0, 1)
inline ulong _complex_hash64(ulong x)
{
	x ^= x >> 32;
	x *= 0xd6e8feb86659fd93ul;
	x ^= x >> 32;
	x *= 0xd6e8feb86659fd93ul;
	x ^= x >> 32;
	return x;
}
inline real _hash_to_unit_real(const ulong h)
{
#ifdef USE_DOUBLE
	return (double)(h >> 11) * (1.0 / 9007199254740992.0);
#else
	return (float)(uint)(h >> 40) * (1.0f / 16777216.0f);
#endif
}
inline real __attribute__((overloadable)) random(const ulong seed) { return _hash_to_unit_real(_complex_hash64(seed)); }
inline real __attribute__((overloadable)) random(const uint seed) { return random((ulong)seed); }
inline real __attribute__((overloadable)) random(const int seed) { return random((ulong)(uint)seed); }
inline real __attribute__((overloadable)) random(const real seed)
{
#ifdef USE_DOUBLE
	return random(as_ulong(seed));
#else
	return random(as_uint(seed));
#endif
}
inline real __attribute__((overloadable)) random(const int a, const int b) { return random(((ulong)(uint)a << 32) | (ulong)(uint)b); }
inline real __attribute__((overloadable)) random(const uint a, const uint b) { return random(((ulong)a << 32) | (ulong)b); }
inline complex __attribute__((overloadable)) crandom(const ulong seed)
{
	return (complex)(random(seed), random(seed ^ 0x9e3779b97f4a7c15ul));
}
inline complex __attribute__((overloadable)) crandom(const uint seed) { return crandom((ulong)seed); }
inline complex __attribute__((overloadable)) crandom(const int seed) { return crandom((ulong)(uint)seed); }
inline complex __attribute__((overloadable)) crandom(const complex seed)
{
#ifdef USE_DOUBLE
	return crandom(as_ulong(seed.x) ^ _complex_hash64(as_ulong(seed.y)));
#else
	return crandom(((ulong)as_uint(seed.x) << 32) | (ulong)as_uint(seed.y));
#endif
}
inline complex __attribute__((overloadable)) crandom(const int a, const int b) { return crandom(((ulong)(uint)a << 32) | (ulong)(uint)b); }
inline complex __attribute__((overloadable)) crandom(const uint a, const uint b) { return crandom(((ulong)a << 32) | (ulong)b); }

// ============================================================================
// BASIC ARITHMETIC (MUL, SQR, DIV, REC, MOD)
// ============================================================================
inline complex cmul(const complex z1, const complex z2)
{
	return (complex)(
		z1.x * z2.x - z1.y * z2.y,
		z1.x * z2.y + z1.y * z2.x);
}
inline complex csqr(const complex z)
{
	return (complex)(z.x * z.x - z.y * z.y, (z.x + z.x) * z.y);
}
inline real __attribute__((overloadable)) sqr(const real x) { return x * x; }
inline complex __attribute__((overloadable)) sqr(const complex z) { return csqr(z); }
inline complex csqr_add(const complex z, const complex c)
{
	return (complex)(fma(z.x, z.x, fma(-z.y, z.y, c.x)), fma(z.x + z.x, z.y, c.y));
}
inline complex cdiv(const complex z1, const complex z2)
{
	const real inv_denominator = (real)1 / dot(z2, z2);
	return (complex)(
		(z1.x * z2.x + z1.y * z2.y) * inv_denominator,
		(z1.y * z2.x - z1.x * z2.y) * inv_denominator);
}
inline complex crec(const complex z)
{
	const real inv_denominator = (real)1 / dot(z, z);
	return (complex)(z.x * inv_denominator, -z.y * inv_denominator);
}
inline complex crecip(const complex z) { return crec(z); }
inline real __attribute__((overloadable)) rec(const real x) { return (real)1 / x; }
inline complex __attribute__((overloadable)) rec(const complex z) { return crec(z); }
inline real __attribute__((overloadable)) recip(const real x) { return (real)1 / x; }
inline complex __attribute__((overloadable)) recip(const complex z) { return crec(z); }

inline real __attribute__((overloadable)) mod(const real x, const real y) { return x - y * floor(x / y); }
inline complex __attribute__((overloadable)) mod(const complex z, const real y) { return z - y * floor(z / y); }
inline complex __attribute__((overloadable)) mod(const complex z1, const complex z2) { return z1 - cmul(z2, floor(cdiv(z1, z2))); }
inline complex __attribute__((overloadable)) cmod(const complex z, const real y) { return z - y * floor(z / y); }
inline complex __attribute__((overloadable)) cmod(const complex z1, const complex z2) { return z1 - cmul(z2, floor(cdiv(z1, z2))); }

// ============================================================================
// REAL TRIGONOMETRIC, HYPERBOLIC, AND INVERSE EXTENSIONS
// (OpenCL provides sin, cos, tan, sinh, cosh, tanh, asin, acos, atan, atan2,
//  asinh, acosh, atanh, exp, exp2, exp10, log, log2, log10, sqrt, cbrt.)
// ============================================================================
inline real ln(const real x) { return log(x); }

// Reciprocal trig & hyperbolic (real)
inline real sec(const real x) { return (real)1 / cos(x); }
inline real csc(const real x) { return (real)1 / sin(x); }
inline real cot(const real x) { return cos(x) / sin(x); }
inline real cotan(const real x) { return cot(x); }
inline real sech(const real x) { return (real)1 / cosh(x); }
inline real csch(const real x) { return (real)1 / sinh(x); }
inline real coth(const real x) { return (real)1 / tanh(x); }
inline real cotanh(const real x) { return coth(x); }

// Inverse reciprocal trig & hyperbolic (real)
inline real asec(const real x) { return acos((real)1 / x); }
inline real acsc(const real x) { return asin((real)1 / x); }
inline real acot(const real x) { return atan((real)1 / x); }
inline real acotan(const real x) { return acot(x); }
inline real asech(const real x) { return acosh((real)1 / x); }
inline real acsch(const real x) { return asinh((real)1 / x); }
inline real acoth(const real x) { return atanh((real)1 / x); }
inline real acotanh(const real x) { return acoth(x); }

// arc* aliases (real)
inline real arcsin(const real x) { return asin(x); }
inline real arccos(const real x) { return acos(x); }
inline real arctan(const real x) { return atan(x); }
inline real arctan2(const real y, const real x) { return atan2(y, x); }
inline real arcsec(const real x) { return asec(x); }
inline real arccsc(const real x) { return acsc(x); }
inline real arccot(const real x) { return acot(x); }
inline real arcsinh(const real x) { return asinh(x); }
inline real arccosh(const real x) { return acosh(x); }
inline real arctanh(const real x) { return atanh(x); }
inline real arcsech(const real x) { return asech(x); }
inline real arccsch(const real x) { return acsch(x); }
inline real arccoth(const real x) { return acoth(x); }

// ============================================================================
// ANALYTICAL COMPLEX FUNCTIONS: LOG, EXP, ROOTS, POW
// ============================================================================
inline complex clog(const complex z) { return (complex)((real)0.5 * log(dot(z, z)), _fast_atan2(z.y, z.x)); }
inline complex cln(const complex z) { return clog(z); }
inline complex clog2(const complex z) { return (real)(1.0 / 0.693147180559945309417232121458176568) * clog(z); }
inline complex clog10(const complex z) { return (real)(1.0 / 2.302585092994045684017991454684364208) * clog(z); }

inline complex cexp(const complex z)
{
	real c;
	const real s = sincos(z.y, &c);
	return exp(z.x) * (complex)(c, s);
}
inline complex cexp2(const complex z) { return cexp((real)0.693147180559945309417232121458176568 * z); }
inline complex cexp10(const complex z) { return cexp((real)2.302585092994045684017991454684364208 * z); }

// Principal complex square root and cube root
inline complex csqrt(const complex z)
{
	const real r = hypot(z.x, z.y);
	if (r == (real)0)
		return (complex)((real)0, (real)0);
	if (z.x >= (real)0)
	{
		const real u = sqrt((real)0.5 * r + (real)0.5 * z.x);
		return (complex)(u, ((real)0.5 * z.y) / u);
	}
	else
	{
		const real v = sqrt((real)0.5 * r - (real)0.5 * z.x);
		return (complex)(((real)0.5 * fabs(z.y)) / v, copysign(v, z.y));
	}
}
inline complex ccbrt(const complex z)
{
	const real r = cbrt(hypot(z.x, z.y));
	if (r == (real)0)
		return (complex)((real)0, (real)0);
	const real theta = atan2(z.y, z.x) * (real)(1.0 / 3.0);
	real c;
	const real s = sincos(theta, &c);
	return r * (complex)(c, s);
}

// pow functions for complex exponents and bases
inline complex __attribute__((overloadable)) cpow(const real x, const complex z)
{
	if (x == (real)0)
	{
		if (z.x > (real)0)
			return (complex)((real)0, (real)0);
		if (z.x == (real)0 && z.y == (real)0)
			return (complex)((real)1, (real)0);
		if (z.y == (real)0)
			return (complex)(pow(x, z.x), (real)0);
	}
	if (x > (real)0)
	{
		if (z.y == (real)0)
			return (complex)(pow(x, z.x), (real)0);
		const real logx = log(x);
		return cexp((complex)(z.x * logx, z.y * logx));
	}
	return cexp(cmul(z, (complex)(log(fabs(x)), (real)3.141592653589793238462643383279502884)));
}
inline complex __attribute__((overloadable)) cpow(const complex z, const real x)
{
	if (x == (real)2) return csqr(z);
	if (x == (real)3) return cmul(csqr(z), z);
	if (x == (real)4) { const complex z2 = csqr(z); return csqr(z2); }
	if (x == (real)1) return z;
	if (x == (real)0) return (complex)((real)1, (real)0);
	const real powxz = pow(dot(z, z), (real)0.5 * x);
	const real theta = _fast_atan2(z.y, z.x) * x;
	real c;
	const real s = sincos(theta, &c);
	return powxz * (complex)(c, s);
}
inline complex __attribute__((overloadable)) cpow(const complex z1, const complex z2)
{
	if (z2.y == (real)0)
		return cpow(z1, z2.x);
	return cexp(cmul(z2, clog(z1)));
}

// ============================================================================
// COMPLEX TRIGONOMETRIC FUNCTIONS (sin, cos, tan, cot, sec, csc)
// ============================================================================
inline complex csin(const complex z)
{
	real cx;
	const real sx = sincos(z.x, &cx);
	return (complex)(sx * cosh(z.y), cx * sinh(z.y));
}
inline complex ccos(const complex z)
{
	real cx;
	const real sx = sincos(z.x, &cx);
	return (complex)(cx * cosh(z.y), -sx * sinh(z.y));
}
// Legacy Fractint cosxx(z) = conj(cos(z))
inline complex ccosxx(const complex z) { return conj(ccos(z)); }
inline complex ctan(const complex z)
{
	real cx;
	const real sx = sincos(z.x, &cx);
	const real ay = fabs(z.y);
	const real t = exp((real)-2 * ay);
	const real om_t = -expm1((real)-2 * ay);
	const real inv_denom = (real)1 / (om_t * om_t + (real)4 * t * cx * cx);
	return (complex)(
		(real)4 * t * sx * cx * inv_denom,
		copysign(om_t * ((real)1 + t), z.y) * inv_denom);
}
inline complex ccot(const complex z)
{
	real cx;
	const real sx = sincos(z.x, &cx);
	const real ay = fabs(z.y);
	const real t = exp((real)-2 * ay);
	const real om_t = -expm1((real)-2 * ay);
	const real inv_denom = (real)1 / (om_t * om_t + (real)4 * t * sx * sx);
	return (complex)(
		(real)4 * t * sx * cx * inv_denom,
		-copysign(om_t * ((real)1 + t), z.y) * inv_denom);
}
inline complex ccotan(const complex z) { return ccot(z); }
inline complex csec(const complex z)
{
	real cx;
	const real sx = sincos(z.x, &cx);
	const real ay = fabs(z.y);
	const real s = exp(-ay);
	const real t = s * s;
	const real om_t = -expm1((real)-2 * ay);
	const real scale = ((real)2 * s) / (om_t * om_t + (real)4 * t * cx * cx);
	return (complex)(
		cx * ((real)1 + t) * scale,
		sx * copysign(om_t, z.y) * scale);
}
inline complex ccsc(const complex z)
{
	real cx;
	const real sx = sincos(z.x, &cx);
	const real ay = fabs(z.y);
	const real s = exp(-ay);
	const real t = s * s;
	const real om_t = -expm1((real)-2 * ay);
	const real scale = ((real)2 * s) / (om_t * om_t + (real)4 * t * sx * sx);
	return (complex)(
		sx * ((real)1 + t) * scale,
		-cx * copysign(om_t, z.y) * scale);
}

// ============================================================================
// COMPLEX HYPERBOLIC FUNCTIONS (sinh, cosh, tanh, coth, sech, csch)
// ============================================================================
inline complex csinh(const complex z)
{
	real cy;
	const real sy = sincos(z.y, &cy);
	return (complex)(sinh(z.x) * cy, cosh(z.x) * sy);
}
inline complex ccosh(const complex z)
{
	real cy;
	const real sy = sincos(z.y, &cy);
	return (complex)(cosh(z.x) * cy, sinh(z.x) * sy);
}
inline complex ctanh(const complex z)
{
	real cy;
	const real sy = sincos(z.y, &cy);
	const real ax = fabs(z.x);
	const real t = exp((real)-2 * ax);
	const real om_t = -expm1((real)-2 * ax);
	const real inv_denom = (real)1 / (om_t * om_t + (real)4 * t * cy * cy);
	return (complex)(
		copysign(om_t * ((real)1 + t), z.x) * inv_denom,
		(real)4 * t * sy * cy * inv_denom);
}
inline complex ccoth(const complex z)
{
	real cy;
	const real sy = sincos(z.y, &cy);
	const real ax = fabs(z.x);
	const real t = exp((real)-2 * ax);
	const real om_t = -expm1((real)-2 * ax);
	const real inv_denom = (real)1 / (om_t * om_t + (real)4 * t * sy * sy);
	return (complex)(
		copysign(om_t * ((real)1 + t), z.x) * inv_denom,
		(real)-4 * t * sy * cy * inv_denom);
}
inline complex ccotanh(const complex z) { return ccoth(z); }
inline complex csech(const complex z)
{
	real cy;
	const real sy = sincos(z.y, &cy);
	const real ax = fabs(z.x);
	const real s = exp(-ax);
	const real t = s * s;
	const real om_t = -expm1((real)-2 * ax);
	const real scale = ((real)2 * s) / (om_t * om_t + (real)4 * t * cy * cy);
	return (complex)(
		cy * ((real)1 + t) * scale,
		-sy * copysign(om_t, z.x) * scale);
}
inline complex ccsch(const complex z)
{
	real cy;
	const real sy = sincos(z.y, &cy);
	const real ax = fabs(z.x);
	const real s = exp(-ax);
	const real t = s * s;
	const real om_t = -expm1((real)-2 * ax);
	const real scale = ((real)2 * s) / (om_t * om_t + (real)4 * t * sy * sy);
	return (complex)(
		cy * copysign(om_t, z.x) * scale,
		-sy * ((real)1 + t) * scale);
}

// ============================================================================
// COMPLEX INVERSE TRIGONOMETRIC FUNCTIONS
// (Principal branches matching C99 <complex.h> / C++ std::complex)
// ============================================================================
inline complex _casin_cacos_core(const complex z)
{
	// Returns (re_denom = sqrt(alpha^2 - x^2), im_mag = acosh(alpha))
	// computed without catastrophic cancellation or intermediate overflow.
	const real ax = fabs(z.x);
	const real ay = fabs(z.y);
	const real r1 = hypot(ax + (real)1, ay);
	const real r2 = hypot(ax - (real)1, ay);
	const real alpha = (real)0.5 * r1 + (real)0.5 * r2;
	real am1, re_denom;
	if (ax <= (real)1)
	{
		am1 = (ay == (real)0)
			? (real)0
			: (real)0.5 * ay * (ay / (r1 + (real)1 + ax) + ay / (r2 + (real)1 - ax));
		re_denom = hypot(sqrt(am1) * sqrt(alpha + (real)1), sqrt(((real)1 - ax) * ((real)1 + ax)));
	}
	else
	{
		const real am_ax = (ay == (real)0)
			? (real)0
			: (real)0.5 * ay * (ay / (r1 + ax + (real)1) + ay / (r2 + ax - (real)1));
		am1 = (ax - (real)1) + am_ax;
		re_denom = sqrt(am_ax) * sqrt(alpha + ax);
	}
	const real im_mag = log1p(am1 + sqrt(am1) * sqrt(alpha + (real)1));
	return (complex)(re_denom, im_mag);
}

inline complex casin(const complex z)
{
	const complex c = _casin_cacos_core(z);
	return (complex)(atan2(z.x, c.x), copysign(c.y, z.y));
}
inline complex cacos(const complex z)
{
	const complex c = _casin_cacos_core(z);
	return (complex)(atan2(c.x, z.x), -copysign(c.y, z.y));
}
inline complex catan(const complex z)
{
	const real x = z.x;
	const real y = z.y;
	const real ax = fabs(x);
	const real ay = fabs(y);
	const real m = fmax(ax, ay);
	real re_part, im_mag;
	if (m > (real)1e4)
	{
		const real inv_m = (real)1 / m;
		const real xs = x * inv_m;
		const real ys = y * inv_m;
		const real ays = ay * inv_m;
		const real om_ays = inv_m - ays;
		re_part = (real)0.5 * atan2((real)2 * xs * inv_m, inv_m * inv_m - xs * xs - ys * ys);
		im_mag = (real)0.25 * log1p(((real)4 * ays * inv_m) / (xs * xs + om_ays * om_ays));
	}
	else
	{
		const real x2 = x * x;
		const real om_y = (real)1 - ay;
		re_part = (real)0.5 * atan2((real)2 * x, (real)1 - x2 - ay * ay);
		im_mag = (real)0.25 * log1p(((real)4 * ay) / (x2 + om_y * om_y));
	}
	return (complex)(re_part, copysign(im_mag, y));
}
inline real __attribute__((overloadable)) catan2(const complex z) { return _fast_atan2(z.y, z.x); }
inline complex __attribute__((overloadable)) catan2(const complex y, const complex x)
{
	const complex s = csqrt(csqr(x) + csqr(y));
	if (s.x == (real)0 && s.y == (real)0)
		return (complex)((real)0, (real)0);
	const complex w = clog(cdiv((complex)(x.x - y.y, x.y + y.x), s));
	return (complex)(w.y, -w.x);
}
inline complex cacot(const complex z)
{
	if (z.x == (real)0 && z.y == (real)0)
		return (complex)(half_pi, (real)0);
	return catan(crec(z));
}
inline complex cacotan(const complex z) { return cacot(z); }
inline complex casec(const complex z) { return cacos(crec(z)); }
inline complex cacsc(const complex z) { return casin(crec(z)); }

// arc* aliases (complex inverse trig)
inline complex carcsin(const complex z) { return casin(z); }
inline complex carccos(const complex z) { return cacos(z); }
inline complex carctan(const complex z) { return catan(z); }
inline real __attribute__((overloadable)) carctan2(const complex z) { return catan2(z); }
inline complex __attribute__((overloadable)) carctan2(const complex y, const complex x) { return catan2(y, x); }
inline complex carccot(const complex z) { return cacot(z); }
inline complex carcsec(const complex z) { return casec(z); }
inline complex carccsc(const complex z) { return cacsc(z); }

// ============================================================================
// COMPLEX INVERSE HYPERBOLIC FUNCTIONS
// (Principal branches matching C99 <complex.h> / C++ std::complex)
// ============================================================================
inline complex casinh(const complex z)
{
	const complex w = casin((complex)(-z.y, z.x));
	return (complex)(w.y, -w.x);
}
inline complex cacosh(const complex z)
{
	const complex w = cacos(z);
	return (complex)(fabs(w.y), copysign(w.x, z.y));
}
inline complex catanh(const complex z)
{
	const complex w = catan((complex)(-z.y, z.x));
	return (complex)(w.y, -w.x);
}
inline complex cacoth(const complex z)
{
	if (z.x == (real)0 && z.y == (real)0)
		return (complex)((real)0, half_pi);
	return catanh(crec(z));
}
inline complex cacotanh(const complex z) { return cacoth(z); }
inline complex casech(const complex z) { return cacosh(crec(z)); }
inline complex cacsch(const complex z) { return casinh(crec(z)); }

// arc* aliases (complex inverse hyperbolic)
inline complex carcsinh(const complex z) { return casinh(z); }
inline complex carccosh(const complex z) { return cacosh(z); }
inline complex carctanh(const complex z) { return catanh(z); }
inline complex carccoth(const complex z) { return cacoth(z); }
inline complex carcsech(const complex z) { return casech(z); }
inline complex carccsch(const complex z) { return cacsch(z); }

// ============================================================================
// FUNCTION PARAMETER DISPATCH (compile-time specialized via -DSPEC_<param>=<id>)
// Indices must match fragment::builtinFunctionNames() in fragment_parser.h.
// ============================================================================
inline complex _cabs_norm_complex(const complex z) { return (complex)(abs(z), (real)0); }
inline real _rflip_zero(const real x) { (void)x; return (real)0; }

#define _GPUTOPIA_CFN_0(z)  csin(z)
#define _GPUTOPIA_CFN_1(z)  csinh(z)
#define _GPUTOPIA_CFN_2(z)  casin(z)
#define _GPUTOPIA_CFN_3(z)  casinh(z)
#define _GPUTOPIA_CFN_4(z)  ccos(z)
#define _GPUTOPIA_CFN_5(z)  ccosh(z)
#define _GPUTOPIA_CFN_6(z)  cacos(z)
#define _GPUTOPIA_CFN_7(z)  cacosh(z)
#define _GPUTOPIA_CFN_8(z)  ctan(z)
#define _GPUTOPIA_CFN_9(z)  ctanh(z)
#define _GPUTOPIA_CFN_10(z) catan(z)
#define _GPUTOPIA_CFN_11(z) catanh(z)
#define _GPUTOPIA_CFN_12(z) ccotan(z)
#define _GPUTOPIA_CFN_13(z) ccotanh(z)
#define _GPUTOPIA_CFN_14(z) csqr(z)
#define _GPUTOPIA_CFN_15(z) csqrt(z)
#define _GPUTOPIA_CFN_16(z) clog(z)
#define _GPUTOPIA_CFN_17(z) cexp(z)
#define _GPUTOPIA_CFN_18(z) _cabs_norm_complex(z)
#define _GPUTOPIA_CFN_19(z) cabs(z)
#define _GPUTOPIA_CFN_20(z) conj(z)
#define _GPUTOPIA_CFN_21(z) flip(z)
#define _GPUTOPIA_CFN_22(z) cident(z)
#define _GPUTOPIA_CFN_23(z) czero(z)
#define _GPUTOPIA_CFN_24(z) crecip(z)
#define _GPUTOPIA_CFN_25(z) cceil(z)
#define _GPUTOPIA_CFN_26(z) cfloor(z)
#define _GPUTOPIA_CFN_27(z) ctrunc(z)
#define _GPUTOPIA_CFN_28(z) cround(z)

#define _GPUTOPIA_RFN_0(x)  sin(x)
#define _GPUTOPIA_RFN_1(x)  sinh(x)
#define _GPUTOPIA_RFN_2(x)  asin(x)
#define _GPUTOPIA_RFN_3(x)  asinh(x)
#define _GPUTOPIA_RFN_4(x)  cos(x)
#define _GPUTOPIA_RFN_5(x)  cosh(x)
#define _GPUTOPIA_RFN_6(x)  acos(x)
#define _GPUTOPIA_RFN_7(x)  acosh(x)
#define _GPUTOPIA_RFN_8(x)  tan(x)
#define _GPUTOPIA_RFN_9(x)  tanh(x)
#define _GPUTOPIA_RFN_10(x) atan(x)
#define _GPUTOPIA_RFN_11(x) atanh(x)
#define _GPUTOPIA_RFN_12(x) cotan(x)
#define _GPUTOPIA_RFN_13(x) cotanh(x)
#define _GPUTOPIA_RFN_14(x) sqr(x)
#define _GPUTOPIA_RFN_15(x) sqrt(x)
#define _GPUTOPIA_RFN_16(x) log(x)
#define _GPUTOPIA_RFN_17(x) exp(x)
#define _GPUTOPIA_RFN_18(x) fabs(x)
#define _GPUTOPIA_RFN_19(x) fabs(x)
#define _GPUTOPIA_RFN_20(x) (x)
#define _GPUTOPIA_RFN_21(x) _rflip_zero(x)
#define _GPUTOPIA_RFN_22(x) ident(x)
#define _GPUTOPIA_RFN_23(x) zero(x)
#define _GPUTOPIA_RFN_24(x) recip(x)
#define _GPUTOPIA_RFN_25(x) ceil(x)
#define _GPUTOPIA_RFN_26(x) floor(x)
#define _GPUTOPIA_RFN_27(x) trunc(x)
#define _GPUTOPIA_RFN_28(x) round(x)

#define _GPUTOPIA_APPLY_COMPLEX_2(id, z) _GPUTOPIA_CFN_##id(z)
#define _GPUTOPIA_APPLY_COMPLEX(id, z) _GPUTOPIA_APPLY_COMPLEX_2(id, z)
#define _GPUTOPIA_APPLY_REAL_2(id, x) _GPUTOPIA_RFN_##id(x)
#define _GPUTOPIA_APPLY_REAL(id, x) _GPUTOPIA_APPLY_REAL_2(id, x)
