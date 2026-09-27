__parameters:
real parameter scale = 1.;
__init:
complex z = z0;
__loop:
z = cmul(z, z) * @scale + z0;
__bailout:
bailedOut = (dot(z, z) > bailout);
__functions:
real scaled(const real v)
{
    return v * @scale;
}
