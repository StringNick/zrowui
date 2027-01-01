// Effect programs (custom effects, CE3; docs/decisions/custom-effects.md). A package's fragment MSL is one translation unit with one fragment
// entry point (the tool names it effect_<name>). It is compiled here with `newLibraryWithSource`, and its pipeline takes the vertex stage of
// the shipped library (`effect_vs`, shaders/out/effect.vert.metal). The reflected bindings of the fragment function are returned, so the caller
// can check them against the interface the validator checked (set 0 binding 0 builtins, binding 1 the author's block, set 1 the inputs).
// The one compile: MSL text to a pipeline with the shipped vertex stage and the fragment's reflected bindings. `pipeline` (optional) receives
// a retained pipeline state on ZR_MTL_OK (release it with zr_mtl_effect_pipeline_release). Runs on the caller's thread.
static int effect_pipeline(ZrMtl *g, id<MTLLibrary> lib, zr_mtl_effect_binding *out, uint32_t cap, uint32_t *count, uint64_t *pipeline_ns, void **pipeline,
                           char *err, size_t err_cap);
static int effect_build(ZrMtl *g, const char *msl, size_t len, zr_mtl_effect_binding *out, uint32_t cap, uint32_t *count, uint64_t *library_ns,
                        uint64_t *pipeline_ns, void **pipeline, char *err, size_t err_cap) {
    if (pipeline) *pipeline = NULL;
    if (count) *count = 0;
    if (library_ns) *library_ns = 0;
    if (pipeline_ns) *pipeline_ns = 0;
    NSString *src = [[NSString alloc] initWithBytes:msl length:len encoding:NSUTF8StringEncoding];
    if (!src) {
        set_err(err, err_cap, @"effect MSL is not UTF-8");
        return ZR_MTL_COMPILE;
    }
    NSError *e = nil;
    uint64_t t0 = prep_now();
    id<MTLLibrary> lib = [g->device newLibraryWithSource:src options:nil error:&e];
    if (library_ns) *library_ns = prep_now() - t0;
    if (!lib) {
        set_err(err, err_cap, e ? e.localizedDescription : @"effect MSL compile failed");
        return ZR_MTL_COMPILE;
    }
    return effect_pipeline(g, lib, out, cap, count, pipeline_ns, pipeline, err, err_cap);
}

