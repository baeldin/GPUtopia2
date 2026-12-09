__parameters:
float parameter colorDensity = 1.f;
__init:
//=====| coloring init
        real d = 1e10;
        complex z_old = (complex)(0., 0.);
        complex dz = (complex)(0., 0.);
__loop:
//=========| coloring loop
			dz = z - z_old;
			d = atan2(dz.x, dz.y);
			if (iter >= flameWarmup)
			{
				int2 xy = revert_complex_coordinates_fast(z, complex_subplane.xy, rot_conj, inv_cz_scale, half_img_m1);
				if (xy.x < image_size.x && xy.x >= 0 && xy.y < image_size.y && xy.y >= 0)
				{
					int pixelIndex = (image_size.y - 1 - xy.y) * image_size.x + xy.x;
					color4 col = getColor(gradient, @colorDensity * d, nColors);
					setColor(colorsRGBA, col, pixelIndex);
				}
			}
			z_old = z;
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
