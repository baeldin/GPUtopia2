__parameters:
// Iterations of the Riemann zeta function zeta(s) = sum of k^-s over k >= 1,
// continued to the whole plane except for the pole at s = 1.
//   Mandelbrot: z -> zeta(z) + c, starting at z = c
//   Julia:      z -> zeta(z) + seed
//               zeta(z) tends to 1 to the right, so orbits only escape to the
//               left or through the pole; a large bailout (1000s) shows much
//               more of the structure than a small one.
//   Newton:     z -> z - relaxation * zeta(z) / zeta'(z), which finds the
//               zeros: the trivial ones at -2, -4, ... and the ones on the
//               critical line Re(z) = 1/2 (1/2 +- 14.13i, +- 21.02i, ...).
//               Bails out once a step is shorter than the tolerance, or when
//               |z| passes 1000; the bailout setting is not used.
enum parameter variant = 0 {Mandelbrot, Julia, Newton};
complex parameter seed = (-0.5, 0.5);
complex parameter relaxation = (1., 0.);
real parameter tolerance = 0.00001;
__init:
    complex z = z0;
    complex zold = z0;
__loop:
    zold = z;
    if (@variant == 0)
        z = zeta(z) + z0;
    else if (@variant == 1)
        z = zeta(z) + @seed;
    else
        z -= cmul(@relaxation, zetaNewtonStep(z));
__bailout:
    // !(a < b) rather than a >= b, so that a NaN orbit bails out as well
    if (@variant == 2)
        bailedOut = dot(z - zold, z - zold) < @tolerance * @tolerance || !(dot(z, z) < 1e6f);
    else
        bailedOut = !(dot(z, z) <= bailout);
__functions:
// zeta(s) is summed directly (Euler-Maclaurin) for Re(s) >= -1, and taken
// from the functional equation
//   zeta(s) = 2^s pi^(s-1) sin(pi s/2) Gamma(1-s) zeta(1-s)
// further left, where 1-s lies in the summed half plane. The number of terms
// grows with |Im(s)|. Measured against mpmath, the relative error is about
// 1e-6 in single and 1e-13 in double precision up to |Im(s)| = 200, and stays
// below 1e-3 (single) and 1e-6 (double) up to |Im(s)| = 1000, where the
// number of terms stops growing.
//
// Performance notes:
// - Terms k^-s are factored as k = m * 2^a * 3^b * 5^c with a precomputed
//   log table for integers coprime to 30, evaluating exp/trig on only ~27%
//   of terms and avoiding log() inside the sum.
// - Small |Im(s)| (<= 10) uses unrolled smooth-n fast paths (2-3 exp/trig
//   calls in FP32, 3-4 in FP64); large Re(s) uses a short direct Dirichlet
//   sum independent of Im(s).
// - Euler-Maclaurin corrections use Horner's form with a single reciprocal.
// - Reflection uses Stirling's series for ln(Gamma) and digamma, exact
//   power-of-two modulo reductions for sin/cot (exact zeros at -2, -4, ...),
//   and a single zetaSum call site to avoid wavefront serialization across
//   Re(s) = -1.
// - Newton computes (zeta, zeta') analytically in one pass (and via the
//   logarithmic derivative of the functional equation for Re(s) < -1).
#ifdef USE_DOUBLE
__constant int zetaTerms = 16;          // terms summed directly for |Im(s)| > 10
__constant real zetaTermsPerIm = 0.3;   // extra terms per unit of |Im(s)|
__constant int zetaCorrections = 10;    // Euler-Maclaurin correction terms, at most 10
__constant real zetaDirectMaxRe = 53.0; // Re(s) above which zeta(s) == 1 to machine precision
__constant real zetaDirect2Re = 34.0;   // Re(s) above which 1 + 2^-s suffices
__constant real zetaDirect3Re = 25.0;   // Re(s) above which 1 + 2^-s + 3^-s suffices
__constant real zetaDirect5Re = 19.0;   // Re(s) above which k = 1..5 suffices
__constant real zetaDirectC = 36.0;     // -ln(eps) for general direct-sum cutoff
__constant real zetaLogSinCutoff = 20.0;
#else
__constant int zetaTerms = 8;
__constant real zetaTermsPerIm = 0.25;
__constant int zetaCorrections = 6;
__constant real zetaDirectMaxRe = 24.0;
__constant real zetaDirect2Re = 16.0;
__constant real zetaDirect3Re = 12.0;
__constant real zetaDirect5Re = 9.5;
__constant real zetaDirectC = 17.5;
__constant real zetaLogSinCutoff = 10.0;
#endif
__constant real zetaMaxExtraTerms = 256.;
// zeta grows faster than exponentially to the left; it is capped at e^40 so
// that orbits stay finite and bail out instead of turning into NaN
__constant real zetaMaxLog = 40.;