// The pipeline of a loaded effect library (from source or prebuilt): its one fragment entry point with the shipped vertex stage, and the
// fragment's reflected bindings.
static int effect_pipeline(ZrMtl *g, id<MTLLibrary> lib, zr_mtl_effect_binding *out, uint32_t cap, uint32_t *count, uint64_t *pipeline_ns, void **pipeline,
                           char *err, size_t err_cap) {
    NSError *e = nil;
    NSArray<NSString *> *names = lib.functionNames;
    if (names.count != 1) {
        set_err(err, err_cap, @"effect MSL must have exactly one entry point");
        return ZR_MTL_COMPILE;
    }
    id<MTLFunction> frag = [lib newFunctionWithName:names[0]];
    id<MTLFunction> vert = g->library ? [g->library newFunctionWithName:@"effect_vs"] : nil;
    if (!frag || !vert) {
        set_err(err, err_cap, @"effect vertex stage or fragment entry point missing");
        return ZR_MTL_COMPILE;
    }
    bool want_refl = (count != NULL) || (out != NULL && cap > 0);
    MTLPipelineOption refl_opts = want_refl ? (MTLPipelineOptionBindingInfo | MTLPipelineOptionBufferTypeInfo) : MTLPipelineOptionNone;
    uint64_t t_pipe = prep_now();
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = vert;
    d.fragmentFunction = frag;
    d.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    prep_blend(d);
    ZrPrep *pr = g->prep;
    bool had_archive = false;
    bool can_add = false;
    bool archive_hit = false;
    id<MTLRenderPipelineState> st = nil;
    MTLRenderPipelineReflection *r = nil;
    if (pr) {
        // MTLBinaryArchive is not safe to look up in while another thread adds to it or serializes it.
        // Keep the lock only around unpark/lookup/add so cold compiles on effect_queue stay concurrent.
        [pr->lock lock];
        prep_unpark_locked(pr);
        if (pr->archive) {
            had_archive = true;
            can_add = pr->archive_writable;
            if (pr->archive_loaded) {
                d.binaryArchives = @[pr->archive];
                st = [g->device newRenderPipelineStateWithDescriptor:d
                                                             options:MTLPipelineOptionFailOnBinaryArchiveMiss | refl_opts
                                                          reflection:(want_refl ? &r : nil)
                                                               error:&e];
                d.binaryArchives = nil;
                if (st && (!want_refl || r)) {
                    archive_hit = true;
                } else {
                    st = nil;
                    r = nil;
                    e = nil;
                }
            }
            prep_park_later_locked(pr);
        }
        [pr->lock unlock];
    }
    if (archive_hit) {
        atomic_fetch_add(&g->fx_archive_hits, 1);
    } else if (!st) {
        st = [g->device newRenderPipelineStateWithDescriptor:d
                                                     options:refl_opts
                                                  reflection:(want_refl ? &r : nil)
                                                       error:&e];
        if (st && (!want_refl || r) && had_archive) {
            atomic_fetch_add(&g->fx_archive_misses, 1);
            if (pr && can_add) {
                [pr->lock lock];
                prep_unpark_locked(pr);
                if (pr->archive && pr->archive_writable) {
                    if ([pr->archive addRenderPipelineFunctionsWithDescriptor:d error:nil]) {
                        pr->archive_dirty = true;
                        atomic_fetch_add(&g->fx_archive_inserts, 1);
                    }
                    prep_park_later_locked(pr);
                }
                [pr->lock unlock];
            }
        }
    }
    if (pipeline_ns) *pipeline_ns = prep_now() - t_pipe;
    if (!st || (want_refl && !r)) {
        set_err(err, err_cap, e ? e.localizedDescription : @"effect pipeline refused");
        return ZR_MTL_COMPILE;
    }
    if (want_refl) {
        NSArray<id<MTLBinding>> *bindings = r.fragmentBindings;
        if (count) *count = (uint32_t)bindings.count;
        if (bindings.count > cap) return ZR_MTL_LIMIT;
        for (NSUInteger i = 0; i < bindings.count; i++) {
            id<MTLBinding> b = bindings[i];
            zr_mtl_effect_binding *o = &out[i];
            switch (b.type) {
                case MTLBindingTypeBuffer: o->type = ZR_MTL_BINDING_BUFFER; break;
                case MTLBindingTypeTexture: o->type = ZR_MTL_BINDING_TEXTURE; break;
                case MTLBindingTypeSampler: o->type = ZR_MTL_BINDING_SAMPLER; break;
                default: o->type = ZR_MTL_BINDING_OTHER; break;
            }
            o->index = (uint32_t)b.index;
            o->size = b.type == MTLBindingTypeBuffer ? (uint32_t)((id<MTLBufferBinding>)b).bufferDataSize : 0;
            memset(o->name, 0, sizeof o->name);
            const char *name = b.name.UTF8String;
            if (name) strlcpy(o->name, name, sizeof o->name);
        }
    }
    if (pipeline) *pipeline = (__bridge_retained void *)st;
    return ZR_MTL_OK;
}

int zr_mtl_effect_reflect(zr_mtl *ctx, const char *msl, size_t len, zr_mtl_effect_binding *out, uint32_t cap, uint32_t *count, uint64_t *library_ns,
                          uint64_t *pipeline_ns, char *err, size_t err_cap) {
    ZrMtl *g = (__bridge ZrMtl *)ctx;
    if (!g || !msl || !len || !count || (cap && !out)) return ZR_MTL_INVALID;
    @autoreleasepool {
        int rc = effect_build(g, msl, len, out, cap, count, library_ns, pipeline_ns, NULL, err, err_cap);
        return rc;
    }
}

static int effect_build_prebuilt_data(ZrMtl *g, NSData *bytes, zr_mtl_effect_binding *out, uint32_t cap, uint32_t *count,
                                      uint64_t *library_ns, uint64_t *pipeline_ns, void **pipeline, char *err, size_t err_cap) {
    if (!bytes) {
        set_err(err, err_cap, @"cannot copy prebuilt effect metallib");
        return ZR_MTL_NO_MEMORY;
    }
    dispatch_data_t data = dispatch_data_create(bytes.bytes, bytes.length, dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        (void)bytes;
    });
    NSError *e = nil;
    uint64_t t0 = prep_now();
    id<MTLLibrary> lib = [g->device newLibraryWithData:data error:&e];
    if (library_ns) *library_ns = prep_now() - t0;
    if (!lib) {
        set_err(err, err_cap, e ? e.localizedDescription : @"prebuilt effect library refused");
        return ZR_MTL_COMPILE;
    }
    return effect_pipeline(g, lib, out, cap, count, pipeline_ns, pipeline, err, err_cap);
}

