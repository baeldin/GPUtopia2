__parameters:
__init:
//=====| coloring init 
	    real sum = 0.f;
__loop:
//=========| coloring loop
            sum += exp(-abs(z));
__final:
//=====| coloring final
// 		// this part has to set colors[i], the components have
// 		// to be in [0., 1.]
//
		outColor += getColor(gradient, sum, nColors);
__functions:
// void