__constant real zetaPi = 3.14159265358979323846;
__constant real zetaLog2 = 0.69314718055994530942;
__constant real zetaLog3 = 1.09861228866810969140;
__constant real zetaLog5 = 1.60943791243410037460;
__constant real zetaLog6 = 1.79175946922805500081;
__constant real zetaLog7 = 1.94591014905531330511;
__constant real zetaLog10 = 2.30258509299404568402;
__constant real zetaLogPi = 1.14472988584940017414;
__constant real zetaLog2Pi = 1.83787706640934548356;
__constant real zetaLog2E = 1.44269504088896340736;

// B_2j / (2j)!, j = 1..10
__constant real zetaBernoulli[10] = {
    8.3333333333333333333e-2, -1.3888888888888888889e-3, 3.3068783068783068783e-5,
    -8.2671957671957671958e-7, 2.0876756987868098979e-8, -5.2841901386874931848e-10,
    1.3382536530684678833e-11, -3.3896802963225828668e-13, 8.5860620562778445641e-15,
    -2.1748686985580618730e-16 };

// Stirling coefficients B_{2j} / (2j * (2j - 1)) for lnGamma, j = 1..7
__constant real zetaStirling[7] = {
    8.3333333333333333333e-2, -2.7777777777777777778e-3, 7.9365079365079365079e-4,
    -5.9523809523809523810e-4, 8.4175084175084175084e-4, -1.9175269175269175269e-3,
    6.4102564102564102564e-3 };

// Stirling coefficients B_{2j} / (2j) for digamma, j = 1..7
__constant real zetaDigammaCoeff[7] = {
    8.3333333333333333333e-2, -8.3333333333333333333e-3, 3.9682539682539682540e-3,
    -4.1666666666666666667e-3, 7.5757575757575757576e-3, -2.1092796092796092796e-2,
    8.3333333333333333333e-2 };

// Integers in [1, 272] coprime to 30, plus sentinel 277, and their natural logs
__constant ushort zetaBaseK[74] = {
    1, 7, 11, 13, 17, 19, 23, 29, 31, 37, 41, 43, 47, 49, 53, 59, 61, 67, 71, 73,
    77, 79, 83, 89, 91, 97, 101, 103, 107, 109, 113, 119, 121, 127, 131, 133, 137,
    139, 143, 149, 151, 157, 161, 163, 167, 169, 173, 179, 181, 187, 191, 193, 197,
    199, 203, 209, 211, 217, 221, 223, 227, 229, 233, 239, 241, 247, 251, 253, 257,
    259, 263, 269, 271, 277 };

