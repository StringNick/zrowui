// The Android side of the host contract. The window, touches, keyboard and services are in Java (`../java`); this file hands them on. Java pushes from
// the UI thread, the app calls from its own, and what the app asks for runs on the UI thread by `Host.MAIN`.
#if defined(__ANDROID__)
#include "../../c/zh.h"

#include <android/hardware_buffer_jni.h>
#include <android/log.h>
#include <android/native_window_jni.h>
#include <jni.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

// The library of the app: its `main`, and what a thread that Blood did not start has to call around it.
extern int32_t zrowui_app_main(void);
extern int32_t zapp_thread_enter(void);
extern void zapp_thread_leave(void);

static JavaVM *g_vm;
static jclass g_host;
static jmethodID g_picture_done, g_secret, g_open, g_close, g_frames, g_editor, g_back, g_ground, g_ax, g_ask, g_info, g_ended, g_feel;
static ANativeWindow *g_window;

static JNIEnv *env_here_flag(int *out_attached) {
    if (out_attached) *out_attached = 0;
    if (!g_vm) return NULL;
    JNIEnv *e = NULL;
    if ((*g_vm)->GetEnv(g_vm, (void **)&e, JNI_VERSION_1_6) == JNI_EDETACHED) {
        if ((*g_vm)->AttachCurrentThread(g_vm, &e, NULL) != JNI_OK) return NULL;
        if (out_attached) *out_attached = 1;
    }
    return e;
}

static JNIEnv *env_here(void) {
    return env_here_flag(NULL);
}

static void detach_if_needed(int attached) {
    if (attached && g_vm) (*g_vm)->DetachCurrentThread(g_vm);
}

// A Java exception must not wait in this thread: the next call would end the process.
static void settle(JNIEnv *e) { if ((*e)->ExceptionCheck(e)) { (*e)->ExceptionDescribe(e); (*e)->ExceptionClear(e); } }

static jbyteArray bytes_of(JNIEnv *e, const void *p, size_t n) {
    jbyteArray a = (*e)->NewByteArray(e, (jsize)n);
    if (a && n) (*e)->SetByteArrayRegion(e, a, 0, (jsize)n, p);
    return a;
}

// ---- What Blood calls, on the thread of the app ----

static int32_t droid_open(uint32_t win, const char *title, uint32_t w, uint32_t h, uint32_t bg_rgb, uint32_t flags, void *gpu_device) {
    (void)win; (void)title; (void)w; (void)h; (void)flags; (void)gpu_device;
    JNIEnv *e = env_here();
    (*e)->CallStaticVoidMethod(e, g_host, g_open, (jint)bg_rgb);
    settle(e);
    return ZH_OK;
}

static void droid_close(uint32_t win) { (void)win; JNIEnv *e = env_here(); (*e)->CallStaticVoidMethod(e, g_host, g_close); settle(e); }
static void droid_frames(uint32_t win, int on) { (void)win; JNIEnv *e = env_here(); (*e)->CallStaticVoidMethod(e, g_host, g_frames, (jboolean)(on != 0)); settle(e); }
static void droid_back(uint32_t win, int on) { (void)win; JNIEnv *e = env_here(); (*e)->CallStaticVoidMethod(e, g_host, g_back, (jboolean)(on != 0)); settle(e); }
static void droid_ground(uint32_t win, uint32_t rgb) { (void)win; JNIEnv *e = env_here(); (*e)->CallStaticVoidMethod(e, g_host, g_ground, (jint)rgb); settle(e); }

static void droid_editor(uint32_t win, const zh_editor *ed) {
    (void)win;
    if (!ed) return;
    JNIEnv *e = env_here();
    if (!e) return;
    jint u[7] = { (jint)ed->active, (jint)ed->seen, (jint)ed->kind, (jint)ed->enter, (jint)ed->traits, (jint)ed->sel_from, (jint)ed->sel_to };
    jintArray words = (*e)->NewIntArray(e, 7);
    if (!words) { settle(e); return; }
    (*e)->SetIntArrayRegion(e, words, 0, 7, u);
    jbyteArray text = bytes_of(e, ed->text, ed->text_len);
    if (!text) {
        settle(e);
        (*e)->DeleteLocalRef(e, words);
        return;
    }
    (*e)->CallStaticVoidMethod(e, g_host, g_editor, words, text);
    settle(e);
    (*e)->DeleteLocalRef(e, words);
    (*e)->DeleteLocalRef(e, text);
}

