__parameters:
real parameter scale = 1.;
complex parameter shift = {1., 0.};
__init:
complex z = z0;
__loop:
z = cmul(z, z) * @scale + z0;
__bailout:
bailedOut = (dot(z, z) > bailout);
