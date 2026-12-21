# CL fragments

A kernel is assembled from three core fragments — a **fractal formula** (in
`fractalFormulas/`), an **inside coloring** and an **outside coloring** (both
from `coloringAlgorithms/`; the same file can be used for either) — plus zero
or more **mappings** (in `mappings/`), applied in sequence before the formula
runs. They are pasted into `full_template.cl`, which runs the iteration loop for
every sample of every pixel. `dump/` folders hold old experiments that are not
maintained.

A fragment is OpenCL C, split into sections by marker lines.

```c
__parameters:
complex parameter exponent = (2., 0.);
enum parameter variant = 0 {Square, Cube, Power};
__init:
    complex z = z0;
__loop:
    if (@variant == 0)
        z = cmul(z, z) + z0;
    else if (@variant == 1)
        z = cmul(cmul(z, z), z) + z0;
    else
        z = cpow(z, @exponent) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
__functions:
// helper functions and constants, if the fragment needs any
```

## Sections

Each marker (`__parameters:`, `__init:`, …) stands on a line of its own; it
may be indented. The sections come in this order:

| Section | Formula | Coloring | Mapping | Runs |
|---|---|---|---|---|
| `__parameters:` | required | required | required | – (declares the values shown in the UI) |
| `__mapping:` | – | – | required | once per sample, transforming `z` before the fractal formula sees `z0` |
| `__init:` | required | required | – | once per sample, before the loop |
| `__loop:` | required | required | – | every iteration |
| `__bailout:` | required | – | – | every iteration, after the loop code |
| `__final:` | – | required | – | once after the loop: inside coloring if the orbit never bailed out, outside coloring if it did |
| `__functions:` | optional | optional | optional | – (helper functions and constants) |
| `__switch:` | optional | – | – | – (defines Switch Mode target formula and parameter mappings) |

## Parameters

One parameter per line, ending with `;`:

```c
<type> parameter <name> = <default>;
```

| Type | Default | Shown as |
|---|---|---|
| `int` | an integer: `100` | drag field |
| `bool` | `true`, `false`, `1` or `0` | check box |
| `real` (`float` and `double` mean the same) | a number: `0.5`, `.1f`, `2.` | number field |
| `complex` | `(re, im)`: `(2., 0.)` | two number fields |
| `color` | `(r, g, b)` (alpha defaults to `1.0`) or `(r, g, b, a)` in `[0, 1]`: `(0.86, 0.92, 0.73, 1.0)` | RGBA color picker |
| `enum` | the index of the default label, then the labels in braces: `0 {Square, Cube, Power}` (a 2-label `{False, True}` enum also renders as a check box) | drop-down |
| `func` | a built-in function name (optional trailing `()`): `sqr`, `sin`, `ident` | drop-down of 29 functions |

The built-in functions available for `func` parameters are:
`sin`, `sinh`, `asin`, `asinh`, `cos`, `cosh`, `acos`, `acosh`, `tan`, `tanh`,
`atan`, `atanh`, `cotan`, `cotanh`, `sqr`, `sqrt`, `log`, `exp`, `abs`
(modulus `(|z|, 0)` for complex, `fabs(x)` for real), `cabs` (component-wise
`(|x|, |y|)` for complex, `fabs(x)` for real), `conj`, `flip`, `ident`, `zero`,
`recip`, `ceil`, `floor`, `trunc`, `round`.

Each `func` parameter is overloaded for both `complex` (`complex -> complex`)
and `real` (`real -> real`) arguments, is specialized at compile time, and may
be called as `@fn1(z)` in any section including `__functions:`.

Blank lines and `//` comments are allowed between parameters. Parameter names
must be unique within a fragment.

In the code, a parameter is always written with `@` in front: `@exponent`.
A name without `@` is an ordinary variable, never a parameter. `real`
parameters and `complex` values follow the precision setting, so use `real`,
`real2` and `complex` rather than `float` in code that handles them. `color`
parameters are always passed as straight sRGB `float4` values in `[0, 1]`
(in both single and double precision); convert to premultiplied linear `color4`
with `toColor4(sRGBtoPremulLinear(@tint))` when adding directly to `outColor`.

## Variables

Declare local variables one per line, at the start of the line:

```c
real sum = 0.;
const complex c = (complex)(0.5, 0.);
```

These names are renamed with a prefix per fragment (`fVar_sum`, `ciVar_sum`,
`coVar_sum`, `m0Var_sum`, `m1Var_sum`, …) so that the formula, colorings and
chained mappings cannot clash. Variables declared elsewhere, such as a
`for (int i = 0; …)` loop counter, are not renamed; keep them local to their
block.

