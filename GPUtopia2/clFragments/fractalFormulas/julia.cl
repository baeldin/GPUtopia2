__parameters:
complex parameter exponent = (2., 0.);
complex parameter seed = (-0.6, 0.4);
__init:
//=====| fractal formula init
        complex z = z0;
    __loop:
//=========| fractal formula loop
            //z = (float2)(
            //    z.x * z.x - z.y * z.y + z0.x,
            //    2.f * z.x * z.y + z0.y);
            z = cpow(z, @exponent) + @seed;
__bailout:
//=| factal bailout function
    // must always define bailedOut!!!
    bailedOut = (dot(z, z) > bailout);
__functions:
//=| functions which are usable in the init, loop, and bailout parts
__switch:
formula = "mandelbrot.cl";
exponent = @exponent;