__parameters:
complex parameter exponent1 = (2., 0.);
complex parameter exponent2 = (2., 0.);
float parameter coupling_shift = 50.f;
complex parameter c = (0., 0.1);
complex parameter seed = (-0.750456803963, 0.0328866621095);
__init:
//=====| fractal formula init
        complex z = z0;
        int k = 0;
        float kmax = 0.f;
    __loop:
//=========| fractal formula loop
            if (k < kmax)
            {
                z = cpow(z, @exponent1) + @seed;
                k = k + 1;
            } else {
                z = cpow(z, @exponent1) + cmul(@c, cpow(z, @exponent2)) + @seed;
                k = 0;
                kmax += @coupling_shift;
            }
__bailout:
//=| factal bailout function
    // must always define bailedOut!!!
    bailedOut = (dot(z, z) > bailout);
__functions:
//=| functions which are usable in the init, loop, and bailout parts