__constant real zetaBaseLog[73] = {
    0.00000000000000000e+00, 1.94591014905531323e+00, 2.39789527279837067e+00, 2.56494935746153674e+00,
    2.83321334405621617e+00, 2.94443897916644026e+00, 3.13549421592914968e+00, 3.36729582998647414e+00,
    3.43398720448514627e+00, 3.61091791264422435e+00, 3.71357206670430795e+00, 3.76120011569356238e+00,
    3.85014760171005843e+00, 3.89182029811062646e+00, 3.97029191355212197e+00, 4.07753744390571971e+00,
    4.11087386417331135e+00, 4.20469261939096572e+00, 4.26267987704131546e+00, 4.29045944114839095e+00,
    4.34380542185368412e+00, 4.36944785246702150e+00, 4.41884060779659826e+00, 4.48863636973213964e+00,
    4.51085950651684975e+00, 4.57471097850338282e+00, 4.61512051684125968e+00, 4.63472898822963586e+00,
    4.67282883446190578e+00, 4.69134788222914345e+00, 4.72738781871234082e+00, 4.77912349311152962e+00,
    4.79579054559674134e+00, 4.84418708645859120e+00, 4.87519732320115118e+00, 4.89034912822175372e+00,
    4.91998092582812507e+00, 4.93447393313069149e+00, 4.96284463025990696e+00, 5.00394630594545919e+00,
    5.01727983681492429e+00, 5.05624580534830770e+00, 5.08140436498446313e+00, 5.09375020080676233e+00,
    5.11799381241675544e+00, 5.12989871492307348e+00, 5.15329159449777929e+00, 5.18738580584075493e+00,
    5.19849703126582607e+00, 5.23110861685458683e+00, 5.25227342804662989e+00, 5.26269018890488560e+00,
    5.28320372873798849e+00, 5.29330482472449226e+00, 5.31320597904178715e+00, 5.34233425196481093e+00,
    5.35185813347606665e+00, 5.37989735354045973e+00, 5.39816270151775246e+00, 5.40717177146011885e+00,
    5.42495001748140293e+00, 5.43372200355423995e+00, 5.45103845356570016e+00, 5.47646355193151102e+00,
    5.48479693349065478e+00, 5.50938833662797744e+00, 5.52545293913178348e+00, 5.53338948872752034e+00,
    5.54907608489522008e+00, 5.55682806169953736e+00, 5.57215403217776473e+00, 5.59471137960183906e+00,
    5.60211882087970103e+00 };

// Hardware-fast transcendentals in FP32, full IEEE precision in FP64
inline complex zetaKPow(const real logk, const real ax, const real ay)
{
#ifdef USE_DOUBLE
    real c;
    const real sn = sincos(ay * logk, &c);
    return exp2(ax * logk) * (complex)(c, sn);
#else
    const real ang = ay * logk;
    return native_exp2(ax * logk) * (complex)(native_cos(ang), native_sin(ang));
#endif
}

inline complex zetaCexp(const complex w)
{
#ifdef USE_DOUBLE
    return cexp(w);
#else
    return native_exp(w.x) * (complex)(native_cos(w.y), native_sin(w.y));
#endif
}

inline complex zetaClog(const complex w)
{
#ifdef USE_DOUBLE
    return clog(w);
#else
    return (complex)(0.5f * native_log(dot(w, w)), atan2(w.y, w.x));
#endif
}

// Sum of k^-s for k = 1..n-1 using k = m * 2^a * 3^b * 5^c factorization
complex zetaPartialSum(const int n, const real ax, const real ay)
{
    const complex p2 = zetaKPow(zetaLog2, ax, ay);
    const complex p3 = zetaKPow(zetaLog3, ax, ay);
    const complex p5 = zetaKPow(zetaLog5, ax, ay);
    complex sum = (complex)(0.f, 0.f);
    const int halfN = (n + 1) >> 1;

    int idx = 0;
    for (; ; idx++)
    {
        const int m = (int)zetaBaseK[idx];
        if (m >= halfN) break;
        complex v5 = (idx == 0) ? (complex)(1.f, 0.f) : zetaKPow(zetaBaseLog[idx], ax, ay);
        for (int k5 = m; ; )
        {
            complex v3 = v5;
            for (int k3 = k5; ; )
            {
                complex v2 = v3;
                for (int k2 = k3; ; )
                {
                    sum += v2;
                    k2 <<= 1;
                    if (k2 >= n) break;
                    v2 = cmul(v2, p2);
                }
                k3 *= 3;
                if (k3 >= n) break;
                v3 = cmul(v3, p3);
            }
            k5 *= 5;
            if (k5 >= n) break;
            v5 = cmul(v5, p5);
        }
    }
    for (; ; idx++)
    {
        const int m = (int)zetaBaseK[idx];
        if (m >= n) break;
        sum += zetaKPow(zetaBaseLog[idx], ax, ay);
    }
    return sum;
}

