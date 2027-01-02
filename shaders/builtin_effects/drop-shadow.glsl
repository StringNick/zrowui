// The built-in drop shadow of `filter` (CE8b; CSS drop-shadow): the node's content, under which its own alpha blurred at the descriptor's sigma
// (`createEffect`'s `blur`, the style's `standardDeviation`) is drawn offset and tinted with the colour. The block is two vec4: `offset` (xy, points,
// x right, y down) and `color` (straight RGBA, 0..1). The descriptor's reach covers the offset and three sigma (the style does that sum).
#pragma zrowui input content
#pragma zrowui input contentBlur

layout(std140, set = 0, binding = 1) uniform DropShadow {
    vec4 offset;  // xy: the shadow's offset in points; zw unused
    vec4 color;   // straight (not premultiplied) RGBA
};

vec4 effect(vec2 p) {
    vec4 c = zr_content_at(p);                    // premultiplied
    vec4 s = zr_content_blur_at(p - offset.xy);   // the content's alpha, blurred and offset
    vec4 shadow = vec4(color.rgb * color.a, color.a) * s.a;  // premultiplied colour with the blurred alpha
    return c + shadow * (1.0 - c.a);              // the content over its shadow
}
