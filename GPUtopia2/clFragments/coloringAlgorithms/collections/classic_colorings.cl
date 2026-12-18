// Multi-coloring test collection for GPUtopia2 Browser

"Smooth Iteration" {
__parameters:
real parameter colorDensity = 2.0;
real parameter power = 2.0;
real parameter escapeRadius = 128.0;
__init:
    real il = (real)1. / log(@power);
    real lp = log((real)0.5 * log(@escapeRadius));
__loop:
    // computed at __final:
__final:
    real c = (real)iter + il * lp - il * log((real)0.5 * log(max(dot(z, z), (real)1.0001)));
    outColor += getColor(gradient, @colorDensity * (real)0.01 * c, nColors);
}

"Exponential Smoothing" {
__parameters:
real parameter colorDensity = 1.5;
__init:
    real sumDiv = (real)0.;
    real sumConv = (real)0.;
    complex zOld = z;
__loop:
    sumConv += exp(-(real)1. / max(length(z - zOld), (real)1e-6));
    sumDiv += exp(-length(z));
    zOld = z;
__final:
    real idx = bailedOut ? sumDiv : sumConv;
    outColor += getColor(gradient, @colorDensity * (real)0.02 * idx, nColors);
}

"Orbit Trap Circle" {
__parameters:
real parameter colorDensity = 1.0;
real parameter radius = 1.0;
complex parameter center = (0., 0.);
__init:
    real minDist = (real)1e6;
__loop:
    real d = fabs(length(z - @center) - @radius);
    if (d < minDist) { minDist = d; }
__final:
    outColor += getColor(gradient, @colorDensity * minDist, nColors);
}

"Orbit Trap Cross" {
__parameters:
real parameter colorDensity = 1.5;
complex parameter center = (0., 0.);
__init:
    real minDist = (real)1e6;
__loop:
    complex p = z - @center;
    real d = min(fabs(p.x), fabs(p.y));
    if (d < minDist) { minDist = d; }
__final:
    outColor += getColor(gradient, @colorDensity * minDist, nColors);
}

"Gaussian Integer" {
__parameters:
real parameter colorDensity = 1.0;
__init:
    real minDist = (real)1e6;
__loop:
    complex g = round(z);
    real d = length(z - g);
    if (d < minDist) { minDist = d; }
__final:
    outColor += getColor(gradient, @colorDensity * minDist * (real)1.4, nColors);
}

"Stripe Average" {
__parameters:
real parameter colorDensity = 1.0;
real parameter stripeDensity = 3.0;
__init:
    real acc = (real)0.;
    real lastStripe = (real)0.;
__loop:
    lastStripe = (real)0.5 * sin(@stripeDensity * atan2(z.y, z.x)) + (real)0.5;
    acc += lastStripe;
__final:
    real avg = (iter > 0) ? (acc / (real)iter) : (real)0.;
    outColor += getColor(gradient, @colorDensity * avg, nColors);
}
