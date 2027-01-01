// The JSON between an app and a host written in C alone: a `HostAsk` (pkg/host/system.blood) and its `Text` / `Files` / `Missing` answers.
#ifndef ZROWUI_HOST_JSON_H
#define ZROWUI_HOST_JSON_H

#include <stdbool.h>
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

static inline void json_skip_ws(const char **at, const char *end) {
    const char *s = *at;
    while (s < end && (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')) s++;
    *at = s;
}

// The string that starts after the quote at `*at`; `*at` is after its end then. NULL when it does not end.
static inline char *json_string(const char **at, const char *end, size_t *len) {
    const char *s = *at;
    const char *scan = s;
    while (scan < end && *scan != '"') {
        if (*scan == '\\') {
            if (++scan >= end) return NULL;
        }
        scan++;
    }
    if (scan >= end) return NULL;
    char *out = (char *)malloc((size_t)(scan - s) + 1u), *o = out;
    if (!out) return NULL;
    while (s < scan) {
        if (*s != '\\') { *o++ = *s++; continue; }
        if (++s >= scan) { free(out); return NULL; }
        char c = *s++;
        if (c != 'u') { *o++ = c == 'n' ? '\n' : c == 't' ? '\t' : c == 'r' ? '\r' : c == 'b' ? '\b' : c == 'f' ? '\f' : c; continue; }
        if (scan - s < 4) { free(out); return NULL; }
        uint32_t v = json_hex4(s);
        s += 4;
        if (v >= 0xD800u && v < 0xDC00u && scan - s >= 6 && s[0] == '\\' && s[1] == 'u') { v = 0x10000u + ((v - 0xD800u) << 10) + ((json_hex4(s + 2) - 0xDC00u) & 0x3FFu); s += 6; }
        if (v < 0x80u) *o++ = (char)v;
        else if (v < 0x800u) { *o++ = (char)(0xC0u | v >> 6); *o++ = (char)(0x80u | (v & 63u)); }
        else if (v < 0x10000u) { *o++ = (char)(0xE0u | v >> 12); *o++ = (char)(0x80u | (v >> 6 & 63u)); *o++ = (char)(0x80u | (v & 63u)); }
        else { *o++ = (char)(0xF0u | v >> 18); *o++ = (char)(0x80u | (v >> 12 & 63u)); *o++ = (char)(0x80u | (v >> 6 & 63u)); *o++ = (char)(0x80u | (v & 63u)); }
    }
    *o = 0;
    *at = scan + 1;
    *len = (size_t)(o - out);
    return out;
}

static inline void json_skip_value(const char **at, const char *end) {
    json_skip_ws(at, end);
    const char *s = *at;
    if (s >= end) return;
    if (*s == '"') {
        s++;
        size_t n = 0;
        char *tmp = json_string(&s, end, &n);
        free(tmp);
        *at = s;
        return;
    }
    if (*s == '[' || *s == '{') {
        int depth = 0;
        bool in_str = false;
        while (s < end) {
            char c = *s++;
            if (in_str) {
                if (c == '\\' && s < end) s++;
                else if (c == '"') in_str = false;
            } else if (c == '"') in_str = true;
            else if (c == '[' || c == '{') depth++;
            else if (c == ']' || c == '}') { if (--depth <= 0) break; }
        }
        *at = s;
        return;
    }
    while (s < end && *s != ',' && *s != '}' && *s != ']' && *s != ' ' && *s != '\t' && *s != '\n' && *s != '\r') s++;
    *at = s;
}

typedef struct host_ask {
    char *op;
    char *text; size_t text_len;
    char *start; size_t start_len;
    char *name; size_t name_len;
    char *path; size_t path_len;
    char *prompt; size_t prompt_len;
    char *message; size_t message_len;
    uint64_t window_id;
    bool many, can_create;
    char **types;
    size_t types_count;
    size_t types_cap;
} host_ask;

static inline void host_ask_free(host_ask *a) {
    free(a->op);
    free(a->text);
    free(a->start);
    free(a->name);
    free(a->path);
    free(a->prompt);
    free(a->message);
    for (size_t i = 0; i < a->types_count; i++) free(a->types[i]);
    free(a->types);
    *a = (host_ask){ 0 };
}

// Reads "Paste", {"Copy":{"text":"..."}}, {"PickFolder":{"start":"...","can_create":true,...}}, {"PickFile":{"types":[...],"many":true,...}},
// {"SaveFile":{"name":"...","start":"...","types":[...]}}, {"RevealFile":{"path":"..."}}. `op` is NULL on malformed JSON.
static inline host_ask host_ask_read(const char *json, size_t len) {
    host_ask a = { 0 };
    const char *at = json, *end = json + len;
    size_t n = 0;
    json_skip_ws(&at, end);
    if (at >= end) return a;
    if (*at == '"') {
        at++;
        a.op = json_string(&at, end, &n);
        return a;
    }
    if (*at != '{') return a;
    at++;
    json_skip_ws(&at, end);
    if (at >= end || *at != '"') return a;
    at++;
    a.op = json_string(&at, end, &n);
    if (!a.op) return a;
    json_skip_ws(&at, end);
    if (at >= end || *at != ':') return a;
    at++;
    json_skip_ws(&at, end);
    if (at >= end || *at != '{') return a;
    at++;
    while (at < end) {
        json_skip_ws(&at, end);
        if (at >= end || *at == '}') break;
        if (*at == ',') { at++; continue; }
        if (*at != '"') break;
        at++;
        size_t klen = 0;
        char *key = json_string(&at, end, &klen);
        if (!key) break;
        json_skip_ws(&at, end);
        if (at >= end || *at != ':') { free(key); break; }
        at++;
        json_skip_ws(&at, end);
        if (at < end && *at == '"') {
            at++;
            size_t vlen = 0;
            char *val = json_string(&at, end, &vlen);
            if (val) {
                if (!strcmp(key, "text") || !strcmp(key, "url")) { free(a.text); a.text = val; a.text_len = vlen; }
                else if (!strcmp(key, "start")) { free(a.start); a.start = val; a.start_len = vlen; }
                else if (!strcmp(key, "name")) { free(a.name); a.name = val; a.name_len = vlen; }
                else if (!strcmp(key, "path")) { free(a.path); a.path = val; a.path_len = vlen; }
                else if (!strcmp(key, "prompt")) { free(a.prompt); a.prompt = val; a.prompt_len = vlen; }
                else if (!strcmp(key, "message")) { free(a.message); a.message = val; a.message_len = vlen; }
                else free(val);
            }
        } else if (at < end && (*at == 't' || *at == 'f')) {
            bool b = *at == 't';
            json_skip_value(&at, end);
            if (!strcmp(key, "many")) a.many = b;
            else if (!strcmp(key, "can_create")) a.can_create = b;
        } else if (at < end && *at >= '0' && *at <= '9') {
            const char *digits = at;
            json_skip_value(&at, end);
            if (!strcmp(key, "window_id")) {
                uint64_t u = 0;
                bool ok = digits < at;
                for (const char *p = digits; ok && p < at; p++) {
                    if (*p < '0' || *p > '9') { ok = false; break; }
                    uint64_t d = (uint64_t)(*p - '0');
                    if (u > (UINT64_MAX - d) / 10u) ok = false;
                    else u = u * 10u + d;
                }
                if (ok) a.window_id = u;
            }
        } else if (at < end && *at == '[' && !strcmp(key, "types")) {
            at++;
            while (at < end) {
                json_skip_ws(&at, end);
                if (at >= end || *at == ']') { if (at < end) at++; break; }
                if (*at == ',') { at++; continue; }
                if (*at == '"') {
                    at++;
                    size_t tlen = 0;
                    char *tv = json_string(&at, end, &tlen);
                    if (!tv) { free(key); host_ask_free(&a); return a; }
                    if (memchr(tv, '\0', tlen) != NULL) { free(tv); continue; }
                    if (a.types_count == a.types_cap) {
                        size_t next = a.types_cap ? a.types_cap * 2u : 8u;
                        char **grown = (next > a.types_cap && next <= SIZE_MAX / sizeof(char *))
                            ? (char **)realloc(a.types, next * sizeof(char *)) : NULL;
                        if (!grown) { free(tv); free(key); host_ask_free(&a); return a; }
                        a.types = grown;
                        a.types_cap = next;
                    }
                    a.types[a.types_count++] = tv;
                } else json_skip_value(&at, end);
            }
        } else {
            json_skip_value(&at, end);
        }
        free(key);
    }
    return a;
}

static inline char *json_escape_append(char *at, const char *text, size_t len) {
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)text[i];
        if (c == '"' || c == '\\') { *at++ = '\\'; *at++ = (char)c; }
        else if (c < 0x20u) { static const char hex[] = "0123456789abcdef"; memcpy(at, "\\u00", 4); at[4] = hex[c >> 4]; at[5] = hex[c & 15u]; at += 6; }
        else *at++ = (char)c;
    }
    return at;
}

