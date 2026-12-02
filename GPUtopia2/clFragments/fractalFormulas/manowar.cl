__parameters:
complex parameter exponent = (2., 0.);
__init:
//=====| fractal formula init
        complex z = z0;
        complex zf_old = z;
        complex z1 = z;
__loop:
//=========| fractal formula loop
            zf_old = z;
            z = cpow(z, @exponent) + z1 + z0;
            z1 = zf_old;
__bailout:
//=| factal bailout function
    // must always define bailedOut!!!
    bailedOut = (dot(z, z) > bailout);
__functions:
    //=| functions which are usable in the init, loop, and bailout parts