// Sum of k^-s and its derivative -ln(k)*k^-s for k = 1..n-1, packed as (sum, dsum)
real4 zetaPartialSumAndDeriv(const int n, const real ax, const real ay)
{
    const complex p2 = zetaKPow(zetaLog2, ax, ay);
    const complex p3 = zetaKPow(zetaLog3, ax, ay);
    const complex p5 = zetaKPow(zetaLog5, ax, ay);
    complex sum = (complex)(0.f, 0.f);
    complex dsum = (complex)(0.f, 0.f);
    const int halfN = (n + 1) >> 1;

    int idx = 0;
    for (; ; idx++)
    {
        const int m = (int)zetaBaseK[idx];
        if (m >= halfN) break;
        const real lm = zetaBaseLog[idx];
        complex v5 = (idx == 0) ? (complex)(1.f, 0.f) : zetaKPow(lm, ax, ay);
        real l5 = lm;
        for (int k5 = m; ; )
        {
            complex v3 = v5;
            real l3 = l5;
            for (int k3 = k5; ; )
            {
                complex v2 = v3;
                real l2 = l3;
                for (int k2 = k3; ; )
                {
                    sum += v2;
                    dsum -= l2 * v2;
                    k2 <<= 1;
                    if (k2 >= n) break;
                    v2 = cmul(v2, p2);
                    l2 += zetaLog2;
                }
                k3 *= 3;
                if (k3 >= n) break;
                v3 = cmul(v3, p3);
                l3 += zetaLog3;
            }
            k5 *= 5;
            if (k5 >= n) break;
            v5 = cmul(v5, p5);
            l5 += zetaLog5;
        }
    }
    for (; ; idx++)
    {
        const int m = (int)zetaBaseK[idx];
        if (m >= n) break;
        const real lm = zetaBaseLog[idx];
        const complex v = zetaKPow(lm, ax, ay);
        sum += v;
        dsum -= lm * v;
    }
    return (real4)(sum.x, sum.y, dsum.x, dsum.y);
}

