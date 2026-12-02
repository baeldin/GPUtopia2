__parameters:
complex parameter exponent1 = (2., 0.);
complex parameter exponent2 = (2., 0.);
__init:
//=====| fractal formula init
        complex z = z0;
    __loop:
//=========| fractal formula loop
            //z = (float2)(
            //    z.x * z.x - z.y * z.y + z0.x,
            //    2.f * z.x * z.y + z0.y);
            z = cpow(z, @exponent1) + z0;
            z = cpow(z, @exponent2) + z0;
__bailout:
//=| factal bailout function
    // must always define bailedOut!!!
    bailedOut = (dot(z, z) > bailout);
__functions:
//=| functions which are usable in the init, loop, and bailout parts