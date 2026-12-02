__parameters:
float parameter colorDensity = 1.f;
__init:
//=====| coloring init 
	    real sum = 0.f;
	    complex z_old = z;
__loop:
//=========| coloring loop
            sum += exp(-1.f / abs(z - z_old));
            z_old = z;
__final:
//=====| coloring final
// 		// this part has to set colors[i], the components have
// 		// to be in [0., 1.]
//
		outColor += getColor(gradient, @colorDensity * 0.01f * sum, nColors);
__functions:
// void