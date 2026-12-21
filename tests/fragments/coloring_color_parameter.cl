__parameters:
color parameter tint = (0.86, 0.92, 0.73, 1.0);
color parameter accent = (0.25, 0.5, 0.75);
__init:
__loop:
__final:
    const float4 c = mix(@tint, @accent, 0.5f);
    outColor += toColor4(sRGBtoPremulLinear(c));
