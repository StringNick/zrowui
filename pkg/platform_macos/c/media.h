// Media domain v1 (docs/decisions/media.md): the macOS shim under services/media.zig. AVFoundation is already linked by service 12 (audio.m);
// CoreMedia, CoreVideo and MediaPlayer are NOT linked: they are bound on first use (dlopen + dlsym, NSClassFromString), so `otool -L` of
// libzrowui does not change and a process that opens no player loads none of them.
//
// Threads: every function may be called from any thread, but never concurrently for one object (the Zig table serialises them under its
// lock). Nothing here calls back into Zig, runs a block that names Zig memory, or arms a timer that outlives `release`: the table polls.
#ifndef ZR_MEDIA_H
#define ZR_MEDIA_H
#include <stdint.h>

// Status codes (Zig maps them to wire statuses).
#define ZRM_OK 0
#define ZRM_UNAVAILABLE 1   // a framework or symbol could not be bound
#define ZRM_FAILED 2        // the OS refused (no player, no engine)
#define ZRM_INVALID 3       // bad argument
#define ZRM_FULL 4          // stream queue full (should not happen: the table checks first)

// Player states (`zrm_poll.state`); the table derives "ready", "paused" and "ended" from these and its own commands.
#define ZRM_STATE_LOADING 0
#define ZRM_STATE_READY 1     // item ready to play, not advancing
#define ZRM_STATE_PLAYING 2   // timeControlStatus playing
#define ZRM_STATE_BUFFERING 3 // waiting to play at the asked rate
#define ZRM_STATE_ENDED 4     // the item reached its end (sticky until a seek or play)
#define ZRM_STATE_FAILED 5

// Error kinds (`zrm_poll.error`).
#define ZRM_ERROR_NONE 0
#define ZRM_ERROR_NETWORK 1
#define ZRM_ERROR_DECODE 2
#define ZRM_ERROR_NOT_SUPPORTED 3
#define ZRM_ERROR_PROTECTED 4
#define ZRM_ERROR_FAILED 5

#define ZRM_MAX_BUFFERED 8

typedef struct zrm_poll {
    uint32_t state;
    uint32_t error;
    double position;  // seconds, finite
    double duration;  // seconds; < 0 for none (a live stream, or not known yet)
    uint32_t width;   // presentation size of the video track, 0 when none (or audio-only player)
    uint32_t height;
    uint32_t buffered_count;  // ranges in `buffered`
    uint32_t seek_pending;    // non-zero while a seekToTime completion handler has not fired yet
    double buffered[2 * ZRM_MAX_BUFFERED];  // [start, end] pairs, seconds
} zrm_poll;

typedef struct zrm_player zrm_player;

// Opens `uri` (UTF-8, `len` bytes: an absolute file path or an https URL; the table already applied the remote policy). `headers` is
// `header_count` pairs of NUL-free UTF-8 strings packed as "name\0value\0" (may be NULL with count 0). `video` 0 makes an audio-only
// player (no video output). Never blocks on the network. ZRM_OK sets *out.
int zrm_player_open(const uint8_t *uri, uint32_t len, const uint8_t *headers, uint32_t headers_len, uint32_t header_count, int video, zrm_player **out);
// Stops playback, removes outputs and observers, frees. NULL is a no-op.
void zrm_player_release(zrm_player *p);
void zrm_player_play(zrm_player *p, float rate);
void zrm_player_pause(zrm_player *p);
// `exact` 1: zero tolerance; 0: the default tolerance. Asynchronous: poll's `position` moves when it completes.
void zrm_player_seek(zrm_player *p, double seconds, int exact);
void zrm_player_set_volume(zrm_player *p, float volume);  // 0..1
void zrm_player_set_muted(zrm_player *p, int muted);
void zrm_player_set_rate(zrm_player *p, float rate);       // applied now when playing, else at the next play
void zrm_player_set_preserves_pitch(zrm_player *p, int on);
void zrm_player_poll(zrm_player *p, zrm_poll *out);
// The newest decoded video frame for the item time now. When a frame newer than the last one returned is available: writes its size,
// and when `w * h * 4 <= cap` its pixels (premultiplied RGBA8, rows tight) into `out`, and returns 1. Returns 0 when there is no new frame,
// 2 when there is one but `cap` is short (the size is written; call again with a bigger buffer), -1 for an audio-only player.
int zrm_player_frame(zrm_player *p, uint8_t *out, uint32_t cap, uint32_t *w, uint32_t *h);

// A PCM push stream (AVAudioEngine + AVAudioPlayerNode). `sample_rate` 8000..192000, `channels` 1 or 2.
typedef struct zrm_stream zrm_stream;
int zrm_stream_open(uint32_t sample_rate, uint32_t channels, zrm_stream **out);
void zrm_stream_release(zrm_stream *s);
// Copies `frames` interleaved f32 frames (verifying `float_len >= frames * channels`) and schedules them; playback starts with the first write. ZRM_OK, ZRM_INVALID, or ZRM_FAILED.
int zrm_stream_write(zrm_stream *s, const float *interleaved, size_t float_len, uint32_t frames);
// Frames the engine finished playing since open (monotonic; the table's back-pressure reads it).
uint64_t zrm_stream_played_frames(zrm_stream *s);
void zrm_stream_set_volume(zrm_stream *s, float volume);

// Now Playing (MediaPlayer, bound on first use). `commands` is a bit set of ZRM_CMD_*; the handlers are registered for those only.
#define ZRM_CMD_PLAY (1u << 0)
#define ZRM_CMD_PAUSE (1u << 1)
#define ZRM_CMD_TOGGLE (1u << 2)
#define ZRM_CMD_NEXT (1u << 3)
#define ZRM_CMD_PREVIOUS (1u << 4)
#define ZRM_CMD_SEEK (1u << 5)
#define ZRM_CMD_STOP (1u << 6)
// Strings are UTF-8 with lengths (0: absent). `duration` < 0: none. `rate` 0 paused.
int zrm_now_playing_set(const uint8_t *title, uint32_t title_len, const uint8_t *artist, uint32_t artist_len, const uint8_t *album,
                        uint32_t album_len, double duration, double position, float rate, uint32_t commands);
int zrm_now_playing_clear(void);
// Takes the oldest remote command the OS delivered (a bounded ring, 32): returns 1 with *command (one ZRM_CMD_* bit) and *position
// (seek only, else 0), 0 when none.
int zrm_now_playing_take(uint32_t *command, double *position);

// TEST: which of CoreMedia (bit 0), CoreVideo (bit 1), MediaPlayer (bit 2) this process has loaded (dyld's image list).
uint32_t zrm_loaded_images(void);
#endif
