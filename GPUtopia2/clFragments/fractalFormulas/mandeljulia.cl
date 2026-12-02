__parameters:
complex parameter julia = (-0.6, 0.4);
__init:
//=====| fractal formula init
        complex z = (complex)(0.f, 0.f);
__loop:
//=========| fractal formula loop
            z = (complex)(
                z.x * z.x - z.y * z.y + z0.x,
                2.f * z.x * z.y + z0.y);
            z = (complex)(
                z.x * z.x - z.y * z.y + @julia.x,
                2.f * z.x * z.y + @julia.y);
__bailout:
//=| factal bailout function
    // must always define bailedOut!!!
    bailedOut = (dot(z, z) > bailout);
__functions:
//=| functions which are usable in the init, loop, and bailout parts