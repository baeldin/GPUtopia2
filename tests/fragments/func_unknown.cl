__parameters:
func parameter fn1 = not_a_function;
__init:
    complex z = z0;
__loop:
    z = @fn1(z) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