static void droid_ax(uint32_t win, const uint8_t *packed, size_t len, const uint32_t *dropped, size_t dropped_count, int layout_changed, uint32_t focus_index, uint32_t focus_generation) {
    (void)win; (void)dropped; (void)dropped_count; (void)layout_changed; (void)focus_index; (void)focus_generation;
    JNIEnv *e = env_here();
    jbyteArray p = bytes_of(e, packed, len);
    (*e)->CallStaticVoidMethod(e, g_host, g_ax, p);
    settle(e);
    (*e)->DeleteLocalRef(e, p);
}

static int32_t droid_ask(uint64_t id, const char *json, size_t len) {
    JNIEnv *e = env_here();
    jbyteArray p = bytes_of(e, json, len);
    (*e)->CallStaticVoidMethod(e, g_host, g_ask, (jlong)id, p);
    settle(e);
    (*e)->DeleteLocalRef(e, p);
    return ZH_OK;
}

static int32_t droid_info(uint32_t what, char *out, size_t cap) {
    JNIEnv *e = env_here();
    jbyteArray a = (*e)->CallStaticObjectMethod(e, g_host, g_info, (jint)what);
    settle(e);
    if (!a) return 0;
    jsize n = (*e)->GetArrayLength(e, a);
    if ((size_t)n > cap) n = 0;
    (*e)->GetByteArrayRegion(e, a, 0, n, (jbyte *)out);
    (*e)->DeleteLocalRef(e, a);
    return (int32_t)n;
}

// ---- Secrets, for `zrowui_secrets` ----

static void wipe_and_drop(JNIEnv *e, jbyteArray a) {
    if (!a) return;
    jsize n = (*e)->GetArrayLength(e, a);
    jbyte *p = (*e)->GetByteArrayElements(e, a, NULL);
    if (p) { memset(p, 0, (size_t)n); (*e)->ReleaseByteArrayElements(e, a, p, 0); }
    (*e)->DeleteLocalRef(e, a);
}

// `op` and the answers are those of pkg/secrets/c/secrets_android.c, which finds this by its name. Any thread but that of the UI; needs no window.
int32_t zh_android_secret(int32_t op, const uint8_t *app, size_t app_len, const uint8_t *name, size_t name_len, const uint8_t *value, size_t value_len, uint8_t *out, size_t cap,
                          uint64_t *len, uint8_t *why, size_t why_cap) {
    enum { UNAVAILABLE = 2, TOO_LARGE = 4, FAILED = 5 };
    int attached = 0;
    JNIEnv *e = env_here_flag(&attached);
    if (!e) return UNAVAILABLE;
    int32_t rc = FAILED;
    if (why_cap) snprintf((char *)why, why_cap, "Java");
    jbyteArray a = bytes_of(e, app, app_len), n = bytes_of(e, name, name_len), v = bytes_of(e, value, value_len), got = NULL;
    if (a && n && v) got = (*e)->CallStaticObjectMethod(e, g_host, g_secret, (jint)op, a, n, v);
    settle(e);
    // One byte for the answer, then the secret or the code of what went wrong.
    jsize size = got ? (*e)->GetArrayLength(e, got) : 0;
    if (size > 0) {
        jbyte first = 0;
        (*e)->GetByteArrayRegion(e, got, 0, 1, &first);
        rc = first;
        size_t more = (size_t)size - 1u;
        if (rc == FAILED && why_cap) {
            size_t take = more < why_cap ? more : why_cap - 1u;
            (*e)->GetByteArrayRegion(e, got, 1, (jsize)take, (jbyte *)why);
            why[take] = 0;
        } else if (rc == 0 && more > cap) rc = TOO_LARGE;
        else if (rc == 0) {
            if (more) (*e)->GetByteArrayRegion(e, got, 1, (jsize)more, (jbyte *)out);
            *len = more;
        }
    }
    wipe_and_drop(e, got);
    wipe_and_drop(e, v);
    wipe_and_drop(e, n);
    wipe_and_drop(e, a);
    detach_if_needed(attached);
    return rc;
}

static zh_system g_droid = {
    .open = droid_open, .close = droid_close, .frames = droid_frames, .editor = droid_editor, .back = droid_back, .ground = droid_ground, .ax = droid_ax, .ask = droid_ask, .info = droid_info,
};