int zr_mtl_effect_build_prebuilt(zr_mtl *ctx, const uint8_t *lib_bytes, size_t len, zr_mtl_effect_binding *out, uint32_t cap, uint32_t *count,
                                 uint64_t *library_ns, uint64_t *pipeline_ns, void **pipeline, char *err, size_t err_cap) {
    ZrMtl *g = (__bridge ZrMtl *)ctx;
    if (!g || !lib_bytes || !len || !count || !pipeline || (cap && !out)) return ZR_MTL_INVALID;
    *pipeline = NULL;
    *count = 0;
    if (library_ns) *library_ns = 0;
    if (pipeline_ns) *pipeline_ns = 0;
    @autoreleasepool {
        NSData *bytes = [[NSData alloc] initWithBytes:lib_bytes length:len];
        return effect_build_prebuilt_data(g, bytes, out, cap, count, library_ns, pipeline_ns, pipeline, err, err_cap);
    }
}

void zr_mtl_effect_pipeline_release(void *pipeline) {
    if (pipeline) CFBridgingRelease(pipeline);
}

void zr_mtl_effect_pipeline_retain(void *pipeline) {
    if (pipeline) CFRetain(pipeline);
}

static void effect_queue_once(ZrMtl *g) {
    if (!g->effect_queue) {
        g->effect_queue = dispatch_queue_create("zrowui.effects", DISPATCH_QUEUE_CONCURRENT);
        g->effect_slots = dispatch_semaphore_create(4);
        g->effect_group = dispatch_group_create();
    }
}

int zr_mtl_effect_prebuilt_async(zr_mtl *ctx, const uint8_t *lib, size_t len, zr_mtl_effect_done done, void *user) {
    ZrMtl *g = (__bridge ZrMtl *)ctx;
    if (!g || !lib || !len || !done) return ZR_MTL_INVALID;
    effect_queue_once(g);
    NSData *copy = [[NSData alloc] initWithBytes:lib length:len];
    if (!copy) return ZR_MTL_NO_MEMORY;
    dispatch_group_enter(g->effect_group);
    dispatch_async(g->effect_queue, ^{
        dispatch_semaphore_wait(g->effect_slots, DISPATCH_TIME_FOREVER);
        @autoreleasepool {
            zr_mtl_effect_binding b[ZR_MTL_EFFECT_MAX_BINDINGS];
            uint32_t count = 0;
            uint64_t lib_ns = 0, pipe_ns = 0;
            void *pipe = NULL;
            char err[512] = {0};
            int rc = effect_build_prebuilt_data(g, copy, b, ZR_MTL_EFFECT_MAX_BINDINGS, &count, &lib_ns, &pipe_ns, &pipe, err, sizeof err);
            dispatch_semaphore_signal(g->effect_slots);
            done(user, rc, pipe, b, count, lib_ns, pipe_ns, err);
        }
        dispatch_group_leave(g->effect_group);
    });
    return ZR_MTL_OK;
}

int zr_mtl_effect_compile_async(zr_mtl *ctx, const char *msl, size_t len, zr_mtl_effect_done done, void *user) {
    ZrMtl *g = (__bridge ZrMtl *)ctx;
    if (!g || !msl || !len || !done) return ZR_MTL_INVALID;
    effect_queue_once(g);
    NSData *copy = [[NSData alloc] initWithBytes:msl length:len];
    if (!copy) return ZR_MTL_NO_MEMORY;
    dispatch_group_enter(g->effect_group);
    dispatch_async(g->effect_queue, ^{
        dispatch_semaphore_wait(g->effect_slots, DISPATCH_TIME_FOREVER);
        @autoreleasepool {
            zr_mtl_effect_binding b[ZR_MTL_EFFECT_MAX_BINDINGS];
            uint32_t count = 0;
            uint64_t lib_ns = 0, pipe_ns = 0;
            void *pipe = NULL;
            char err[512] = {0};
            int rc = effect_build(g, copy.bytes, copy.length, b, ZR_MTL_EFFECT_MAX_BINDINGS, &count, &lib_ns, &pipe_ns, &pipe, err, sizeof err);
            dispatch_semaphore_signal(g->effect_slots);
            // The callback takes the pipeline (or releases it) and must not block on this queue.
            done(user, rc, pipe, b, count, lib_ns, pipe_ns, err);
        }
        dispatch_group_leave(g->effect_group);
    });
    return ZR_MTL_OK;
}

