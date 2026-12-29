// For the tests: every name a body may use, each in a band of its own, so that a wrong input shows where it is read.
const float HALF = 0.5;
const mat2 QUARTER = mat2(0.0, 1.0, -1.0, 0.0);

// A keyword of Metal is a name like any other here.
float thread(float x) { return step(HALF, fract(x)); }

// A component of a vector by a number that is not known before the loop runs.
vec3 staircase(float x) {
    vec3 v = vec3(0.1);
    for (int i = 0; i < 3; i++) {
        if (x * 3.0 < float(i)) break;
        v[i] += 0.25 * float(i + 1);
    }
    return v;
}

vec4 effect(vec2 p) {
    vec2 uv = p / zr_size;
    vec4 w = zr_word(0);
    float band = uv.y * 5.0;
    if (band < 1.0) return vec4(zr_image0(vec2(uv.x, band)).rgb, 1.0);
    if (band < 2.0) return vec4(zr_image1(vec2(uv.x, band - 1.0)).rgb, 1.0);
    if (band < 3.0) return vec4(mix(zr_backdrop(p).rgb, w.rgb, thread(uv.x)), 1.0);
    if (band < 4.0) return vec4(staircase(uv.x), 1.0);
    vec2 turned = QUARTER * vec2(1.0, 0.0);
    float around = atan(1.0, 1.0) / 0.7853981633974483;
    float rest = mod(5.5, 2.0) - 1.5 + mod(vec2(3.0), vec2(2.0)).x;
    float wave = 0.5 + 0.5 * sin(zr_time + uv.x * 6.2832);
    return vec4(wave, turned.y * around * HALF, rest * zr_word(1).w, 1.0);
}