// Euler-Maclaurin summation; valid for Re(s) >= -1
complex zetaSum(const complex s)
{
    if (s.x >= zetaDirectMaxRe)
        return (complex)(1.f, 0.f);
    const real ax = -s.x * zetaLog2E;
    const real ay = -s.y;
    if (s.x >= zetaDirect5Re)
    {
        const complex p2 = zetaKPow(zetaLog2, ax, ay);
        if (s.x >= zetaDirect2Re)
            return (complex)(1.f, 0.f) + p2;
        const complex p3 = zetaKPow(zetaLog3, ax, ay);
        if (s.x >= zetaDirect3Re)
            return (complex)(1.f, 0.f) + p2 + p3;
        return (complex)(1.f, 0.f) + p2 + p3 + cmul(p2, p2) + zetaKPow(zetaLog5, ax, ay);
    }

    const complex sMinus1 = s - (complex)(1.f, 0.f);
    if (sMinus1.x == 0.f && sMinus1.y == 0.f)
        return (complex)(exp(zetaMaxLog), 0.f); // the pole

    const real absY = fabs(s.y);
    int n;
    complex sum;
    complex nPow;
#ifdef USE_DOUBLE
    if (absY <= 10.0)
    {
        const complex p2 = zetaKPow(zetaLog2, ax, ay);
        const complex p3 = zetaKPow(zetaLog3, ax, ay);
        const complex p5 = zetaKPow(zetaLog5, ax, ay);
        const complex p4 = cmul(p2, p2);
        if (absY <= 3.0)
        {
            // n = 6: k = 1..5, nPow = 6^-s = p2*p3 (3 cexp calls; err < 1e-13)
            n = 6;
            sum = (complex)(1.f, 0.f) + p2 + p3 + p4 + p5;
            nPow = cmul(p2, p3);
        }
        else
        {
            // n = 10: k = 1..9, nPow = 10^-s = p2*p5 (4 cexp calls; err < 2e-14)
            n = 10;
            const complex p6 = cmul(p2, p3);
            const complex p7 = zetaKPow(zetaLog7, ax, ay);
            const complex p8 = cmul(p4, p2);
            const complex p9 = cmul(p3, p3);
            sum = (complex)(1.f, 0.f) + p2 + p3 + p4 + p5 + p6 + p7 + p8 + p9;
            nPow = cmul(p2, p5);
        }
    }
#else
    if (absY <= 10.f)
    {
        const complex p2 = zetaKPow(zetaLog2, ax, ay);
        const complex p3 = zetaKPow(zetaLog3, ax, ay);
        const complex p4 = cmul(p2, p2);
        if (absY <= 5.f)
        {
            // n = 4: k = 1..3, nPow = 4^-s = p2^2 (2 cexp calls; err <= 1.5e-7)
            n = 4;
            sum = (complex)(1.f, 0.f) + p2 + p3;
            nPow = p4;
        }
        else
        {
            // n = 6: k = 1..5, nPow = 6^-s = p2*p3 (3 cexp calls; err <= 1.6e-7)
            n = 6;
            sum = (complex)(1.f, 0.f) + p2 + p3 + p4 + zetaKPow(zetaLog5, ax, ay);
            nPow = cmul(p2, p3);
        }
    }
#endif
    else
    {
        n = zetaTerms + (int)fmin(absY * zetaTermsPerIm, zetaMaxExtraTerms);
        bool useDirect = false;
        int count = n;
        if (s.x >= 3.f)
        {
            const real mEst = exp2((zetaDirectC * zetaLog2E) / s.x);
            if (mEst < (real)n)
            {
                const int m = (int)ceil(mEst) + 1;
                if (m <= n)
                {
                    count = m;
                    useDirect = true;
                }
            }
        }
        sum = zetaPartialSum(count, ax, ay);
        if (useDirect)
            return sum;
        nPow = zetaKPow(log((real)n), ax, ay);
    }

    // the tail from n on: n^(1-s) / (s-1) + n^-s / 2 + Horner Euler-Maclaurin corrections
    const real invN = 1.f / (real)n;
    const real invN2 = invN * invN;
    sum += cdiv((real)n * nPow, sMinus1) + 0.5f * nPow;
    const complex s2n = cmul(s, s) * invN2;
    const complex sn = s * invN2;
    complex corr = (complex)(zetaBernoulli[zetaCorrections - 1], 0.f);
    for (int j = zetaCorrections - 1; j >= 1; j--)
    {
        const complex p = s2n + (real)(4 * j - 1) * sn + (complex)((real)(2 * j * (2 * j - 1)) * invN2, 0.f);
        corr = cmul(corr, p);
        corr.x += zetaBernoulli[j - 1];
    }
    sum += cmul(cmul(s, nPow) * invN, corr);
    return sum;
}