int zr_mtl_effect_compile_sync(zr_mtl *ctx, const char *msl, size_t len, void **pipeline, char *err, size_t err_cap) {
    ZrMtl *g = (__bridge ZrMtl *)ctx;
    if (!g || !msl || !len || !pipeline) return ZR_MTL_INVALID;
    @autoreleasepool {
        zr_mtl_effect_binding b[ZR_MTL_EFFECT_MAX_BINDINGS];
        uint32_t count = 0;
        uint64_t lib_ns = 0, pipe_ns = 0;
        return effect_build(g, msl, len, b, ZR_MTL_EFFECT_MAX_BINDINGS, &count, &lib_ns, &pipe_ns, pipeline, err, err_cap);
    }
}

static void fx_ctx_slot_store(ZrMtl *g, uint32_t slot, int status, void *pipeline,
                              const zr_mtl_effect_binding *bindings, uint32_t count,
                              uint64_t library_ns, uint64_t pipeline_ns, const char *err) {
    os_unfair_lock_lock(&g->fx_slots_lock);
    zr_fx_slot *s = &g->fx_slots[slot];
    if (s->pipeline) {
        zr_mtl_effect_pipeline_release(s->pipeline);
        s->pipeline = NULL;
    }
    s->status = status;
    s->pipeline = pipeline;
    s->count = count;
    uint32_t n = (count < ZR_MTL_EFFECT_MAX_BINDINGS) ? count : ZR_MTL_EFFECT_MAX_BINDINGS;
    for (uint32_t i = 0; i < n; i++) s->bindings[i] = bindings[i];
    s->lib_ns = library_ns;
    s->pipe_ns = pipeline_ns;
    s->err[0] = '\0';
    if (err) strlcpy(s->err, err, sizeof(s->err));
    s->ready = 1;
    s->busy = 0;
    os_unfair_lock_unlock(&g->fx_slots_lock);
}

int zr_mtl_effect_compile_slot(zr_mtl *ctx, uint32_t slot, const char *msl, size_t len) {
    ZrMtl *g = (__bridge ZrMtl *)ctx;
    if (!g || !msl || !len || slot >= ZR_MTL_MAX_EFFECTS) return ZR_MTL_INVALID;
    effect_queue_once(g);
    NSData *copy = [[NSData alloc] initWithBytes:msl length:len];
    if (!copy) return ZR_MTL_NO_MEMORY;
    os_unfair_lock_lock(&g->fx_slots_lock);
    if (g->fx_slots[slot].busy) {
        os_unfair_lock_unlock(&g->fx_slots_lock);
        return ZR_MTL_BUSY;
    }
    if (g->fx_slots[slot].pipeline) {
        zr_mtl_effect_pipeline_release(g->fx_slots[slot].pipeline);
        g->fx_slots[slot].pipeline = NULL;
    }
    g->fx_slots[slot].ready = 0;
    g->fx_slots[slot].busy = 1;
    os_unfair_lock_unlock(&g->fx_slots_lock);
    dispatch_group_enter(g->effect_group);
    dispatch_async(g->effect_queue, ^{
        dispatch_semaphore_wait(g->effect_slots, DISPATCH_TIME_FOREVER);
        @autoreleasepool {
            zr_mtl_effect_binding b[ZR_MTL_EFFECT_MAX_BINDINGS];
            uint32_t count = 0;
            uint64_t lib_ns = 0, pipe_ns = 0;
            void *pipe = NULL;
            char err[512] = {0};
            int rc = effect_build(g, copy.bytes, copy.length, b, ZR_MTL_EFFECT_MAX_BINDINGS, &count, &lib_ns, &pipe_ns, &pipe, err, sizeof err);
            dispatch_semaphore_signal(g->effect_slots);
            fx_ctx_slot_store(g, slot, rc, pipe, b, count, lib_ns, pipe_ns, err);
        }
        dispatch_group_leave(g->effect_group);
    });
    return ZR_MTL_OK;
}

