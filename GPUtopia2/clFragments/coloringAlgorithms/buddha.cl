__parameters:
float parameter colorDensity = 1.f;
__init:
//=====| coloring init
__loop:
//=========| coloring loop
			if (iter >= flameWarmup)
			{
				const float2 pf = revert_complex_coordinates_f(z, complex_subplane.xy, rot_conj, inv_cz_scale, half_img_m1);
				if (pf.x >= 0.f && pf.x < (float)image_size.x && pf.y >= 0.f && pf.y < (float)image_size.y)
				{
					const int2 xy = (int2)((int)pf.x, (int)pf.y);
					int pixelIndex = (image_size.y - 1 - xy.y) * image_size.x + xy.x;
					color4 col = getColor(gradient, (float)@colorDensity * (float)iter * inv_max_iter, nColors);
					setColor(colorsRGBA, col, pixelIndex);
				}
			}
__final:
//=====| coloring final
// 		// this part has to set colors[i], the components have
// 		// to be in [0., 1.)
//
		// float c = 0.01f * ((float)iter + il * lp - il * log(0.5f * log(dot(z, z))));

		// c = sqrt(c);
		// colors[i].xyzw += getColor(gradient, @colorDensity * c, nColors);
__functions:
// empty