// Simultaneous Euler-Maclaurin for (zeta(s), zeta'(s)) when Re(s) >= -1
real4 zetaSumAndDeriv(const complex s)
{
    const real ax = -s.x * zetaLog2E;
    const real ay = -s.y;
    // Derivative starts at k = 2 (-ln(2)*2^-s), so relative truncation scales as (m/2)^-s
    if (s.x >= zetaDirectMaxRe)
    {
        const complex p2 = zetaKPow(zetaLog2, ax, ay);
        const complex p3 = zetaKPow(zetaLog3, ax, ay);
        const complex dv = -zetaLog2 * p2 - zetaLog3 * p3;
        return (real4)(1.f, 0.f, dv.x, dv.y);
    }
    if (s.x >= zetaDirect2Re)
    {
        const complex p2 = zetaKPow(zetaLog2, ax, ay);
        const complex p3 = zetaKPow(zetaLog3, ax, ay);
        const complex p4 = cmul(p2, p2);
        const complex p5 = zetaKPow(zetaLog5, ax, ay);
        const complex v = (complex)(1.f, 0.f) + p2 + p3 + p4 + p5;
        const complex dv = -zetaLog2 * p2 - zetaLog3 * p3 - (2.f * zetaLog2) * p4 - zetaLog5 * p5;
        return (real4)(v.x, v.y, dv.x, dv.y);
    }

    const complex sMinus1 = s - (complex)(1.f, 0.f);
    if (sMinus1.x == 0.f && sMinus1.y == 0.f)
        return (real4)(exp(zetaMaxLog), 0.f, 0.f, 0.f);

    const real absY = fabs(s.y);
    int n;
    complex sum;
    complex dsum;
    complex nPow;
    real logN;
#ifdef USE_DOUBLE
    if (absY <= 10.0)
    {
        const complex p2 = zetaKPow(zetaLog2, ax, ay);
        const complex p3 = zetaKPow(zetaLog3, ax, ay);
        const complex p5 = zetaKPow(zetaLog5, ax, ay);
        const complex p4 = cmul(p2, p2);
        if (absY <= 3.0)
        {
            n = 6;
            sum = (complex)(1.f, 0.f) + p2 + p3 + p4 + p5;
            dsum = -zetaLog2 * p2 - zetaLog3 * p3 - (2.f * zetaLog2) * p4 - zetaLog5 * p5;
            nPow = cmul(p2, p3);
            logN = zetaLog6;
        }
        else
        {
            n = 10;
            const complex p6 = cmul(p2, p3);
            const complex p7 = zetaKPow(zetaLog7, ax, ay);
            const complex p8 = cmul(p4, p2);
            const complex p9 = cmul(p3, p3);
            sum = (complex)(1.f, 0.f) + p2 + p3 + p4 + p5 + p6 + p7 + p8 + p9;
            dsum = -zetaLog2 * p2 - zetaLog3 * p3 - (2.f * zetaLog2) * p4 - zetaLog5 * p5
                - zetaLog6 * p6 - zetaLog7 * p7 - (3.f * zetaLog2) * p8 - (2.f * zetaLog3) * p9;
            nPow = cmul(p2, p5);
            logN = zetaLog10;
        }
    }
#else
    if (absY <= 10.f)
    {
        const complex p2 = zetaKPow(zetaLog2, ax, ay);
        const complex p3 = zetaKPow(zetaLog3, ax, ay);
        const complex p4 = cmul(p2, p2);
        if (absY <= 5.f)
        {
            n = 4;
            sum = (complex)(1.f, 0.f) + p2 + p3;
            dsum = -zetaLog2 * p2 - zetaLog3 * p3;
            nPow = p4;
            logN = 2.f * zetaLog2;
        }
        else
        {
            n = 6;
            const complex p5 = zetaKPow(zetaLog5, ax, ay);
            sum = (complex)(1.f, 0.f) + p2 + p3 + p4 + p5;
            dsum = -zetaLog2 * p2 - zetaLog3 * p3 - (2.f * zetaLog2) * p4 - zetaLog5 * p5;
            nPow = cmul(p2, p3);
            logN = zetaLog6;
        }
    }
#endif
    else
    {
        n = zetaTerms + (int)fmin(absY * zetaTermsPerIm, zetaMaxExtraTerms);
        bool useDirect = false;
        int count = n;
        if (s.x >= 3.f)
        {
            const real mEst = 2.f * exp2((zetaDirectC * zetaLog2E) / s.x);
            if (mEst < (real)n)
            {
                const int m = (int)ceil(mEst) + 1;
                if (m <= n)
                {
                    count = m;
                    useDirect = true;
                }
            }
        }
        const real4 sd = zetaPartialSumAndDeriv(count, ax, ay);
        if (useDirect)
            return sd;
        sum = sd.xy;
        dsum = sd.zw;
        logN = log((real)n);
        nPow = zetaKPow(logN, ax, ay);
    }

    const real invN = 1.f / (real)n;
    const real invN2 = invN * invN;
    const complex invSm1 = cdiv((complex)(1.f, 0.f), sMinus1);
    const complex t1 = cmul((real)n * nPow, invSm1);
    sum += t1 + 0.5f * nPow;
    dsum -= cmul(t1, invSm1 + (complex)(logN, 0.f)) + (0.5f * logN) * nPow;

    const complex s2n = cmul(s, s) * invN2;
    const complex sn = s * invN2;
    complex corr = (complex)(zetaBernoulli[zetaCorrections - 1], 0.f);
    complex dcorr = (complex)(0.f, 0.f);
    for (int j = zetaCorrections - 1; j >= 1; j--)
    {
        const complex p = s2n + (real)(4 * j - 1) * sn + (complex)((real)(2 * j * (2 * j - 1)) * invN2, 0.f);
        const complex dp = 2.f * sn + (complex)((real)(4 * j - 1) * invN2, 0.f);
        dcorr = cmul(dcorr, p) + cmul(corr, dp);
        corr = cmul(corr, p);
        corr.x += zetaBernoulli[j - 1];
    }
    const complex f = cmul(s, nPow) * invN;
    const complex df = cmul((complex)(1.f, 0.f) - logN * s, nPow) * invN;
    sum += cmul(f, corr);
    dsum += cmul(df, corr) + cmul(f, dcorr);
    return (real4)(sum.x, sum.y, dsum.x, dsum.y);
}

