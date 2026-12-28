// Media domain Now Playing (media.h): MPNowPlayingInfoCenter + MPRemoteCommandCenter. MediaPlayer is not linked: the framework is
// dlopen'd on first use, classes come from NSClassFromString and the info keys from dlsym (falling back to their documented values);
// MediaPlayer headers are imported for declarations only (no class or constant symbol is referenced). Remote commands land in a bounded
// ring (32) under an unfair lock; a full ring refuses the new command (CommandFailed) rather than dropping the oldest.
#import <Foundation/Foundation.h>
#import <MediaPlayer/MediaPlayer.h>
#include <dispatch/dispatch.h>
#include <dlfcn.h>
#include <math.h>
#include <os/lock.h>
#include <stdint.h>

#include "media.h"

#define ZRM_HIDDEN __attribute__((visibility("hidden")))
#define ZRM_RING 32

static struct {
    int ok;
    Class info_center;
    Class command_center;
    NSString *title, *artist, *album, *duration, *elapsed, *rate;
} zrm_mp;

static NSString *zrm_mp_key(void *lib, const char *name, NSString *fallback) {
    NSString *__unsafe_unretained *sym = (NSString *__unsafe_unretained *)dlsym(lib, name);
    return (sym && *sym) ? *sym : fallback;
}

static void zrm_mp_bind_once(void *unused) {
    (void)unused;
    void *lib = dlopen("/System/Library/Frameworks/MediaPlayer.framework/MediaPlayer", RTLD_LAZY | RTLD_LOCAL);
    if (!lib) return;
    zrm_mp.info_center = NSClassFromString(@"MPNowPlayingInfoCenter");
    zrm_mp.command_center = NSClassFromString(@"MPRemoteCommandCenter");
    zrm_mp.title = zrm_mp_key(lib, "MPMediaItemPropertyTitle", @"title");
    zrm_mp.artist = zrm_mp_key(lib, "MPMediaItemPropertyArtist", @"artist");
    zrm_mp.album = zrm_mp_key(lib, "MPMediaItemPropertyAlbumTitle", @"albumTitle");
    zrm_mp.duration = zrm_mp_key(lib, "MPMediaItemPropertyPlaybackDuration", @"playbackDuration");
    zrm_mp.elapsed = zrm_mp_key(lib, "MPNowPlayingInfoPropertyElapsedPlaybackTime", @"MPNowPlayingInfoPropertyElapsedPlaybackTime");
    zrm_mp.rate = zrm_mp_key(lib, "MPNowPlayingInfoPropertyPlaybackRate", @"MPNowPlayingInfoPropertyPlaybackRate");
    zrm_mp.ok = zrm_mp.info_center && zrm_mp.command_center;
}

static int zrm_mp_bind(void) {
    static dispatch_once_t once;
    dispatch_once_f(&once, NULL, zrm_mp_bind_once);
    return zrm_mp.ok;
}

// ---- command ring --------------------------------------------------------------------------------------------------------------------

static os_unfair_lock zrm_ring_lock = OS_UNFAIR_LOCK_INIT;
static struct {
    uint32_t command;
    double position;
} zrm_ring[ZRM_RING];
static uint32_t zrm_ring_head, zrm_ring_count;

static MPRemoteCommandHandlerStatus zrm_ring_push(uint32_t command, double position) {
    MPRemoteCommandHandlerStatus status = MPRemoteCommandHandlerStatusSuccess;
    os_unfair_lock_lock(&zrm_ring_lock);
    if (zrm_ring_count >= ZRM_RING) {
        status = MPRemoteCommandHandlerStatusCommandFailed;  // full: refuse, never drop the oldest
    } else {
        uint32_t at = (zrm_ring_head + zrm_ring_count) % ZRM_RING;
        zrm_ring[at].command = command;
        zrm_ring[at].position = position;
        zrm_ring_count++;
    }
    os_unfair_lock_unlock(&zrm_ring_lock);
    return status;
}

ZRM_HIDDEN int zrm_now_playing_take(uint32_t *command, double *position) {
    int got = 0;
    os_unfair_lock_lock(&zrm_ring_lock);
    if (zrm_ring_count) {
        if (command) *command = zrm_ring[zrm_ring_head].command;
        if (position) *position = zrm_ring[zrm_ring_head].position;
        zrm_ring_head = (zrm_ring_head + 1) % ZRM_RING;
        zrm_ring_count--;
        got = 1;
    }
    os_unfair_lock_unlock(&zrm_ring_lock);
    if (!got) {
        if (command) *command = 0;
        if (position) *position = 0;
    }
    return got;
}

// ---- remote command targets ----------------------------------------------------------------------------------------------------------

