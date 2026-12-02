__parameters:
    float parameter c1 = 0.01f;
    float parameter f1 = 5.f;
    float parameter c2 = 0.05f;
    float parameter f2 = 15.f;
    float parameter c3 = 0.005f;
    float parameter f3 = 45.f;
    complex parameter offset = (0., 0.001);
__init:
//=====| fractal formula init
        real2 z = z0;
        real x_old = 0.f;
__loop:
//=========| fractal formula loop
            z += (real2)(
                @c1 * cos(@f1 * z.y) + @c2 * cos (@f2 * z.y) + @c3 * cos(@f3 * z.y),
                @c1 * cos(@f1 * z.x) + @c2 * cos (@f2 * z.x) + @c3 * cos(@f3 * z.x)) + @offset;
            x_old = z.x * z.x - z.y * z.y + z0.x;
            z = (real2)(
                x_old,
                2.f * z.x * z.y + z0.y);
__bailout:
//=| factal bailout function
    // must always define bailedOut!!!
    bailedOut = (dot(z, z) > bailout*bailout);
__functions:
// nothing