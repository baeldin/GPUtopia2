__parameters:
float parameter colorDensity = 1.f;
float parameter power = 2.f;
float parameter bailout = 128.f;
__init:
//=====| coloring init
		real il = (real)1. / log(@power);  // Inverse log(power).
		real lp = log((real)0.5 * log((real)@bailout)); // log(log escape radius).
__loop:
//=========| coloring loop
			// empty for smooth mandelbrot
__final:
//=====| coloring final
		real c = (real)iter + il * lp - il * log((real)0.5 * log(dot(z, z)));
		outColor += getColor(gradient, @colorDensity * 0.01f * c, nColors);
__functions:
//void