// ---- What Java calls, on the UI thread ----

static int32_t enter_app(void) { (void)env_here(); return zapp_thread_enter(); }
static void leave_app(void) { zapp_thread_leave(); }
static void app_ended(int32_t code) {
    JNIEnv *e = env_here();
    (*e)->CallStaticVoidMethod(e, g_host, g_ended, (jint)code);
    settle(e);
    (*g_vm)->DetachCurrentThread(g_vm);
}

// What the app prints would go nowhere: it goes to the log.
static void *print_to_log(void *arg) {
    int from = (int)(intptr_t)arg;
    char line[1024];
    size_t n = 0;
    ssize_t got;
    while ((got = read(from, line + n, sizeof line - 1u - n)) > 0) {
        n += (size_t)got;
        for (;;) {
            char *end = memchr(line, '\n', n);
            size_t len = end ? (size_t)(end - line) : n;
            if (!end && n < sizeof line - 1u) break;
            char cut = line[len];
            line[len] = 0;
            __android_log_write(ANDROID_LOG_INFO, "zrowui", line);
            line[len] = cut;
            size_t used = end ? len + 1u : len;
            memmove(line, line + used, n - used);
            n -= used;
            if (!n) break;
        }
    }
    return NULL;
}

static void take_prints(void) {
    int p[2];
    if (pipe(p)) return;
    dup2(p[1], STDOUT_FILENO);
    dup2(p[1], STDERR_FILENO);
    close(p[1]);
    pthread_t t;
    if (pthread_create(&t, NULL, print_to_log, (void *)(intptr_t)p[0]) == 0) pthread_detach(t);
}

// `pkg/haptics` belongs to `zrowui_ui`; a program with the host alone has none.
extern void zrowui_haptics_set_performer(uint64_t fn) __attribute__((weak));
static void droid_feel(uint32_t code, uint32_t quick) { JNIEnv *e = env_here(); (*e)->CallStaticVoidMethod(e, g_host, g_feel, (jint)code, (jboolean)(quick != 0)); settle(e); }
static void j_feels(JNIEnv *e, jclass c) { (void)e; (void)c; if (zrowui_haptics_set_performer) zrowui_haptics_set_performer((uint64_t)(uintptr_t)droid_feel); }

static void j_start(JNIEnv *e, jclass c, jlong caps, jlong uses) {
    (void)e; (void)c;
    take_prints();
    g_droid.caps = (uint64_t)caps;
    g_droid.uses = (uint64_t)uses;
    zh_register(&g_droid);
    zh_start_app(zrowui_app_main, enter_app, leave_app, app_ended);
}

static void j_surface(JNIEnv *e, jclass c, jobject surface) {
    (void)c;
    if (g_window) { zh_take_surface(ZH_FIRST, 2000); ANativeWindow_release(g_window); }
    g_window = surface ? ANativeWindow_fromSurface(e, surface) : NULL;
    if (g_window) zh_put_surface(ZH_FIRST, g_window, ZH_SURFACE_ANDROID);
}

// The app opened its window again and has let go of the surface that is still there.
static void j_again(JNIEnv *e, jclass c) { (void)e; (void)c; if (g_window) zh_put_surface(ZH_FIRST, g_window, ZH_SURFACE_ANDROID); }

static void j_screen(JNIEnv *e, jclass c, jint w, jint h, jfloatArray floats, jint flags) {
    (void)c;
    if (!floats || (*e)->GetArrayLength(e, floats) < 8) return;
    jfloat f[8];
    (*e)->GetFloatArrayRegion(e, floats, 0, 8, f);
    zh_screen_info s = {
        .w_px = (uint32_t)w, .h_px = (uint32_t)h, .scale = f[0], .safe = { f[1], f[2], f[3], f[4] }, .keyboard = f[5], .text_scale = f[6], .corner = f[7], .flags = (uint32_t)flags,
    };
    zh_put_screen(ZH_FIRST, &s);
}

