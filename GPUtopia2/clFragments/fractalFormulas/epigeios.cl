__parameters:

__init:
//=====| fractal formula init
        complex z = z0;
    __loop:
//=========| fractal formula loop
         //  z = log(
         //          (
         //           (z*c)/(z+c)
         //          )^3)+c
           z = clog(cpow(cdiv(cmul(z, z0), (z+z0)), 3.f)) + z0;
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
