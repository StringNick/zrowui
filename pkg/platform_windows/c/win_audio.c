#include "win_internal.h"
#include "win_bridge.h"

#include <mmdeviceapi.h>
#include <audioclient.h>
#include <stdlib.h>
#include <string.h>
#include <stdatomic.h>

enum { ZWB_VOICES = 10, ZWB_SLOTS = 192 };
static const double kSrcRate = 44100.0;

static const GUID ZWB_CLSID_MMDeviceEnumerator = {
    0xBCDE0395, 0xE52F, 0x467C, {0x8E, 0x3D, 0xC4, 0x57, 0x92, 0x91, 0x69, 0x2E}
};
static const GUID ZWB_IID_IMMDeviceEnumerator = {
    0xA95664D2, 0x9614, 0x4F35, {0xA7, 0x46, 0xDE, 0x8D, 0xB6, 0x36, 0x17, 0xE6}
};
static const GUID ZWB_IID_IAudioClient = {
    0x1CB9AD4C, 0xDBFA, 0x4C32, {0xB1, 0x78, 0xC2, 0xF5, 0x68, 0xA7, 0x03, 0xB2}
};
static const GUID ZWB_IID_IAudioRenderClient = {
    0xF294ACFC, 0x3146, 0x4483, {0xA7, 0xBF, 0xAD, 0xDC, 0xA7, 0xC2, 0x60, 0xE2}
};
static const GUID ZWB_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT = {
    0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71}
};

typedef struct ZwbSound {
    float *lr; // interleaved stereo 44.1 kHz
    uint32_t frames;
} ZwbSound;

typedef struct ZwbVoice {
    int active;
    uint32_t slot;
    double pos;
    float gain_l;
    float gain_r;
} ZwbVoice;

typedef struct ZwbSoundBank {
    CRITICAL_SECTION cs;
    ZwbSound slots[ZWB_SLOTS];
    ZwbVoice voices[ZWB_VOICES];
    uint32_t next_voice;
    _Atomic int64_t plays;
    _Atomic int32_t run;
    _Atomic int32_t broken;
    _Atomic int32_t refs;
    HANDLE thread;
    HANDLE wake;
} ZwbSoundBank;

static void bank_release(ZwbSoundBank *b) {
    if (!b) return;
    if (atomic_fetch_sub_explicit(&b->refs, 1, memory_order_acq_rel) == 1) {
        if (b->wake) CloseHandle(b->wake);
        for (int i = 0; i < ZWB_SLOTS; i++) free(b->slots[i].lr);
        DeleteCriticalSection(&b->cs);
        free(b);
    }
}

static uint32_t rd32(const uint8_t *p) { uint32_t v; memcpy(&v, p, 4); return v; }
static uint16_t rd16(const uint8_t *p) { uint16_t v; memcpy(&v, p, 2); return v; }

static void mix_into(ZwbSoundBank *b, float *out, uint32_t frames, uint32_t channels, uint32_t rate, int is_float) {
    double step = kSrcRate / (double)(rate ? rate : 44100);
    EnterCriticalSection(&b->cs);
    for (uint32_t i = 0; i < frames; i++) {
        float l = 0.0f, r = 0.0f;
        for (int v = 0; v < ZWB_VOICES; v++) {
            ZwbVoice *vc = &b->voices[v];
            if (!vc->active) continue;
            ZwbSound *snd = &b->slots[vc->slot];
            if (!snd->lr || snd->frames == 0) { vc->active = 0; continue; }
            uint32_t idx = (uint32_t)vc->pos;
            if (idx >= snd->frames) { vc->active = 0; continue; }
            float frac = (float)(vc->pos - (double)idx);
            uint32_t idx2 = (idx + 1 < snd->frames) ? (idx + 1) : idx;
            float sl = snd->lr[idx * 2] * (1.0f - frac) + snd->lr[idx2 * 2] * frac;
            float sr = snd->lr[idx * 2 + 1] * (1.0f - frac) + snd->lr[idx2 * 2 + 1] * frac;
            l += sl * vc->gain_l;
            r += sr * vc->gain_r;
            vc->pos += step;
            if ((uint32_t)vc->pos >= snd->frames) vc->active = 0;
        }
        if (l > 1.0f) l = 1.0f; else if (l < -1.0f) l = -1.0f;
        if (r > 1.0f) r = 1.0f; else if (r < -1.0f) r = -1.0f;
        if (is_float) {
            if (channels >= 2) {
                out[i * channels] = l;
                out[i * channels + 1] = r;
                for (uint32_t c = 2; c < channels; c++) out[i * channels + c] = 0.0f;
            } else if (channels == 1) {
                out[i] = 0.5f * (l + r);
            }
        } else {
            int16_t *pcm = (int16_t *)out;
            if (channels >= 2) {
                pcm[i * channels] = (int16_t)(l * 32767.0f);
                pcm[i * channels + 1] = (int16_t)(r * 32767.0f);
                for (uint32_t c = 2; c < channels; c++) pcm[i * channels + c] = 0;
            } else if (channels == 1) {
                pcm[i] = (int16_t)(0.5f * (l + r) * 32767.0f);
            }
        }
    }
    LeaveCriticalSection(&b->cs);
}