int zr_mtl_effect_prebuilt_slot(zr_mtl *ctx, uint32_t slot, const uint8_t *lib, size_t len) {
    ZrMtl *g = (__bridge ZrMtl *)ctx;
    if (!g || !lib || !len || slot >= ZR_MTL_MAX_EFFECTS) return ZR_MTL_INVALID;
    effect_queue_once(g);
    NSData *copy = [[NSData alloc] initWithBytes:lib length:len];
    if (!copy) return ZR_MTL_NO_MEMORY;
    os_unfair_lock_lock(&g->fx_slots_lock);
    if (g->fx_slots[slot].busy) {
        os_unfair_lock_unlock(&g->fx_slots_lock);
        return ZR_MTL_BUSY;
    }
    if (g->fx_slots[slot].pipeline) {
        zr_mtl_effect_pipeline_release(g->fx_slots[slot].pipeline);
        g->fx_slots[slot].pipeline = NULL;
    }
    g->fx_slots[slot].ready = 0;
    g->fx_slots[slot].busy = 1;
    os_unfair_lock_unlock(&g->fx_slots_lock);
    dispatch_group_enter(g->effect_group);
    dispatch_async(g->effect_queue, ^{
        dispatch_semaphore_wait(g->effect_slots, DISPATCH_TIME_FOREVER);
        @autoreleasepool {
            zr_mtl_effect_binding b[ZR_MTL_EFFECT_MAX_BINDINGS];
            uint32_t count = 0;
            uint64_t lib_ns = 0, pipe_ns = 0;
            void *pipe = NULL;
            char err[512] = {0};
            int rc = effect_build_prebuilt_data(g, copy, b, ZR_MTL_EFFECT_MAX_BINDINGS, &count, &lib_ns, &pipe_ns, &pipe, err, sizeof err);
            dispatch_semaphore_signal(g->effect_slots);
            fx_ctx_slot_store(g, slot, rc, pipe, b, count, lib_ns, pipe_ns, err);
        }
        dispatch_group_leave(g->effect_group);
    });
    return ZR_MTL_OK;
}

int zr_mtl_effect_take_slot(zr_mtl *ctx, uint32_t slot, int *out_status, void **out_pipeline,
                            zr_mtl_effect_binding *out_bindings, uint32_t cap, uint32_t *out_count,
                            uint64_t *out_lib_ns, uint64_t *out_pipe_ns, char *err, size_t err_cap) {
    ZrMtl *g = (__bridge ZrMtl *)ctx;
    if (!g || slot >= ZR_MTL_MAX_EFFECTS) return 0;
    os_unfair_lock_lock(&g->fx_slots_lock);
    zr_fx_slot *s = &g->fx_slots[slot];
    if (!s->ready) {
        os_unfair_lock_unlock(&g->fx_slots_lock);
        return 0;
    }
    if (out_status) *out_status = s->status;
    if (out_pipeline) *out_pipeline = s->pipeline;
    else if (s->pipeline) zr_mtl_effect_pipeline_release(s->pipeline);
    if (out_count) *out_count = s->count;
    uint32_t n = s->count < cap ? s->count : cap;
    if (n > ZR_MTL_EFFECT_MAX_BINDINGS) n = ZR_MTL_EFFECT_MAX_BINDINGS;
    if (out_bindings) {
        for (uint32_t i = 0; i < n; i++) out_bindings[i] = s->bindings[i];
    }
    if (out_lib_ns) *out_lib_ns = s->lib_ns;
    if (out_pipe_ns) *out_pipe_ns = s->pipe_ns;
    if (err && err_cap > 0) strlcpy(err, s->err, err_cap);
    s->ready = 0;
    s->pipeline = NULL;
    os_unfair_lock_unlock(&g->fx_slots_lock);
    return 1;
}

void zr_mtl_effect_drain(zr_mtl *ctx) {
    ZrMtl *g = (__bridge ZrMtl *)ctx;
    if (g && g->effect_group) dispatch_group_wait(g->effect_group, DISPATCH_TIME_FOREVER);
}

void zr_mtl_effect_archive_stats(zr_mtl *ctx, uint32_t *hits, uint32_t *misses, uint32_t *inserts) {
    ZrMtl *g = (__bridge ZrMtl *)ctx;
    if (!g) return;
    if (hits) *hits = atomic_load(&g->fx_archive_hits);
    if (misses) *misses = atomic_load(&g->fx_archive_misses);
    if (inserts) *inserts = atomic_load(&g->fx_archive_inserts);
}
