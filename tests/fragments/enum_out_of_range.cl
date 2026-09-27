__parameters:
real parameter scale = 1.;
enum parameter shape = 2 {Round, Square};
__init:
complex z = z0;
__loop:
z = cmul(z, z) * @scale + z0;
__bailout:
bailedOut = (dot(z, z) > bailout);
