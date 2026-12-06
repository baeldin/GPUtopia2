
typedef real2 complex;
// typedef float2 complex;

#define i1 ((complex)(0, 1))
#define half_pi 1.570796326794896619231321691639751442;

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

inline real re(const complex z) { return z.x; }
inline real im(const complex z) { return z.y; }
inline real abs(const complex z) { return sqrt(dot(z, z)); }
inline real carg(const complex z) { return _fast_atan2(z.y, z.x); }
inline real angle(const complex z) { return _fast_atan2(z.y, z.x); }
inline complex flip(const complex z) { return (complex)(z.y, z.x); }
inline complex conj(const complex z) { return (complex)(z.x, -z.y); }
inline complex abs_squared(const complex z) { return (complex)(z.x * z.x, z.y * z.y); }
inline complex cabs(const complex z) { return (complex)(absf(z.x), absf(z.y)); }
inline complex rabs(const complex z) { return (complex)(absf(z.x), z.y); }

// operations with two complex arguments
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

// ANALYTICAL FUNCTIONS
// complex log
inline complex clog(const complex z) { return (complex)((real)0.5 * log(dot(z, z)), _fast_atan2(z.y, z.x)); }
inline complex cln(const complex z) { return clog(z); }
inline complex clog2(const complex z) { return (real)(1.0 / 0.693147180559945309417232121458176568) * clog(z); }
inline complex clog10(const complex z) { return (real)(1.0 / 2.302585092994045684017991454684364208) * clog(z); }

// complex exp, sin, cos, tan, pow
inline complex cexp(const complex z)
{
	real c;
	const real s = sincos(z.y, &c);
	return exp(z.x) * (complex)(c, s);
}
inline complex csin(const complex z) {
	real cx;
	const real sx = sincos(z.x, &cx);
	const real ey = exp(z.y);
	const real inv_ey = (real)1.0 / ey;
	return (complex)((real)0.5 * sx * (ey + inv_ey), (real)0.5 * cx * (ey - inv_ey));
}
inline complex ccos(complex z) {
	z.x -= half_pi;
	return csin(z);
}
inline complex ctan(const complex z) { return cdiv(cos(z), sin(z)); }

// pow functions for complex exponents and bases
inline complex __attribute__((overloadable)) cpow(const real x, const complex z)
{
	const real logx = log(x);
	return cexp((complex)(z.x * logx, z.y * logx));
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