A few names belong to the template and are never renamed:

- `z` – the orbit value (in formulas and colorings) or the sample coordinate
  being transformed (in mappings). The formula declares it in `__init:`
  (`complex z = z0;`), the colorings read it; in `__mapping:` it starts as the
  pixel's complex coordinate and its value at the end becomes `z0`.
- `solid` – in `__mapping:`, a `bool` initialized to `false` for each mapping.
  Setting `solid = true;` stops subsequent mappings and skips the formula loop
  for that sample (painting the mapping's Solid Color in escape-time mode, or
  discarding the sample in flame mode).
- `solidColor` – in colorings (`__init:`, `__loop:`, `__final:`), a `color4`
  macro holding the inside or outside coloring's Solid Color (matching
  `outColor` and `getColor`). Use `outColor += solidColor;` to conditionally
  mask a sample with the solid color.
- `bailedOut` – the formula's `__bailout:` section has to set it.
- `outColor` – see below.

## Available in every section

From the template: `z0` (the sample's position in the complex plane), `iter`,
`maxIterations`, `bailout`, `calcPurpose` (`0` = normal render, `1` = thumbnail
or browser preview, `2` = interactive preview), `gradient` and `nColors` (for `getColor`),
`pixelIdx`, `image_size`, `complex_subplane`, `rot`, `flameWarmup`,
`colorsRGBA` (for `setColor`).

From the helper files pasted into every kernel (`complex.cl`, `colors.cl`,
`anti_aliasing.cl`): complex arithmetic such as `cmul`, `cdiv`, `cpow`,
`cexp`, `clog`, `csin`, `ccos`, `conj` and `abs` (the magnitude; `cabs` takes
the absolute value of each component and returns a complex); `getColor(gradient, index,
nColors)` to look up the gradient (automatically applying the inside or outside
coloring's transfer function — or its solid color when set to None — multiplying
by the inside or outside coloring's color density, and applying the layer's
gradient shift plus the inside or outside coloring's own gradient shift); `setColor(colorsRGBA, color, pixelIndex)`
to add a color to a pixel.

## Coloring output

A coloring's `__final:` section produces the color of one sample in one of two
ways:

- **Add to `outColor`**: `outColor += getColor(gradient, …, nColors);`. The
  template sums `outColor` over all samples of the pixel and writes it once.
- **Call `setColor` directly**, for colorings that draw elsewhere than the
  current pixel, such as flame colorings that splat every orbit point in
  `__loop:`.

## Functions

The optional `__functions:` section holds helper functions and constants at
the top level. Their names are renamed like variables (`fFunc_…` for
functions, `fVar_…` for constants) and can be used from all sections of the
same fragment. Preprocessor lines (`#define`, with `\` continuations) are
allowed.

## Multi-entry fragment files

A single `.cl` file may also hold multiple formulas, colorings, or mappings
using Ultra Fractal-style brace blocks (`EntryName { ... }` or
`"Entry Name" { ... }`):

```c
Mandelbrot {
__parameters:
complex parameter exponent = (2., 0.);
__init:
    complex z = z0;
__loop:
    z = cpow(z, @exponent) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
}

"Burning Ship" {
__parameters:
complex parameter exponent = (2., 0.);
__init:
    complex z = z0;
__loop:
    z = cpow(cabs(z), @exponent) + z0;
__bailout:
    bailedOut = (dot(z, z) > bailout);
}
```

Plain single-entry files (starting directly with `__parameters:`) remain
fully supported. Use the **Browser** window (`File -> Browse...` or the
`Browse...` button in the Formula, Outside, Inside, and Mapping panels) to
explore single- and multi-entry `.cl` files and `.clf` parameter collections
with live fractal previews.

## Switch Mode (`__switch:`)

A fractal formula may include an optional `__switch:` section so the user can
switch from it to a related formula (for example, Mandelbrot → Julia) via the
viewport's right-click context menu:

```c
__switch:
formula = "julia.cl";
exponent = @exponent;
seed = z;
```

- `formula = "<file>.cl";` (quotes optional for simple file names) names the
  target formula in `fractalFormulas/`.
- `<target_param> = @<current_param>;` copies a parameter from the current
  formula into the target formula. Types must match (`int`, `bool`, `real`,
  `complex`, `color`, `enum`, `func`); mismatches or missing parameters are reported
  when Switch Mode is activated.
- `<target_param> = z;` assigns the complex coordinate picked from the main
  view to a `complex` parameter of the target formula, opening an interactive
  Switch Preview while hovering over the main view. If no parameter uses `z`
  (as in Julia → Mandelbrot), switching opens the target fractal window
  immediately.
