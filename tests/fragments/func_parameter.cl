__parameters:
func parameter fn1 = sqr;
func parameter fn2 = abs();
__init:
    complex z = @fn1(z0);
__loop:
    z = applyBoth(z, z0);
__bailout:
    bailedOut = (dot(z, z) > bailout);
__functions:
complex applyBoth(const complex w, const complex c)
{
    const real rx = @fn2(w.x);
    return @fn1(w) + (complex)(rx, (real)0) + c;
}
