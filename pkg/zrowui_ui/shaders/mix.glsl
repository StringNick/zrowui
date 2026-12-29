// For the tests: two pictures, mixed by the first word.
vec4 effect(vec2 p) { return mix(zr_image0(p / zr_size), zr_image1(p / zr_size), zr_word(0).x); }