// Answers a `Paste` with this text.
static inline void host_answer_text(uint64_t id, const char *text, size_t len) {
    static const char head[] = "{\"Text\":{\"text\":\"", tail[] = "\"}}";
    char *json = (char *)malloc(sizeof head + sizeof tail + len * 6u), *at = json;
    if (!json) { zh_push_answer(id, ZH_ANSWER_FAILED, NULL, 0); return; }
    memcpy(at, head, sizeof head - 1u);
    at = json_escape_append(at + sizeof head - 1u, text, len);
    memcpy(at, tail, sizeof tail - 1u);
    zh_push_answer(id, ZH_ANSWER_OK, json, (size_t)(at - json) + sizeof tail - 1u);
    free(json);
}

static inline void host_answer_missing(uint64_t id) {
    static const char msg[] = "\"Missing\"";
    zh_push_answer(id, ZH_ANSWER_OK, msg, sizeof msg - 1u);
}

static inline const char *host_path_base(const char *path) {
    const char *s1 = strrchr(path, '/'), *s2 = strrchr(path, '\\');
    const char *s = s1 && s2 ? (s1 > s2 ? s1 : s2) : (s1 ? s1 : s2);
    return s && s[1] ? s + 1 : path;
}

static inline void host_answer_files(uint64_t id, const char *const *paths, size_t count, bool is_dir) {
    if (!count) { zh_push_answer(id, ZH_ANSWER_CANCELLED, NULL, 0); return; }
    const char *mime = is_dir ? "inode/directory" : "application/octet-stream";
    size_t mime_len = strlen(mime);
    size_t cap = 64u;
    for (size_t i = 0; i < count; i++) {
        size_t plen = strlen(paths[i]);
        cap += plen * 12u + mime_len + 64u;
    }
    char *json = (char *)malloc(cap), *at = json;
    if (!json) { zh_push_answer(id, ZH_ANSWER_FAILED, NULL, 0); return; }
    static const char head[] = "{\"Files\":{\"files\":[";
    memcpy(at, head, sizeof head - 1u);
    at += sizeof head - 1u;
    for (size_t i = 0; i < count; i++) {
        if (i > 0) *at++ = ',';
        const char *p = paths[i];
        const char *base = host_path_base(p);
        static const char k1[] = "{\"path\":\"", k2[] = "\",\"name\":\"", k3[] = "\",\"mime\":\"", k4[] = "\"}";
        memcpy(at, k1, sizeof k1 - 1u); at = json_escape_append(at + sizeof k1 - 1u, p, strlen(p));
        memcpy(at, k2, sizeof k2 - 1u); at = json_escape_append(at + sizeof k2 - 1u, base, strlen(base));
        memcpy(at, k3, sizeof k3 - 1u); at = json_escape_append(at + sizeof k3 - 1u, mime, mime_len);
        memcpy(at, k4, sizeof k4 - 1u); at += sizeof k4 - 1u;
    }
    static const char tail[] = "]}}";
    memcpy(at, tail, sizeof tail - 1u);
    zh_push_answer(id, ZH_ANSWER_OK, json, (size_t)(at - json) + sizeof tail - 1u);
    free(json);
}

#endif
