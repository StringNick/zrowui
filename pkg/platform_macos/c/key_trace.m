// TEST ONLY (ZR_TEST_HOOKS), opt-in via ZROWUI_TEST_KEY_TRACE: bounded stderr trace of synthesized key routing. The line budget keeps
// a runaway scenario from flooding the GUI harness; lines are flushed so a trace survives the outer deadline's process-group kill.
// The key-routing ring (inspector) is opt-in through the inspector's key_trace op and records the same routing decisions as data.
#include "key_trace.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef ZR_TEST_HOOKS
#define ZW_KEY_TRACE_CAP 512u
static int enabled = -1;
static unsigned used;

int zw_key_trace_enabled(void) {
    if (enabled < 0) enabled = getenv("ZROWUI_TEST_KEY_TRACE") != NULL ? 1 : 0;
    return enabled && used < ZW_KEY_TRACE_CAP;
}

void zw_key_trace_line(const char *line) {
    if (!line || !zw_key_trace_enabled()) return;
    used++;
    fprintf(stderr, "KEYTRACE %u %s\n", used, line);
    if (used == ZW_KEY_TRACE_CAP) fprintf(stderr, "KEYTRACE %u TRUNCATED (cap %u)\n", used, ZW_KEY_TRACE_CAP);
    fflush(stderr);
}

static zw_key_rec ring[ZW_KR_CAP];
static int ring_on;
static uint64_t ring_total; // events recorded since the last enable

void zw_key_ring_set(int on) {
    memset(ring, 0, sizeof ring);
    ring_total = 0;
    ring_on = on != 0;
}

int zw_key_ring_enabled(void) {
    return ring_on;
}

void zw_key_ring_record(uint8_t event, uint8_t outcome, uint8_t handler, uint8_t flags, uint16_t key_code, uint32_t modifiers, const char *chars, uint64_t window) {
    if (!ring_on) return;
    zw_key_rec *r = &ring[ring_total % ZW_KR_CAP];
    r->seq = ring_total + 1;
    r->modifiers = modifiers;
    r->key_code = key_code;
    r->event = event;
    r->outcome = outcome;
    r->handler = handler;
    r->flags = flags;
    size_t n = chars ? strlen(chars) : 0;
    if (n > sizeof r->chars) {
        n = sizeof r->chars;
        // Cut on a character boundary: never keep a lead byte without its continuation bytes.
        while (n > 0 && ((unsigned char)chars[n] & 0xc0) == 0x80) n--;
    }
    memcpy(r->chars, chars ? chars : "", n);
    r->chars_len = (uint8_t)n;
    r->window = window;
    ring_total++;
}

uint32_t zw_key_ring_read(zw_key_rec *out, uint32_t cap, uint64_t *recorded) {
    if (recorded) *recorded = ring_total;
    uint64_t kept = ring_total < ZW_KR_CAP ? ring_total : ZW_KR_CAP;
    if (kept > cap) kept = cap;
    // The newest `kept` events, oldest first: event k (0-based) lives at ring[k % ZW_KR_CAP].
    for (uint64_t i = 0; out && i < kept; i++) out[i] = ring[(ring_total - kept + i) % ZW_KR_CAP];
    return (uint32_t)kept;
}
#else
int zw_key_trace_enabled(void) { return 0; }
void zw_key_trace_line(const char *line) { (void)line; }
void zw_key_ring_set(int on) { (void)on; }
int zw_key_ring_enabled(void) { return 0; }
void zw_key_ring_record(uint8_t event, uint8_t outcome, uint8_t handler, uint8_t flags, uint16_t key_code, uint32_t modifiers, const char *chars, uint64_t window) {
    (void)event; (void)outcome; (void)handler; (void)flags; (void)key_code; (void)modifiers; (void)chars; (void)window;
}
uint32_t zw_key_ring_read(zw_key_rec *out, uint32_t cap, uint64_t *recorded) {
    (void)out; (void)cap;
    if (recorded) *recorded = 0;
    return 0;
}
#endif
