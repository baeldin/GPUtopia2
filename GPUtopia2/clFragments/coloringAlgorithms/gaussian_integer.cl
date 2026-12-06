__parameters:
float parameter colorDensity = 1.f;
__init:
//=====| coloring init
        real min_distance = 1e20;
__loop:
//=========| coloring loop
			// empty for smooth mandelbrot
			complex dz = z - rint(z);
			real d2 = dot(dz, dz);
			min_distance = fmin(min_distance, d2);
			
__final:
//=====| coloring final
// 		// this part has to set colors[i], the components have
// 		// to be in [0., 1.)
//
		// float c = 0.01f * ((float)iter + il * lp - il * log(0.5f * log(dot(z, z))));

		// c = sqrt(c);
		outColor += getColor(gradient, @colorDensity * (float)sqrt(min_distance), nColors);
__functions:
// empty