static jboolean j_shown(JNIEnv *e, jclass c, jint w, jint h, jint ms) { (void)e; (void)c; return zh_wait_presented(ZH_FIRST, (uint32_t)w, (uint32_t)h, (uint32_t)ms) == 0; }
static void j_frame(JNIEnv *e, jclass c, jfloat period) { (void)e; (void)c; zh_push_frame(ZH_FIRST, period); }
static void j_touch(JNIEnv *e, jclass c, jint what, jint finger, jfloat x, jfloat y, jfloat force, jlong ns) {
    (void)e; (void)c;
    zh_push_touch(ZH_FIRST, (uint32_t)what, (uint32_t)finger, x, y, force, (uint64_t)ns);
}
static jint j_motion_begin(JNIEnv *e, jclass c, jint hz) { (void)e; (void)c; return (jint)zh_motion_begin(hz < 0 ? 0u : (uint32_t)hz); }
static void j_motion_read(JNIEnv *e, jclass c, jint turn, jlong ns, jfloatArray values, jint n) {
    (void)c;
    jfloat v[17];
    if (n > 17) return;
    (*e)->GetFloatArrayRegion(e, values, 0, n, v);
    zh_motion_read(ZH_MOTION_ANDROID, (uint32_t)turn, (uint64_t)ns, v, (size_t)n);
}
static void j_life(JNIEnv *e, jclass c, jint what) { (void)e; (void)c; zh_push(0, ZH_EV_LIFE, (uint32_t[]){ (uint32_t)what }, 1, NULL, 0, 0, NULL, 0); }
static void j_back(JNIEnv *e, jclass c, jint phase, jfloat part, jfloat x, jfloat y) {
    (void)e; (void)c;
    zh_push(ZH_FIRST, ZH_EV_BACK, (uint32_t[]){ (uint32_t)phase }, 1, (float[]){ part, x, y }, 3, 0, NULL, 0);
}
static void j_ax(JNIEnv *e, jclass c, jint index, jint generation, jint what) {
    (void)e; (void)c;
    zh_push(ZH_FIRST, ZH_EV_AX_ACTION, (uint32_t[]){ (uint32_t)index, (uint32_t)generation, (uint32_t)what }, 3, NULL, 0, 0, NULL, 0);
}

static char *copy_bytes(JNIEnv *e, jbyteArray a, size_t *n) {
    *n = a ? (size_t)(*e)->GetArrayLength(e, a) : 0;
    char *p = malloc(*n + 1u);
    if (!p) { *n = 0; return NULL; }
    if (*n) (*e)->GetByteArrayRegion(e, a, 0, (jsize)*n, (jbyte *)p);
    p[*n] = 0;
    return p;
}

// `words` are the first ones of the event, `ZH_EV_FIELD` and `ZH_EV_KEY`.
static void j_words(JNIEnv *e, jclass c, jint kind, jintArray words, jbyteArray text) {
    (void)c;
    if (!words) return;
    jint u[8] = { 0 };
    jsize count = (*e)->GetArrayLength(e, words);
    if (count > 0) (*e)->GetIntArrayRegion(e, words, 0, count > 8 ? 8 : count, u);
    size_t n;
    char *p = copy_bytes(e, text, &n);
    zh_push(ZH_FIRST, kind, (const uint32_t *)u, 8, NULL, 0, 0, p, n);
    free(p);
}

static void j_answer(JNIEnv *e, jclass c, jlong id, jint status, jbyteArray text) {
    (void)c;
    size_t n;
    char *p = copy_bytes(e, text, &n);
    zh_push_answer((uint64_t)id, (uint32_t)status, p, n);
    free(p);
}

static void j_system(JNIEnv *e, jclass c, jbyteArray text) {
    (void)c;
    size_t n;
    char *p = copy_bytes(e, text, &n);
    zh_push_system(p, n);
    free(p);
}

// ---- The camera, on its own thread ----

static void picture_done(zh_picture *p) {
    if (!p) return;
    if (p->live[0]) AHardwareBuffer_release(p->live[0]);
    if (p->live[1]) {
        int attached = 0;
        JNIEnv *e = env_here_flag(&attached);
        if (e) {
            (*e)->CallStaticVoidMethod(e, g_host, g_picture_done, (jobject)p->live[1]);
            settle(e);
            (*e)->DeleteGlobalRef(e, (jobject)p->live[1]);
            detach_if_needed(attached);
        }
    }
}

