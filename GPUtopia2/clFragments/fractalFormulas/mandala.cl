__parameters:
complex parameter exp1 = (2., 0.);
complex parameter exp2 = (2., 0.);
__init:
//=====| fractal formula init
        complex z = z0; // (float2)(0.f, 0.f);
        complex exp2inv = cdiv((complex)(1., 0.), @exp2);
    __loop:
//=========| fractal formula loop
            z = cabs(cpow(z, @exp1));
            z = cpow(z, exp2inv);
            z += z0;
__bailout:
//=| factal bailout function
    // must always define bailedOut!!!
    bailedOut = (dot(z, z) > bailout);
__functions:
//=| functions which are usable in the init, loop, and bailout parts