// Stirling approximation of log(Gamma(w)) for Re(w) > 2
complex lnGamma(complex w)
{
    complex shift = (complex)(0.f, 0.f);
#ifdef USE_DOUBLE
    if (dot(w, w) < 64.f)
    {
        complex prod = cmul(w, w + (complex)(1.f, 0.f));
        prod = cmul(prod, cmul(w + (complex)(2.f, 0.f), w + (complex)(3.f, 0.f)));
        prod = cmul(prod, cmul(w + (complex)(4.f, 0.f), w + (complex)(5.f, 0.f)));
        shift = zetaClog(prod);
        w.x += 6.f;
    }
    const complex invW = cdiv((complex)(1.f, 0.f), w);
    const complex invW2 = cmul(invW, invW);
    complex poly = (complex)(zetaStirling[6], 0.f);
    for (int j = 5; j >= 0; j--)
    {
        poly = cmul(poly, invW2);
        poly.x += zetaStirling[j];
    }
#else
    if (dot(w, w) < 16.f)
    {
        shift = zetaClog(cmul(w, w + (complex)(1.f, 0.f)));
        w.x += 2.f;
    }
    const complex invW = cdiv((complex)(1.f, 0.f), w);
    const complex invW2 = cmul(invW, invW);
    complex poly = (complex)(zetaStirling[2], 0.f);
    poly = cmul(poly, invW2);
    poly.x += zetaStirling[1];
    poly = cmul(poly, invW2);
    poly.x += zetaStirling[0];
#endif
    return (complex)(0.5f * zetaLog2Pi, 0.f)
        + cmul(w - (complex)(0.5f, 0.f), zetaClog(w)) - w
        + cmul(invW, poly) - shift;
}

// Stirling approximation of digamma psi(w) = Gamma'(w)/Gamma(w) for Re(w) > 2
complex zetaDigamma(complex w)
{
    complex shift = (complex)(0.f, 0.f);
#ifdef USE_DOUBLE
    if (dot(w, w) < 64.f)
    {
        for (int r = 0; r < 6; r++)
            shift += cdiv((complex)(1.f, 0.f), w + (complex)((real)r, 0.f));
        w.x += 6.f;
    }
    const complex invW = cdiv((complex)(1.f, 0.f), w);
    const complex invW2 = cmul(invW, invW);
    complex poly = (complex)(zetaDigammaCoeff[6], 0.f);
    for (int j = 5; j >= 0; j--)
    {
        poly = cmul(poly, invW2);
        poly.x += zetaDigammaCoeff[j];
    }
#else
    if (dot(w, w) < 16.f)
    {
        shift = cdiv((complex)(1.f, 0.f), w) + cdiv((complex)(1.f, 0.f), w + (complex)(1.f, 0.f));
        w.x += 2.f;
    }
    const complex invW = cdiv((complex)(1.f, 0.f), w);
    const complex invW2 = cmul(invW, invW);
    complex poly = (complex)(zetaDigammaCoeff[2], 0.f);
    poly = cmul(poly, invW2);
    poly.x += zetaDigammaCoeff[1];
    poly = cmul(poly, invW2);
    poly.x += zetaDigammaCoeff[0];
#endif
    return zetaClog(w) - 0.5f * invW - cmul(invW2, poly) - shift;
}

