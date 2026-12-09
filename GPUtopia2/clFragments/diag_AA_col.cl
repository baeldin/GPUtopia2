__parameters:
int parameter diag_sample_count = 55;
enum parameter pattern = 0 {Lattice, Tent, Disc, Gaussian};
float parameter dot_size = 0.04f;
float parameter gaussian_scale = 1.f;
__init:

//=====| coloring init 
const int gaussIdx = floor(z.x + 10000) * 10000 + floor(z.y);
const float dot_dist = 0.25 * @dot_size * @dot_size;
__loop:
//=========| coloring loop
			// empty for smooth mandelbrot
__final:
//=====| coloring final
// 		// this part has to set colorsR/G/B/A[i], 
float4 dotColor = (float4)(1.f, 1.f, 1.f, 1.f);
for (int sample = 0; sample <= @diag_sample_count; sample++)
{
	real2 sample_position = 0.;
	if (@pattern == 0)
		sample_position = R2_offset(1, sample) - 0.5f;
	else if (@pattern == 1)
		sample_position = tent(R2_offset(1, sample));
	else if (@pattern == 2)
		sample_position = disc(R2_offset(1, sample));
	else if (@pattern == 3)
		sample_position = @gaussian_scale * gaussian_tent(R2_offset(1, sample));
	if (dot(z - sample_position, z - sample_position) < dot_dist)
	{
		dotColor = (float4)(150.f / 255.f, 0.f, 0.f, 1.f);
	}
}
outColor += toColor4(dotColor);
__functions:
// void