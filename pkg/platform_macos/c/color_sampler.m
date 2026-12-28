// Screen colour sampler (`NSColorSampler`, platform v43, service 24). Main thread only.
#import <AppKit/AppKit.h>
#include "services_internal.h"

@interface ZSColorSampleJob : NSObject
@property(nonatomic) uint64_t token;
@property(nonatomic) uint64_t generation;
@property(nonatomic) zs_color_sampler_done done;
@property(nonatomic) void *user;
@property(nonatomic, strong) id sampler;
@property(nonatomic) BOOL finished;
@end

@implementation ZSColorSampleJob
@end

static NSMutableArray<ZSColorSampleJob *> *g_color_jobs;
#ifdef ZR_TEST_HOOKS
static BOOL g_color_test_mode;
#endif

static void finish_job(ZSColorSampleJob *job, int32_t status, uint32_t picked, float r, float g, float b) {
    if (!job || job.finished) return;
    job.finished = YES;
    [g_color_jobs removeObject:job];
    zs_color_sampler_done done = job.done;
    void *user = job.user;
    job.done = NULL;
    job.user = NULL;
    job.sampler = nil;
    if (done && zs_generation() == job.generation) done(user, job.token, status, picked, r, g, b);
}

int zs_color_sampler_start(uint64_t token, zs_color_sampler_done done, void *user) {
    if (!zs_is_main()) return ZS_NOT_MAIN;
    if (!token || !done) return ZS_INVALID;
    const uint64_t gen = zs_generation();
    if (!gen) return ZS_UNAVAILABLE;
    if (!g_color_jobs) g_color_jobs = [NSMutableArray array];
    if (g_color_jobs.count >= 16) return ZS_LIMIT;

    ZSColorSampleJob *job = [ZSColorSampleJob new];
    job.token = token;
    job.generation = gen;
    job.done = done;
    job.user = user;
    [g_color_jobs addObject:job];

#ifdef ZR_TEST_HOOKS
    if (g_color_test_mode) return ZS_PENDING;
#endif

    if (@available(macOS 10.15, *)) {
        NSColorSampler *sampler = [[NSColorSampler alloc] init];
        job.sampler = sampler;
        [sampler showSamplerWithSelectionHandler:^(NSColor * _Nullable selectedColor) {
            if (job.finished || zs_generation() != job.generation) return;
            if (!selectedColor) {
                finish_job(job, ZS_OK, 0, 0.0f, 0.0f, 0.0f);
                return;
            }
            NSColor *srgb = [selectedColor colorUsingColorSpace:NSColorSpace.sRGBColorSpace];
            if (!srgb) {
                finish_job(job, ZS_FAILED, 0, 0.0f, 0.0f, 0.0f);
                return;
            }
            finish_job(job, ZS_OK, 1, (float)srgb.redComponent, (float)srgb.greenComponent, (float)srgb.blueComponent);
        }];
        return ZS_PENDING;
    }
    [g_color_jobs removeObject:job];
    return ZS_UNAVAILABLE;
}

void zs_color_sampler_cancel(uint64_t token) {
    if (!zs_is_main() || !g_color_jobs) return;
    for (ZSColorSampleJob *job in [g_color_jobs copy]) {
        if (job.token == token) {
            finish_job(job, ZS_CANCELED, 0, 0.0f, 0.0f, 0.0f);
            return;
        }
    }
}

void zs_color_sampler_stop(void) {
    if (!zs_is_main() || !g_color_jobs) return;
    for (ZSColorSampleJob *job in [g_color_jobs copy]) {
        finish_job(job, ZS_SHUTDOWN, 0, 0.0f, 0.0f, 0.0f);
    }
}

#ifdef ZR_TEST_HOOKS
void zs_color_sampler_test_mode(int on) {
    if (!zs_is_main()) return;
    g_color_test_mode = on != 0;
}

int zs_color_sampler_test_complete(uint64_t token, uint32_t picked, float r, float g, float b) {
    if (!zs_is_main() || !g_color_jobs) return ZS_UNAVAILABLE;
    for (ZSColorSampleJob *job in [g_color_jobs copy]) {
        if (job.token == token && !job.finished) {
            finish_job(job, ZS_OK, picked ? 1u : 0u, r, g, b);
            return ZS_OK;
        }
    }
    return ZS_UNAVAILABLE;
}
#endif