// log(sin(pi * s / 2)), without overflow for large |Im(s)|. Only its exp is
// used, so any branch of the log will do.
complex logSinHalfPi(complex s)
{
    const bool lower = s.y < 0.f;
    if (lower) s.y = -s.y; // sin(conj(w)) = conj(sin(w))
    // Exact modulo-4 and modulo-2 reductions (powers of 2): sx2 == 0 exactly at even integers
    const real sx = s.x - 4.f * round(0.25f * s.x);
    const real sx2 = sx - 2.f * round(0.5f * sx);
    const real wy = (0.5f * zetaPi) * s.y;
    const real wx = (0.5f * zetaPi) * sx;
    complex l = (complex)(wy - zetaLog2, 0.5f * zetaPi - wx);
    if (wy < zetaLogSinCutoff)
    {
        const complex e2iw = zetaCexp((complex)(-2.f * wy, zetaPi * sx2));
        l += zetaClog((complex)(1.f, 0.f) - e2iw);
    }
    if (lower) l.y = -l.y;
    return l;
}

// log(2^s pi^(s-1) sin(pi s/2) Gamma(1-s)), the factor in the functional equation
complex zetaReflectionLog(const complex s)
{
    return zetaLog2Pi * s - (complex)(zetaLogPi, 0.f)
        + logSinHalfPi(s) + lnGamma((complex)(1.f, 0.f) - s);
}

// Single zetaSum call site so wavefronts straddling Re(s) = -1 evaluate it in lockstep
complex zeta(const complex s)
{
    const bool reflect = s.x < -1.f;
    const complex arg = reflect ? ((complex)(1.f, 0.f) - s) : s;
    complex val = zetaSum(arg);
    if (reflect)
    {
        complex l = zetaReflectionLog(s);
        l.x = fmin(l.x, zetaMaxLog);
        val = cmul(zetaCexp(l), val);
    }
    return val;
}

// Exact analytic zeta(s) / zeta'(s) with a single zetaSumAndDeriv call site.
// For Re(s) < -1, uses the logarithmic derivative of the functional equation:
//   zeta'(s)/zeta(s) = ln(2*pi) + (pi/2)*cot(pi*s/2) - psi(1-s) - zeta'(1-s)/zeta(1-s)
complex zetaNewtonStep(const complex s)
{
    const bool reflect = s.x < -1.f;
    const complex arg = reflect ? ((complex)(1.f, 0.f) - s) : s;
    real4 sd = (real4)(1.f, 0.f, 0.f, 0.f);
    if (!reflect || arg.x < zetaDirectMaxRe)
        sd = zetaSumAndDeriv(arg);

    if (!reflect)
    {
        const complex dv = sd.zw;
        const real dd = dot(dv, dv);
        if (!(dd > 0.f) || isinf(dd))
            return (complex)(0.f, 0.f);
        return cdiv(sd.xy, dv);
    }

    const bool lower = s.y < 0.f;
    const real sy = lower ? -s.y : s.y;
    const real sx = s.x - 4.f * round(0.25f * s.x);
    const real sx2 = sx - 2.f * round(0.5f * sx);
    const real wy = (0.5f * zetaPi) * sy;
    complex cotW = (complex)(0.f, -1.f);
    if (wy < zetaLogSinCutoff)
    {
        const complex e2iw = zetaCexp((complex)(-2.f * wy, zetaPi * sx2));
        const complex denom = (complex)(1.f, 0.f) - e2iw;
        const real d2 = dot(denom, denom);
        if (!(d2 > 0.f))
            return (complex)(0.f, 0.f); // exact trivial zero
        const complex q = cdiv((complex)(1.f, 0.f) + e2iw, denom);
        cotW = (complex)(q.y, -q.x);
    }
    if (lower) cotW.y = -cotW.y;

    complex logDeriv = (complex)(zetaLog2Pi, 0.f) + (0.5f * zetaPi) * cotW - zetaDigamma(arg);
    if (arg.x < zetaDirectMaxRe)
        logDeriv -= cdiv(sd.zw, sd.xy);
    const real dd = dot(logDeriv, logDeriv);
    if (!(dd > 0.f) || isinf(dd))
        return (complex)(0.f, 0.f);
    return cdiv((complex)(1.f, 0.f), logDeriv);
}
