__parameters:
real parameter radius = 1.0;
__mapping:
    if (dot(z, z) > @radius * @radius)
        solid = true;
    else
        z = cmul(z, z);