static DWORD WINAPI audio_thread_proc(LPVOID param) {
    ZwbSoundBank *b = (ZwbSoundBank *)param;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);

    IMMDeviceEnumerator *enumer = NULL;
    IMMDevice *dev = NULL;
    IAudioClient *client = NULL;
    IAudioRenderClient *render = NULL;
    WAVEFORMATEX *pwfx = NULL;

    HRESULT hr = CoCreateInstance(&ZWB_CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL,
        &ZWB_IID_IMMDeviceEnumerator, (void **)&enumer);
    if (SUCCEEDED(hr) && enumer) hr = enumer->lpVtbl->GetDefaultAudioEndpoint(enumer, eRender, eConsole, &dev);
    if (SUCCEEDED(hr) && dev) hr = dev->lpVtbl->Activate(dev, &ZWB_IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&client);
    if (SUCCEEDED(hr) && client) hr = client->lpVtbl->GetMixFormat(client, &pwfx);
    if (SUCCEEDED(hr) && pwfx) {
        hr = client->lpVtbl->Initialize(client, AUDCLNT_SHAREMODE_SHARED, 0, 10000000 / 10, 0, pwfx, NULL);
    }
    if (SUCCEEDED(hr) && client) {
        hr = client->lpVtbl->GetService(client, &ZWB_IID_IAudioRenderClient, (void **)&render);
    }
    if (FAILED(hr) || !render || !pwfx) {
        atomic_store_explicit(&b->broken, 1, memory_order_release);
        goto cleanup;
    }

    int is_float = (pwfx->wFormatTag == WAVE_FORMAT_IEEE_FLOAT);
    if (pwfx->wFormatTag == WAVE_FORMAT_EXTENSIBLE && pwfx->cbSize >= 22) {
        const WAVEFORMATEXTENSIBLE *ext = (const WAVEFORMATEXTENSIBLE *)pwfx;
        if (IsEqualGUID(&ext->SubFormat, &ZWB_KSDATAFORMAT_SUBTYPE_IEEE_FLOAT)) is_float = 1;
    }
    UINT32 buf_frames = 0;
    client->lpVtbl->GetBufferSize(client, &buf_frames);
    client->lpVtbl->Start(client);

    while (atomic_load_explicit(&b->run, memory_order_acquire)) {
        UINT32 pad = 0;
        if (FAILED(client->lpVtbl->GetCurrentPadding(client, &pad))) break;
        UINT32 avail = buf_frames > pad ? (buf_frames - pad) : 0;
        if (avail > 0) {
            BYTE *data = NULL;
            if (SUCCEEDED(render->lpVtbl->GetBuffer(render, avail, &data)) && data) {
                mix_into(b, (float *)data, avail, pwfx->nChannels, pwfx->nSamplesPerSec, is_float);
                render->lpVtbl->ReleaseBuffer(render, avail, 0);
            }
        }
        WaitForSingleObject(b->wake, 10);
    }
    client->lpVtbl->Stop(client);

cleanup:
    if (pwfx) CoTaskMemFree(pwfx);
    if (render) render->lpVtbl->Release(render);
    if (client) client->lpVtbl->Release(client);
    if (dev) dev->lpVtbl->Release(dev);
    if (enumer) enumer->lpVtbl->Release(enumer);
    CoUninitialize();
    bank_release(b);
    return 0;
}

