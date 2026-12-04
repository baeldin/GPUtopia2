__parameters:
enum parameter mode = 0 {Mandelbrot, Julia};
int parameter iterations = 1;
complex parameter power = (2., 0.);
complex parameter seed = (0., 0.);
__mapping:
    complex c = (@mode == 0) ? z : @seed;
    if (@mode == 0)
        z = z + @seed;
    for (int i = 0; i < @iterations; i++)
    {
        z = cpow(z, @power) + c;
    }
