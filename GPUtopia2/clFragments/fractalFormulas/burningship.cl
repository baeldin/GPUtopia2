__parameters:
complex parameter exponent = (2., 0.);
__init:
//=====| fractal formula init
        complex z = z0;
__loop:
//=========| fractal formula loop
            z = fabs(z);
            z = (@exponent.y == (real)0 && @exponent.x == (real)2)
                ? csqr_add(z, z0)
                : (cpow(z, @exponent) + z0);
__bailout:
//=| factal bailout function
    // must always define bailedOut!!!
    bailedOut = (dot(z, z) > bailout);
__functions:
//=| functions which are usable in the init, loop, and bailout parts