uint64_t zwb_bank_new(void) {
    ZwbSoundBank *b = (ZwbSoundBank *)calloc(1, sizeof(*b));
    if (!b) return 0;
    InitializeCriticalSection(&b->cs);
    atomic_init(&b->refs, 1);
    b->wake = CreateEventW(NULL, FALSE, FALSE, NULL);
    return (uint64_t)(uintptr_t)b;
}

int32_t zwb_bank_load(uint64_t handle, uint32_t slot, const uint8_t *wav, size_t len) {
    ZwbSoundBank *b = (ZwbSoundBank *)(uintptr_t)handle;
    if (!b || slot >= ZWB_SLOTS || !wav || len <= 44 || memcmp(wav, "RIFF", 4) || memcmp(wav + 36, "data", 4)) return -1;
    uint16_t channels = rd16(wav + 22);
    if (rd16(wav + 20) != 1 || rd16(wav + 34) != 16 || channels < 1 || channels > 2 || rd32(wav + 24) != (uint32_t)kSrcRate) return -2;
    size_t bytes = rd32(wav + 40);
    if (bytes > len - 44) bytes = len - 44;
    uint32_t frames = (uint32_t)(bytes / (2u * channels));
    float *lr = frames ? (float *)malloc((size_t)frames * 2 * sizeof(float)) : NULL;
    if (!lr && frames) return -1;
    const int16_t *in = (const int16_t *)(wav + 44);
    for (uint32_t i = 0; i < frames; i++) {
        lr[i * 2] = (float)in[i * channels] / 32768.0f;
        lr[i * 2 + 1] = (float)in[i * channels + channels - 1u] / 32768.0f;
    }
    EnterCriticalSection(&b->cs);
    free(b->slots[slot].lr);
    b->slots[slot].lr = lr;
    b->slots[slot].frames = frames;
    LeaveCriticalSection(&b->cs);
    return 0;
}

void zwb_bank_play(uint64_t handle, uint32_t slot, float gain, float pan) {
    ZwbSoundBank *b = (ZwbSoundBank *)(uintptr_t)handle;
    if (!b || slot >= ZWB_SLOTS || !(gain > 0.0f)) return;
    if (gain > 1.0f) gain = 1.0f;
    if (pan < -1.0f) pan = -1.0f; else if (pan > 1.0f) pan = 1.0f;
    float gl = gain * (pan <= 0.0f ? 1.0f : (1.0f - pan));
    float gr = gain * (pan >= 0.0f ? 1.0f : (1.0f + pan));

    EnterCriticalSection(&b->cs);
    if (b->slots[slot].lr && b->slots[slot].frames > 0) {
        ZwbVoice *vc = &b->voices[b->next_voice++ % ZWB_VOICES];
        vc->active = 1;
        vc->slot = slot;
        vc->pos = 0.0;
        vc->gain_l = gl;
        vc->gain_r = gr;
        atomic_fetch_add_explicit(&b->plays, 1, memory_order_relaxed);
    }
    LeaveCriticalSection(&b->cs);

    if (!b->thread && !atomic_load_explicit(&b->broken, memory_order_acquire)) {
        atomic_store_explicit(&b->run, 1, memory_order_release);
        atomic_fetch_add_explicit(&b->refs, 1, memory_order_acq_rel);
        b->thread = CreateThread(NULL, 0, audio_thread_proc, b, 0, NULL);
        if (!b->thread) {
            bank_release(b);
        }
    }
    if (b->wake) SetEvent(b->wake);
}

int64_t zwb_bank_plays(uint64_t handle) {
    ZwbSoundBank *b = (ZwbSoundBank *)(uintptr_t)handle;
    if (!b) return -1;
    if (atomic_load_explicit(&b->broken, memory_order_acquire)) return -1;
    return atomic_load_explicit(&b->plays, memory_order_acquire);
}

void zwb_bank_free(uint64_t handle) {
    ZwbSoundBank *b = (ZwbSoundBank *)(uintptr_t)handle;
    if (!b) return;
    atomic_store_explicit(&b->run, 0, memory_order_release);
    if (b->wake) SetEvent(b->wake);
    if (b->thread) {
        WaitForSingleObject(b->thread, 1000);
        CloseHandle(b->thread);
        b->thread = NULL;
    }
    bank_release(b);
}
