__parameters:
__init:
//=====| fractal formula init
complex z = z0;
__loop:
//=========| fractal formula loop
            //z = (float2)(
            //    z.x * z.x - z.y * z.y + z0.x,
            //    2.f * z.x * z.y + z0.y);
z = (complex)(z.x * z.x - z.y * z.y + z0.x, -2.f * absf(z.x) * z.y + z0.y);
__bailout:
//=| factal bailout function
    // must always define bailedOut!!!
bailedOut = (dot(z, z) > bailout);
__functions:
//=| functions which are usable in the init, loop, and bailout parts