// Registered (command, target) pairs, so `set` and `clear` remove exactly what they added. Guarded by `zrm_targets_lock`.
static NSMutableArray *zrm_targets;
static os_unfair_lock zrm_targets_lock = OS_UNFAIR_LOCK_INIT;

static NSArray *zrm_remote_commands(MPRemoteCommandCenter *center) {
    // Order matches the ZRM_CMD_* bits.
    return @[
        center.playCommand, center.pauseCommand, center.togglePlayPauseCommand, center.nextTrackCommand, center.previousTrackCommand,
        center.changePlaybackPositionCommand, center.stopCommand
    ];
}

static void zrm_remove_targets_locked(void) {
    for (NSArray *pair in zrm_targets) {
        MPRemoteCommand *command = pair[0];
        [command removeTarget:pair[1]];
    }
    [zrm_targets removeAllObjects];
}

static void zrm_register(uint32_t commands) {
    MPRemoteCommandCenter *center = [zrm_mp.command_center sharedCommandCenter];
    if (!center) return;
    NSArray *list = zrm_remote_commands(center);
    os_unfair_lock_lock(&zrm_targets_lock);
    if (!zrm_targets) zrm_targets = [NSMutableArray array];
    zrm_remove_targets_locked();
    for (uint32_t i = 0; i < list.count; i++) {
        MPRemoteCommand *command = list[i];
        uint32_t bit = 1u << i;
        command.enabled = (commands & bit) ? YES : NO;
        if (!(commands & bit)) continue;
        id target;
        if (bit == ZRM_CMD_SEEK) {
            target = [command addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent *event) {
                double at = 0;
                if ([event respondsToSelector:@selector(positionTime)]) at = ((MPChangePlaybackPositionCommandEvent *)event).positionTime;
                return zrm_ring_push(ZRM_CMD_SEEK, isfinite(at) && at > 0 ? at : 0);
            }];
        } else {
            target = [command addTargetWithHandler:^MPRemoteCommandHandlerStatus(MPRemoteCommandEvent *event) {
                (void)event;
                return zrm_ring_push(bit, 0);
            }];
        }
        if (target) [zrm_targets addObject:@[ command, target ]];
    }
    os_unfair_lock_unlock(&zrm_targets_lock);
}

static NSString *zrm_text(const uint8_t *bytes, uint32_t len) {
    if (!bytes || !len) return nil;
    return [[NSString alloc] initWithBytes:bytes length:len encoding:NSUTF8StringEncoding];
}

ZRM_HIDDEN int zrm_now_playing_set(const uint8_t *title, uint32_t title_len, const uint8_t *artist, uint32_t artist_len, const uint8_t *album,
                                   uint32_t album_len, double duration, double position, float rate, uint32_t commands) {
    @autoreleasepool {
        if ((title_len && !title) || (artist_len && !artist) || (album_len && !album)) return ZRM_INVALID;
        if (!zrm_mp_bind()) return ZRM_UNAVAILABLE;
        MPNowPlayingInfoCenter *center = (MPNowPlayingInfoCenter *)(id)[zrm_mp.info_center defaultCenter];
        if (!center) return ZRM_FAILED;
        NSMutableDictionary *info = [NSMutableDictionary dictionary];
        NSString *s;
        if ((s = zrm_text(title, title_len))) info[zrm_mp.title] = s;
        if ((s = zrm_text(artist, artist_len))) info[zrm_mp.artist] = s;
        if ((s = zrm_text(album, album_len))) info[zrm_mp.album] = s;
        if (isfinite(duration) && duration >= 0) info[zrm_mp.duration] = @(duration);
        info[zrm_mp.elapsed] = @(isfinite(position) && position > 0 ? position : 0);
        double r = isfinite(rate) && rate > 0 ? rate : 0;
        info[zrm_mp.rate] = @(r);
        center.nowPlayingInfo = info;
        center.playbackState = r > 0 ? MPNowPlayingPlaybackStatePlaying : MPNowPlayingPlaybackStatePaused;
        zrm_register(commands & 0x7fu);
        return ZRM_OK;
    }
}

ZRM_HIDDEN int zrm_now_playing_clear(void) {
    @autoreleasepool {
        if (!zrm_mp_bind()) return ZRM_UNAVAILABLE;
        zrm_register(0);
        MPNowPlayingInfoCenter *center = (MPNowPlayingInfoCenter *)(id)[zrm_mp.info_center defaultCenter];
        if (center) {
            center.nowPlayingInfo = nil;
            center.playbackState = MPNowPlayingPlaybackStateStopped;
        }
        os_unfair_lock_lock(&zrm_ring_lock);  // commands for the cleared session are stale
        zrm_ring_head = zrm_ring_count = 0;
        os_unfair_lock_unlock(&zrm_ring_lock);
        return ZRM_OK;
    }
}
