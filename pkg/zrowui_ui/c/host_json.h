// The JSON between an app and a host that is written in C alone: a `HostAsk` (pkg/host/system.blood) with at most one text, and the answer `Text`.
#ifndef ZROWUI_HOST_JSON_H
#define ZROWUI_HOST_JSON_H

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "zh.h"

static inline uint32_t json_hex4(const char *s) {
    uint32_t v = 0;
    for (int i = 0; i < 4; i++) {
        char c = s[i];
        v = v << 4 | (uint32_t)(c >= 'a' ? c - 'a' + 10 : c >= 'A' ? c - 'A' + 10 : c - '0');
    }
    return v & 0xFFFFu;
}

// The string that starts after the quote at `*at`; `*at` is after its end then. NULL when it does not end.
static inline char *json_string(const char **at, const char *end, size_t *len) {
    const char *s = *at;
    char *out = malloc((size_t)(end - s) + 1u), *o = out;
    if (!out) return NULL;
    while (s < end && *s != '"') {
        if (*s != '\\') { *o++ = *s++; continue; }
        if (++s >= end) break;
        char c = *s++;
        if (c != 'u') { *o++ = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c; continue; }
        if (end - s < 4) break;
        uint32_t v = json_hex4(s);
        s += 4;
        if (v >= 0xD800u && v < 0xDC00u && end - s >= 6 && s[0] == '\\' && s[1] == 'u') { v = 0x10000u + ((v - 0xD800u) << 10) + ((json_hex4(s + 2) - 0xDC00u) & 0x3FFu); s += 6; }
        if (v < 0x80u) *o++ = (char)v;
        else if (v < 0x800u) { *o++ = (char)(0xC0u | v >> 6); *o++ = (char)(0x80u | (v & 63u)); }
        else if (v < 0x10000u) { *o++ = (char)(0xE0u | v >> 12); *o++ = (char)(0x80u | (v >> 6 & 63u)); *o++ = (char)(0x80u | (v & 63u)); }
        else { *o++ = (char)(0xF0u | v >> 18); *o++ = (char)(0x80u | (v >> 12 & 63u)); *o++ = (char)(0x80u | (v >> 6 & 63u)); *o++ = (char)(0x80u | (v & 63u)); }
    }
    if (s >= end) { free(out); return NULL; }
    *o = 0;
    *at = s + 1;
    *len = (size_t)(o - out);
    return out;
}

typedef struct host_ask { char *op, *text; size_t text_len; } host_ask;

// "Paste", or {"Copy":{"text":"..."}} with one field. `op` is NULL when it is neither.
static inline host_ask host_ask_read(const char *json, size_t len) {
    host_ask a = { 0 };
    const char *at = json, *end = json + len;
    size_t n = 0;
    while (at < end && *at != '"') at++;
    if (at++ >= end) return a;
    a.op = json_string(&at, end, &n);
    while (a.op && at < end && *at != '"') at++;
    if (!a.op || at >= end) return a;
    at++;
    char *key = json_string(&at, end, &n);
    while (key && at < end && *at != '"') at++;
    if (key && at++ < end) a.text = json_string(&at, end, &a.text_len);
    free(key);
    return a;
}

static inline void host_ask_free(host_ask *a) { free(a->op); free(a->text); *a = (host_ask){ 0 }; }

// Answers a `Paste` with this text.
static inline void host_answer_text(uint64_t id, const char *text, size_t len) {
    static const char head[] = "{\"Text\":{\"text\":\"", tail[] = "\"}}";
    char *json = malloc(sizeof head + sizeof tail + len * 6u), *at = json;
    if (!json) { zh_push_answer(id, ZH_ANSWER_FAILED, NULL, 0); return; }
    memcpy(at, head, sizeof head - 1u);
    at += sizeof head - 1u;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c == '"' || c == '\\') { *at++ = '\\'; *at++ = (char)c; }
        else if (c < 0x20u) { static const char hex[] = "0123456789abcdef"; memcpy(at, "\\u00", 4); at[4] = hex[c >> 4]; at[5] = hex[c & 15u]; at += 6; }
        else *at++ = (char)c;
    }
    memcpy(at, tail, sizeof tail - 1u);
    zh_push_answer(id, ZH_ANSWER_OK, json, (size_t)(at - json) + sizeof tail - 1u);
    free(json);
}

#endif
