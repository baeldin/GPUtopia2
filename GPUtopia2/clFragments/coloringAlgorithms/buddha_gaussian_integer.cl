__parameters:
float parameter colorDensity = 1.f;
__init:
//=====| coloring init
        real min_distance = 1e20;
        real d = 1e10;
__loop:
//=========| coloring loop
			d = length(z - round(z));
			if (d < min_distance)
			{
				min_distance = d;
			}
			if (iter >= flameWarmup)
			{
				int2 xy = revert_complex_coordinates_fast(z, complex_subplane.xy, rot_conj, inv_cz_scale, half_img_m1);
				if (xy.x < image_size.x && xy.x >= 0 && xy.y < image_size.y && xy.y >= 0)
				{
					int pixelIndex = (image_size.y - 1 - xy.y) * image_size.x + xy.x;
					int4 col = getColor(gradient, @colorDensity * min_distance, nColors);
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
