// Multi-mapping test collection for GPUtopia2 Browser

"Inverse Plane" {
__parameters:
complex parameter center = (0., 0.);
real parameter radius = 1.0;
__mapping:
    complex d = z - @center;
    real r2 = max(dot(d, d), (real)1e-12);
    z = @center + (complex)(d.x, -d.y) * (@radius * @radius / r2);
}

"Power Map" {
__parameters:
complex parameter pow = (2., 0.);
__mapping:
    z = cpow(z, @pow);
}

Kaleidoscope {
__parameters:
int parameter folds = 6;
real parameter rotation = 0.0;
__mapping:
    real r = length(z);
    real a = atan2(z.y, z.x) + @rotation;
    real sector = (real)6.283185307179586 / (real)max(@folds, 1);
    a = fmod(fabs(a), sector);
    if (a > (real)0.5 * sector)
        a = sector - a;
    z = (complex)(r * cos(a), r * sin(a));
}

Mobius {
__parameters:
complex parameter a = (1., 0.);
complex parameter b = (0., 0.);
complex parameter c = (0.35, 0.);
complex parameter d = (1., 0.);
__mapping:
    z = cdiv(cmul(@a, z) + @b, cmul(@c, z) + @d);
}

"Trig Ripple" {
__parameters:
real parameter amplitude = 0.15;
real parameter frequency = 4.0;
__mapping:
    z = z + @amplitude * csin(z * @frequency);
}
