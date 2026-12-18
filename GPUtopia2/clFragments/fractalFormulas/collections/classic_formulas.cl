// Multi-formula test collection for GPUtopia2 Browser

Mandelbrot {
__parameters:
complex parameter exponent = (2., 0.);
__init:
    complex z = z0;
__loop:
    z = (@exponent.y == (real)0 && @exponent.x == (real)2)
        ? csqr_add(z, z0)
        : (cpow(z, @exponent) + z0);
__bailout:
    bailedOut = (dot(z, z) > bailout);
}

"Burning Ship" {
__parameters:
complex parameter exponent = (2., 0.);
__init:
    complex z = z0;
__loop:
    z = fabs(z);
    z = (@exponent.y == (real)0 && @exponent.x == (real)2)
        ? csqr_add(z, z0)
        : (cpow(z, @exponent) + z0);
__bailout:
    bailedOut = (dot(z, z) > bailout);
}

Tricorn {
__parameters:
complex parameter exponent = (2., 0.);
__init:
    complex z = z0;
__loop:
    z = conj(z);
    z = cpow(z, @exponent) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
}

"Celtic Mandelbrot" {
__parameters:
complex parameter exponent = (2., 0.);
__init:
    complex z = z0;
__loop:
    complex w = cpow(z, @exponent);
    z = (complex)(fabs(w.x), w.y) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
}

"Heart Mandelbrot" {
__parameters:
complex parameter exponent = (2., 0.);
__init:
    complex z = z0;
__loop:
    complex w = (complex)(fabs(z.x), z.y);
    z = cpow(w, @exponent) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
}

Buffalo {
__parameters:
complex parameter exponent = (2., 0.);
__init:
    complex z = z0;
__loop:
    complex w = cpow(fabs(z), @exponent);
    z = fabs(w) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
}

Julia {
__parameters:
complex parameter exponent = (2., 0.);
complex parameter seed = (-0.745, 0.186);
__init:
    complex z = z0;
__loop:
    z = cpow(z, @exponent) + @seed;
__bailout:
    bailedOut = (dot(z, z) > bailout);
}

Phoenix {
__parameters:
complex parameter c = (0.5667, 0.);
complex parameter p = (-0.5, 0.);
__init:
    complex z = (complex)(z0.y, z0.x);
    complex zPrev = (complex)((real)0., (real)0.);
__loop:
    complex next = cmul(z, z) + @c + cmul(@p, zPrev);
    zPrev = z;
    z = next;
__bailout:
    bailedOut = (dot(z, z) > bailout);
}

"Cubic Multibrot" {
__parameters:
real parameter mix = 1.0;
__init:
    complex z = z0;
__loop:
    z = cmul(cmul(z, z), z) * @mix + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
}

"Func Mandelbrot" {
__parameters:
func parameter fn = sqr;
complex parameter weight = (1., 0.);
__init:
    complex z = z0;
__loop:
    z = cmul(@fn(z), @weight) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
}
