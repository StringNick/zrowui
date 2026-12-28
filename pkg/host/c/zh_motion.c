#ifndef __wasm__
#if defined(__APPLE__)
#include <TargetConditionals.h>
#endif
// As in zh_core.c: on iOS the builder compiles this file, with ZH_BUILDER.
#if !(defined(__APPLE__) && TARGET_OS_IPHONE) || defined(ZH_BUILDER)
// What a phone says of how it is held, made the same for both systems: `MotionReading` in sensors.blood has the signs and units that come out.
#include "zh.h"

#include <math.h>
#include <stdio.h>

static const float G = 9.80665f, DEGREES = 57.29577951308232f;

static uint64_t g_period_ns, g_due_ns;

uint32_t zh_motion_begin(uint32_t hz) {
    hz = hz < 1u ? 1u : hz > 100u ? 100u : hz;
    g_period_ns = 1000000000ull / hz;
    g_due_ns = 0;
    return hz;
}

// The time of the next one goes on by whole periods, up to two behind, so that readings that come a little early cost one of them and not every second.
static int due(uint64_t at_ns) {
    if (at_ns < g_due_ns) return 0;
    g_due_ns = (at_ns - g_due_ns < 2 * g_period_ns ? g_due_ns : at_ns) + g_period_ns;
    return 1;
}

typedef struct { float x, y, z; } axes;

// From the axes of the device to those of the screen, which stands `turn` quarters clockwise on it.
static axes on_screen(const float *v, float by, uint32_t turn) {
    float x = v[0] * by, y = v[1] * by, z = v[2] * by;
    switch (turn & 3u) {
        case 1: return (axes){ -y, x, z };
        case 2: return (axes){ -x, -y, z };
        case 3: return (axes){ y, -x, z };
        default: return (axes){ x, y, z };
    }
}

// How far the right side of the screen is turned around the line upwards, against the clock, from the first axis of the world that `q` (x, y, z, w) goes to.
static float around(const float *q, uint32_t turn) {
    static const float to_right[4][2] = { { 1, 0 }, { 0, -1 }, { -1, 0 }, { 0, 1 } };
    const float *r = to_right[turn & 3u];
    float x = q[0], y = q[1], z = q[2], w = q[3];
    float a = r[0] * (1 - 2 * (y * y + z * z)) + r[1] * 2 * (x * y - z * w);
    float b = r[0] * 2 * (x * y + z * w) + r[1] * (1 - 2 * (x * x + z * z));
    return atan2f(b, a);
}

void zh_motion_read(uint32_t system, uint32_t turn, uint64_t at_ns, const float *v, size_t n) {
    if (n < 13u || !due(at_ns)) return;
    for (size_t i = 0; i < n; i++) if (!isfinite(v[i])) return;
    int apple = system == ZH_MOTION_APPLE;
    // At rest Apple reads where down is, Android the push of the table against it. Without gravity, too, Apple has the push of the hand the other way round.
    axes g = on_screen(v, apple ? 1 : -1 / G, turn), p = on_screen(v + 3, apple ? -1 : 1 / G, turn), s = on_screen(v + 6, 1, turn);
    char north[24] = "null";
    if (n >= 17u) {
        // The world of Android has east first, that of Apple north, and the top of the screen is a quarter further than its right side.
        float h = fmodf(720 - around(v + 13, turn) * DEGREES - (apple ? 90 : 0), 360);
        snprintf(north, sizeof north, "%.2f", h < 359.995f ? h : 0);
    }
    char json[640];
    int len = snprintf(json, sizeof json,
        "{\"Motion\":{\"now\":{\"pitch\":%.5f,\"roll\":%.5f,\"yaw\":%.5f,\"gravity\":{\"x\":%.5f,\"y\":%.5f,\"z\":%.5f},\"push\":{\"x\":%.5f,\"y\":%.5f,\"z\":%.5f},"
        "\"spin\":{\"x\":%.5f,\"y\":%.5f,\"z\":%.5f},\"heading\":%s,\"at_ms\":%llu}}}",
        atan2f(-g.y, -g.z), atan2f(g.x, hypotf(g.y, g.z)), around(v + 9, turn), g.x, g.y, g.z, p.x, p.y, p.z, s.x, s.y, s.z, north, (unsigned long long)(at_ns / 1000000u));
    if (len > 0 && (size_t)len < sizeof json) zh_push_newest(ZH_NEWEST_MOTION, json, (size_t)len);
}

#endif
#endif
