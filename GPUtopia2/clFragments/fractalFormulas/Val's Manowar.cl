__parameters:
complex parameter exponent = (2., 0.);
complex parameter A = (1.f, 0.f);
complex parameter B = (0.2f, 0.1f);
__init:
//=====| fractal formula init
        complex z = z0;
        complex z1 = (complex)(0.f, 0.f);
        complex z2 = (complex)(0.f, 0.f);
__loop:
//=========| fractal formula loop
            z = cpow(z, @exponent) + cmul(@A, z1) + cmul(@B, z2) + z0;
            z2 = z1;
            z1 = z;
__bailout:
//=| factal bailout function
    // must always define bailedOut!!!
    bailedOut = (dot(z, z) > bailout);
__functions:
    //=| functions which are usable in the init, loop, and bailout parts