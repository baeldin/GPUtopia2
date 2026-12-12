__parameters:
complex parameter exponent = (2., 0.);
func parameter fn1 = ident;
real parameter t = 1.;
enum parameter test = 0 {Two, Three, ExponentArgument};
__init:
//=====| fractal formula init
        complex z = z0;
        complex c = z0;
    __loop:
//=========| fractal formula loop
             z = cpow(z, @exponent) + c;
             c = @t * @fn1(c) + (1. - @t) * c;
__bailout:
//=| factal bailout function
    // must always define bailedOut!!!
    bailedOut = (dot(z, z) > bailout);
__functions:
//=| functions which are usable in the init, loop, and bailout parts
float t(int i,
    float b)
{
    return 2.f*(float)i+b;
}
