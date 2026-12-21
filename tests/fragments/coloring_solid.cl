__parameters:
real parameter threshold = 1.0;
__init:
    bool masked = false;
__loop:
    if (dot(z, z) < @threshold)
        masked = true;
__final:
    if (masked)
        outColor += solidColor;
    else
        outColor += getColor(gradient, (float)iter / (float)maxIterations, nColors);
