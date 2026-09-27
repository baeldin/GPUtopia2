__parameters:
real parameter density = 0.01;
__init:
real sum = 0.;
__loop:
sum += abs(z);
__bailout:
outColor += getColor(gradient, @density * sum, nColors);