// `image` lends `buffer` until it is closed: the camera writes no other picture into it meanwhile.
static void j_picture(JNIEnv *e, jclass c, jobject buffer, jobject image, jint w, jint h) {
    (void)c;
    if (!buffer || !image || w <= 0 || h <= 0) return;
    AHardwareBuffer *b = AHardwareBuffer_fromHardwareBuffer(e, buffer);
    if (!b) return;
    jobject gimg = (*e)->NewGlobalRef(e, image);
    if (!gimg) { settle(e); return; }
    AHardwareBuffer_acquire(b);
    zh_picture p = { .live = { b, gimg }, .w = (uint32_t)w, .h = (uint32_t)h, .drop = picture_done };
    zh_put_picture(&p);
}

static jboolean j_wants_frame(JNIEnv *e, jclass c) { (void)e; (void)c; return zh_wants_frame() != 0; }
static void j_frame_copy(JNIEnv *e, jclass c, jobject rgba, jint w, jint h) {
    (void)c;
    if (!rgba || w <= 0 || h <= 0) return;
    void *addr = (*e)->GetDirectBufferAddress(e, rgba);
    if (!addr) return;
    jlong cap = (*e)->GetDirectBufferCapacity(e, rgba);
    uint64_t need = (uint64_t)(uint32_t)w * (uint64_t)(uint32_t)h * 4ull;
    if (cap < 0 || (uint64_t)cap < need) return;
    zh_put_frame(addr, (uint32_t)w, (uint32_t)h);
}

JNIEXPORT jint JNI_OnLoad(JavaVM *vm, void *reserved) {
    (void)reserved;
    g_vm = vm;
    JNIEnv *e = env_here();
    if (!e) return JNI_ERR;
    jclass local = (*e)->FindClass(e, "dev/zrowui/host/Host");
    if (!local) return JNI_ERR;
    g_host = (*e)->NewGlobalRef(e, local);
    (*e)->DeleteLocalRef(e, local);
    if (!g_host) return JNI_ERR;
    static const JNINativeMethod natives[] = {
        { "start", "(JJ)V", (void *)j_start }, { "feels", "()V", (void *)j_feels }, { "surface", "(Landroid/view/Surface;)V", (void *)j_surface }, { "surfaceAgain", "()V", (void *)j_again }, { "screen", "(II[FI)V", (void *)j_screen },
        { "shown", "(III)Z", (void *)j_shown }, { "frame", "(F)V", (void *)j_frame }, { "touch", "(IIFFFJ)V", (void *)j_touch }, { "life", "(I)V", (void *)j_life },
        { "motionBegin", "(I)I", (void *)j_motion_begin }, { "motionRead", "(IJ[FI)V", (void *)j_motion_read },
        { "backMoves", "(IFFF)V", (void *)j_back }, { "axAction", "(III)V", (void *)j_ax }, { "words", "(I[I[B)V", (void *)j_words },
        { "answer", "(JI[B)V", (void *)j_answer }, { "system", "([B)V", (void *)j_system },
        { "picture", "(Landroid/hardware/HardwareBuffer;Landroid/media/Image;II)V", (void *)j_picture }, { "wantsFrame", "()Z", (void *)j_wants_frame },
        { "frameCopy", "(Ljava/nio/ByteBuffer;II)V", (void *)j_frame_copy },
    };
    if ((*e)->RegisterNatives(e, g_host, natives, sizeof natives / sizeof natives[0])) return JNI_ERR;
    const struct { jmethodID *to; const char *name, *sig; } calls[] = {
        { &g_open, "onOpen", "(I)V" }, { &g_close, "onClose", "()V" }, { &g_frames, "onFrames", "(Z)V" }, { &g_editor, "onEditor", "([I[B)V" }, { &g_back, "onBack", "(Z)V" },
        { &g_ground, "onGround", "(I)V" }, { &g_ax, "onAx", "([B)V" }, { &g_ask, "onAsk", "(J[B)V" }, { &g_info, "onInfo", "(I)[B" }, { &g_ended, "onEnded", "(I)V" },
        { &g_feel, "onFeel", "(IZ)V" }, { &g_picture_done, "onPictureDone", "(Landroid/media/Image;)V" }, { &g_secret, "onSecret", "(I[B[B[B)[B" },
    };
    for (size_t i = 0; i < sizeof calls / sizeof calls[0]; i++) {
        *calls[i].to = (*e)->GetStaticMethodID(e, g_host, calls[i].name, calls[i].sig);
        if (!*calls[i].to) return JNI_ERR;
    }
    return JNI_VERSION_1_6;
}
#endif
