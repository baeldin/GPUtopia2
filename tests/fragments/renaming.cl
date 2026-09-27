__parameters:
real parameter scale = 1.; // a comment after a parameter
// a comment line and a blank line between parameters

enum parameter shape = 1 {Round, Square};
complex parameter shift = (-0.5, .25f);
__init:
    complex z = z0 + @shift;   // z belongs to the template and stays z
    real x = 0.;               // renamed; z.x below is a member and stays
    real scale = 2.;           // a variable may share a parameter's name
__loop:
    // comments are left alone: x, @scale, helper
    x = z.x * @scale * scale;
    for (int k = 0; k < 2 + @shape; k++)
        z = helper(z) + SHIFTED(z0);
__bailout:
    bailedOut = (dot(z, z) > bailout * limit);
__functions:
__constant real limit = 4.;
#define SHIFTED(v) \
    (v + (complex)(limit, 0.))
complex helper(const complex v)
{
    real x = v.x;              // local to the function, not the loop's x
    return (complex)(x * x - v.y * v.y, 2. * x * v.y);
}
