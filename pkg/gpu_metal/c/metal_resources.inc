static id<MTLTexture> make_target(ZrMtl *c, uint32_t w, uint32_t h) {
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                  width:w height:h mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    td.storageMode = MTLStorageModePrivate;
    return [c->device newTextureWithDescriptor:td];
}

static id<MTLBuffer> make_instances(ZrMtl *c, uint32_t n) {
    return [c->device newBufferWithLength:(NSUInteger)c->stride * n
                                  options:MTLResourceStorageModeShared | MTLResourceCPUCacheModeWriteCombined];
}

// A surface with its own ring (instance buffers and 1x1 target created lazily on demand). nil on failure.
static ZrSurface *make_surface(ZrMtl *c, uint32_t w, uint32_t h) {
    ZrSurface *s = [ZrSurface new];
    s->c = c;
    s->w = w;
    s->h = h;
    // Defer 1x1 offscreen targets (window surfaces and idle main surface never render offscreen); allocate real offscreen sizes eagerly.
    if (w > 1 || h > 1) {
        s->target = make_target(c, w, h);
        if (!s->target) return nil;
    }
    s->slots = dispatch_semaphore_create(ZR_MTL_FRAMES);
    if (!s->slots) return nil;
    s->single_flight = dispatch_semaphore_create(1);
    if (!s->single_flight) return nil;
    bool listed = false;
    os_unfair_lock_lock(&c->fx6a_lock);
    if (c->fx6a_nsurfaces == c->fx6a_capsurfaces) {
        uint32_t cap = c->fx6a_capsurfaces ? 2 * c->fx6a_capsurfaces : 4;
        void **grown = realloc(c->fx6a_surfaces, (size_t)cap * sizeof *grown);
        if (grown) {
            c->fx6a_surfaces = grown;
            c->fx6a_capsurfaces = cap;
        }
    }
    if (c->fx6a_nsurfaces < c->fx6a_capsurfaces) {
        c->fx6a_surfaces[c->fx6a_nsurfaces++] = (__bridge void *)s;
        listed = true;
    }
    os_unfair_lock_unlock(&c->fx6a_lock);
    return listed ? s : nil;
}
enum { ZR_PS_SIMPLE = 2 | 4 | 16 };  // kFillExt | kBorder | kGlyph: 0 B GPU thread-scratch spill
enum { ZR_PS_NO_IMAGE = 63 };        // all non-image paths: avoids +3 MB kImage thread-scratch spill
enum { ZR_PS_IMAGE_SIMPLE = ZR_PS_SIMPLE | 128 }; // kFillExt | kBorder | kGlyph | kImage without shadow/clip/cont
enum { ZR_PS_GENERAL = 63 | 128 };   // the class bits of the general pipeline: every fragment constant true
static id<MTLFunction> ps_function(id<MTLLibrary> lib, uint32_t m, NSError **e);
static id<MTLFunction> ps_function_named(id<MTLLibrary> lib, NSString *name, uint32_t m, NSError **e);


// ---- Pipeline preparation: library + general pipeline + halve, built off the caller's thread, cached in a binary archive. ----

static uint64_t prep_now(void) { return clock_gettime_nsec_np(CLOCK_UPTIME_RAW); }

#if !TARGET_OS_SIMULATOR
static const uint8_t *prep_msl_bytes(ZrPrep *p, size_t *out_len) {
    if (p->msl_ptr && p->msl_len > 0) {
        *out_len = p->msl_len;
        return p->msl_ptr;
    }
    if (p->src) {
        const char *u = p->src.UTF8String;
        *out_len = u ? strlen(u) : 0;
        return (const uint8_t *)u;
    }
    *out_len = 0;
    return NULL;
}

static const uint8_t *prep_lib_bytes(ZrPrep *p, size_t *out_len) {
    if (p->lib_ptr && p->lib_len > 0) {
        *out_len = p->lib_len;
        return p->lib_ptr;
    }
    if (p->lib_data) {
        *out_len = p->lib_data.length;
        return (const uint8_t *)p->lib_data.bytes;
    }
    *out_len = 0;
    return NULL;
}

static NSString *archive_key(ZrPrep *p) {
    CC_SHA256_CTX h;
    CC_SHA256_Init(&h);
    static const char tag[] = "zrowui-pipelines-2";
    CC_SHA256_Update(&h, tag, sizeof tag);
    size_t msl_n = 0;
    const uint8_t *msl_b = prep_msl_bytes(p, &msl_n);
    if (msl_b && msl_n > 0) CC_SHA256_Update(&h, msl_b, (CC_LONG)msl_n);
    // A library from the prebuilt metallib is other AIR than the one compiled from `src` (another compiler): its pipelines live in their own
    // file, so switching between the two never mixes them in one archive.
    if (p->library_origin == ZR_MTL_LIBRARY_PREBUILT) {
        size_t lib_n = 0;
        const uint8_t *lib_b = prep_lib_bytes(p, &lib_n);
        if (lib_b && lib_n > 0) {
            static const char lib_tag[] = "prebuilt-metallib";
            CC_SHA256_Update(&h, lib_tag, sizeof lib_tag);
            CC_SHA256_Update(&h, lib_b, (CC_LONG)lib_n);
        }
    }
    uint64_t reg = p->device.registryID;
    CC_SHA256_Update(&h, &reg, sizeof reg);
    NSString *id = [NSString stringWithFormat:@"%@|%@", p->device.name, NSProcessInfo.processInfo.operatingSystemVersionString];
    CC_SHA256_Update(&h, id.UTF8String, (CC_LONG)strlen(id.UTF8String));
    unsigned char d[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256_Final(d, &h);
    NSMutableString *hex = [NSMutableString stringWithCapacity:32];
    for (int i = 0; i < 16; i++) [hex appendFormat:@"%02x", d[i]];
    return hex;
}

// Another build may still be in use beside this one: its file goes only when nobody has written it for so long,
// or when the newer files of other builds already take up so much together.
enum { ZR_MTL_ARCHIVE_KEEP_S = 7 * 24 * 3600, ZR_MTL_ARCHIVE_OTHERS_MAX = 64 << 20 };

// Removes the old archives of other shaders, devices or systems, and abandoned temporaries.
static void prune_cache(NSString *dir, NSString *keep) {
    NSFileManager *fm = [NSFileManager defaultManager];
    NSMutableArray<NSArray *> *others = [NSMutableArray new]; // [written, size, path]
    for (NSString *n in [fm contentsOfDirectoryAtPath:dir error:nil] ?: @[]) {
        if (![n hasPrefix:@"pipelines-"] || [n isEqualToString:keep]) continue;
        const char *utf8 = n.UTF8String;
        const char *tmp = utf8 ? strstr(utf8, ".tmp") : NULL;
        if (tmp) {
            const char *p = tmp + 4;
            char *end = NULL;
            errno = 0;
            long pid = strtol(p, &end, 10);
            // Skip active writers' temps (and any unparseable .tmp names); only remove abandoned temps from dead processes.
            if (errno != 0 || end == p || *end != '-' || pid <= 0 || pid > INT_MAX || kill((pid_t)pid, 0) == 0 || errno != ESRCH) continue;
        }
        NSString *path = [dir stringByAppendingPathComponent:n];
        if (tmp) {
            [fm removeItemAtPath:path error:nil];
            continue;
        }
        NSDictionary *a = [fm attributesOfItemAtPath:path error:nil];
        if (a.fileModificationDate) [others addObject:@[a.fileModificationDate, @(a.fileSize), path]];
    }
    [others sortUsingComparator:^NSComparisonResult(NSArray *a, NSArray *b) { return [b[0] compare:a[0]]; }];
    uint64_t kept = 0;
    for (NSArray *o in others) {
        kept += [o[1] unsignedLongLongValue];
        if (kept > ZR_MTL_ARCHIVE_OTHERS_MAX || -[o[0] timeIntervalSinceNow] > ZR_MTL_ARCHIVE_KEEP_S) [fm removeItemAtPath:o[2] error:nil];
    }
}

#endif

// Metal reads an archive without checking it: one flipped byte can kill the process inside the driver. So a saved file ends with a tag and the
// SHA-256 of what is before it (Metal ignores what follows its own data), and only a file that is whole is given to Metal.
static const char archive_tag[8] = {'Z', 'R', 'S', 'U', 'M', '0', '0', '1'};
enum { ZR_ARCHIVE_TAIL = sizeof archive_tag + CC_SHA256_DIGEST_LENGTH };

static bool archive_seal(NSString *path) {
    const char *p = path.fileSystemRepresentation;
    if (!p) return false;
    FILE *f = fopen(p, "rb");
    if (!f) return false;
    CC_SHA256_CTX ctx;
    CC_SHA256_Init(&ctx);
    uint8_t buf[16384];
    uint64_t total = 0;
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        CC_SHA256_Update(&ctx, buf, (CC_LONG)n);
        total += n;
    }
    bool read_err = ferror(f) != 0;
    fclose(f);
    if (read_err || total == 0) return false;
    uint8_t tail[ZR_ARCHIVE_TAIL];
    memcpy(tail, archive_tag, sizeof archive_tag);
    CC_SHA256_Final(tail + sizeof archive_tag, &ctx);
    FILE *af = fopen(p, "ab");
    if (!af) return false;
    bool ok = fwrite(tail, sizeof tail, 1, af) == 1;
    return fclose(af) == 0 && ok;
}

static bool archive_whole(NSString *path) {
    const char *p = path.fileSystemRepresentation;
    if (!p) return false;
    int fd = open(p, O_RDONLY);
    if (fd < 0) return false;
    struct stat st;
    if (fstat(fd, &st) != 0 || st.st_size <= ZR_ARCHIVE_TAIL || st.st_size > ZR_MTL_ARCHIVE_MAX) {
        close(fd);
        return false;
    }
    size_t len = (size_t)st.st_size;
    void *map = mmap(NULL, len, PROT_READ, MAP_PRIVATE, fd, 0);
    close(fd);
    if (map == MAP_FAILED) return false;
    const uint8_t *bytes = (const uint8_t *)map;
    size_t rem = len - ZR_ARCHIVE_TAIL;
    uint8_t sum[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(bytes, (CC_LONG)rem, sum);
    const uint8_t *tail = bytes + rem;
    bool ok = memcmp(tail, archive_tag, sizeof archive_tag) == 0 && memcmp(tail + sizeof archive_tag, sum, sizeof sum) == 0;
    munmap(map, len);
    return ok;
}

// Opens the archive of this device/shader/OS: loads the file when there is one, else (or when it is unreadable, too large, or from a mismatched
// Metal) starts an empty archive that is written once the pipelines are in it.
static void prep_open_archive(ZrPrep *p) {
#if TARGET_OS_SIMULATOR
    // iOS Simulator Metal aborts with MTLReportFailure in -[_MTLBinaryArchive legacySerializeToURL:options:error:]
    // (+[MTLLoader sliceIDForDevice:...]). Skip disk binary archive caching on Simulator; physical devices keep it.
    (void)p;
    return;
#else
    if (!p->cache_dir) return;
    NSFileManager *fm = [NSFileManager defaultManager];
    if (![fm createDirectoryAtPath:p->cache_dir withIntermediateDirectories:YES attributes:nil error:nil]) return; // no directory: no archive
    bool writable = access(p->cache_dir.fileSystemRepresentation, W_OK) == 0;
    NSString *name = [NSString stringWithFormat:@"pipelines-%@.bin", archive_key(p)];
    NSString *archivePath = [p->cache_dir stringByAppendingPathComponent:name];
    NSDictionary *attrs = [fm attributesOfItemAtPath:archivePath error:nil];
    bool exists = attrs != nil;
    if (!writable && !exists) return; // read-only directory with no existing archive: leave p->archive nil
    p->archive_writable = writable;
    p->archive_path = archivePath;
    MTLBinaryArchiveDescriptor *bd = [MTLBinaryArchiveDescriptor new];
    bool corrupt = false;
    if (exists) {
        uint64_t size = attrs.fileSize;
        if (!archive_whole(archivePath)) {
            corrupt = true;
        } else {
            bd.url = [NSURL fileURLWithPath:p->archive_path];
            p->archive_bytes = size;
        }
    }
    NSError *e = nil;
    if (!corrupt) p->archive = [p->device newBinaryArchiveWithDescriptor:bd error:&e];
    if (exists && !p->archive) corrupt = true;
    if (corrupt) {
        p->archive_bytes = 0;
        p->archive_outcome = ZR_MTL_ARCHIVE_CORRUPT;
        if (writable) {
            [fm removeItemAtPath:p->archive_path error:nil];
            bd.url = nil;
            p->archive = [p->device newBinaryArchiveWithDescriptor:bd error:nil];
        } else {
            // Read-only directory: never delete the file or allocate a writable archive.
            p->archive = nil;
        }
    }
    p->archive_loaded = p->archive && exists && !corrupt;
#endif
}

enum { ZR_MTL_ARCHIVE_PARK_MS = 80 };
static bool prep_closed(ZrPrep *p);

// The caller holds `lock`. A parked archive is opened again from its file (or, when the file is gone and the directory writable, started
// empty), so the build that needs it can look up and add as before.
static void prep_unpark_locked(ZrPrep *p) {
    if (!p->archive_parked) return;
    p->archive_parked = false;
    if (!p->archive_path) {
        prep_open_archive(p);
        if (p->archive_path) {
            p->msl_ptr = NULL;
            p->msl_len = 0;
            p->lib_ptr = NULL;
            p->lib_len = 0;
        }
        return;
    }
    MTLBinaryArchiveDescriptor *bd = [MTLBinaryArchiveDescriptor new];
    bool exists = archive_whole(p->archive_path);
    if (exists) bd.url = [NSURL fileURLWithPath:p->archive_path];
    p->archive = [p->device newBinaryArchiveWithDescriptor:bd error:nil];
    if (!p->archive && exists && p->archive_writable) {
        bd.url = nil;
        p->archive = [p->device newBinaryArchiveWithDescriptor:bd error:nil];
        exists = false;
    }
    p->archive_loaded = p->archive && exists;
}

static void prep_save(ZrPrep *p);

// On the save queue: saves the archive, then parks it unless a build used it since `gen` (any generation when `gen` is 0). Parked only when
// the file holds the archive: unsaved pipelines (an add the save could not write) keep it in memory.
static void prep_park_now(ZrPrep *p, uint32_t gen) {
    prep_save(p);
    [p->lock lock];
    if ((gen == 0 || p->park_gen == gen) && p->archive && p->archive_path && !p->archive_dirty) {
        p->archive = nil;
        p->archive_loaded = false;
        p->archive_parked = true;
    }
    [p->lock unlock];
}

// The caller holds `lock`: records a use of the archive and parks it once ZR_MTL_ARCHIVE_PARK_MS pass without another one (saving it first
// when it holds pipelines the file does not). Still runs when `closed` is true: MetalDevice.init releases its prep before returning while
// the context keeps adding variants and custom effects to the archive; prep_save is atomic and skips work when `!archive_dirty`.
static void prep_park_later_locked(ZrPrep *p) {
    if (!p->archive || !p->archive_path) return;
    uint32_t gen = ++p->park_gen;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, (int64_t)ZR_MTL_ARCHIVE_PARK_MS * NSEC_PER_MSEC), p->save_queue, ^{
        [p->lock lock];
        bool idle = p->park_gen == gen && p->archive;
        [p->lock unlock];
        if (!idle) return;
        prep_park_now(p, gen);
    });
}

// Writes the archive when it holds pipelines the file does not (temporary file, then rename: a reader never sees half a file). A file over
// the cap is deleted instead of kept.
static void prep_save(ZrPrep *p) {
    [p->lock lock];
    if (p->archive && p->archive_writable && p->archive_path && p->archive_dirty) {
        NSString *tmp = [p->archive_path stringByAppendingFormat:@".tmp%d-%p-%u", getpid(), (__bridge void *)p, atomic_fetch_add(&p->save_seq, 1u)];
        NSError *e = nil;
        NSFileManager *fm = [NSFileManager defaultManager];
        if ([p->archive serializeToURL:[NSURL fileURLWithPath:tmp] error:&e] && archive_seal(tmp)) {
            uint64_t size = [fm attributesOfItemAtPath:tmp error:nil].fileSize;
            if (size > 0 && size <= ZR_MTL_ARCHIVE_MAX && rename(tmp.fileSystemRepresentation, p->archive_path.fileSystemRepresentation) == 0) {
                p->archive_dirty = false;
            } else {
                [fm removeItemAtPath:tmp error:nil];
                if (size > ZR_MTL_ARCHIVE_MAX) p->archive_dirty = false; // too large to keep: not retried every frame
            }
        } else {
            [fm removeItemAtPath:tmp error:nil];
        }
    }
    [p->lock unlock];
}

static void prep_finish(ZrPrep *p, int status, NSString *message) {
    p->status = status;
    p->message = message;
    p->ready_ns = prep_now() - p->t0;
    atomic_store_explicit(&p->state, status == ZR_MTL_OK ? ZR_MTL_PREP_READY : ZR_MTL_PREP_FAILED, memory_order_release);
    if (status == ZR_MTL_OK) {
        p->lib_data = nil;
        p->embed_blob_ptr = NULL;
        p->embed_blob_len = 0;
        p->src = nil;
        // Keep static msl_ptr/lib_ptr until prep_unpark_locked resolves archive_path when archive open was deferred.
        if (!(p->archive_parked && !p->archive_path)) {
            p->lib_ptr = NULL;
            p->lib_len = 0;
            p->msl_ptr = NULL;
            p->msl_len = 0;
        }
#if !TARGET_OS_SIMULATOR
        NSString *prune_dir = (p->archive_writable && p->cache_dir) ? p->cache_dir : nil;
        NSString *prune_keep = (prune_dir && p->archive_path) ? p->archive_path.lastPathComponent : nil;
        dispatch_async(p->save_queue, ^{
            prep_save(p);
            if (prune_dir && prune_keep && !prep_closed(p)) prune_cache(prune_dir, prune_keep);
        });
#endif
        [p->lock lock];
        prep_park_later_locked(p);
        [p->lock unlock];
    }
    // The callback runs before the group is left: a release that waited for the group knows `done_user` is no longer used.
    if (p->done_fn) p->done_fn(p->done_user);
    dispatch_group_leave(p->group);
}

static MTLRenderPipelineColorAttachmentDescriptor *prep_blend(MTLRenderPipelineDescriptor *d) {
    MTLRenderPipelineColorAttachmentDescriptor *ca = d.colorAttachments[0];
    ca.pixelFormat = MTLPixelFormatBGRA8Unorm;
    ca.blendingEnabled = YES; // premultiplied source over destination
    ca.sourceRGBBlendFactor = MTLBlendFactorOne;
    ca.sourceAlphaBlendFactor = MTLBlendFactorOne;
    ca.destinationRGBBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    ca.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
    return ca;
}

static bool prep_closed(ZrPrep *p) {
    return atomic_load_explicit(&p->closed, memory_order_acquire);
}

static bool prep_retry_source(ZrPrep *p);

static void prep_after_pipeline(ZrPrep *p, uint64_t t_pipe) {
    if (prep_closed(p)) {
        prep_finish(p, ZR_MTL_COMPILE, @"released while compiling");
        return;
    }
    if (![p->library.functionNames containsObject:@"halve"]) {
        if (!prep_retry_source(p)) prep_finish(p, ZR_MTL_COMPILE, @"MSL has no halve function");
        return;
    }
    p->pipeline_ns = prep_now() - t_pipe;
    prep_finish(p, ZR_MTL_OK, nil);
}

// Builds the `halve` compute pipeline on first use (downscaled image mipmaps), checking the binary archive first.
static id<MTLComputePipelineState> ensure_halve(ZrMtl *g) {
    if (g->halve) return g->halve;
    [g->pipe_lock lock];
    id<MTLComputePipelineState> st = g->halve;
    [g->pipe_lock unlock];
    if (st) return st;
    id<MTLFunction> hf = [g->library newFunctionWithName:@"halve"];
    if (!hf) return nil;
    MTLComputePipelineDescriptor *cd = [MTLComputePipelineDescriptor new];
    cd.computeFunction = hf;
    NSError *e = nil;
    ZrPrep *pr = g->prep;
    if (pr) {
        [pr->lock lock];
        prep_unpark_locked(pr);
        if (pr->archive) {
            cd.binaryArchives = @[pr->archive];
            if (pr->archive_loaded)
                st = [g->device newComputePipelineStateWithDescriptor:cd options:MTLPipelineOptionFailOnBinaryArchiveMiss reflection:nil error:&e];
            if (!st) {
                cd.binaryArchives = nil;
                st = [g->device newComputePipelineStateWithDescriptor:cd options:MTLPipelineOptionNone reflection:nil error:&e];
                if (st && pr->archive_writable && [pr->archive addComputePipelineFunctionsWithDescriptor:cd error:nil]) pr->archive_dirty = true;
            }
            prep_park_later_locked(pr);
            [pr->lock unlock];
        } else {
            [pr->lock unlock];
            st = [g->device newComputePipelineStateWithDescriptor:cd options:MTLPipelineOptionNone reflection:nil error:&e];
        }
    } else {
        st = [g->device newComputePipelineStateWithDescriptor:cd options:MTLPipelineOptionNone reflection:nil error:&e];
    }
    if (!st) return nil;
    [g->pipe_lock lock];
    if (!g->halve) g->halve = st;
    st = g->halve;
    [g->pipe_lock unlock];
    return st;
}

static void prep_general_done(ZrPrep *p, MTLRenderPipelineDescriptor *d, id<MTLRenderPipelineState> st, NSError *e, uint64_t t_pipe, bool tried_hit) {
    if (st) {
        d.binaryArchives = nil;
        p->pipeline_simple = st;
        if (tried_hit) { // found in the archive (only a lookup under FailOnBinaryArchiveMiss reaches here with tried_hit)
            p->archive_outcome = ZR_MTL_ARCHIVE_HIT;
        } else if (p->archive) {
            if (p->archive_outcome != ZR_MTL_ARCHIVE_CORRUPT) p->archive_outcome = ZR_MTL_ARCHIVE_MISS;
            if (p->archive_writable) {
                MTLRenderPipelineDescriptor *addDesc = [d copy];
                addDesc.binaryArchives = nil;
                dispatch_async(p->save_queue, ^{
                    [p->lock lock];
                    if ([p->archive addRenderPipelineFunctionsWithDescriptor:addDesc error:nil]) p->archive_dirty = true;
                    [p->lock unlock];
                });
            }
        }
        prep_after_pipeline(p, t_pipe);
        return;
    }
    if (tried_hit && !prep_closed(p)) { // the archive lacks it (an older file, other GPU stepping): compile, and write the file again
        d.binaryArchives = nil;
        [p->device newRenderPipelineStateWithDescriptor:d options:MTLPipelineOptionNone
                                      completionHandler:^(id<MTLRenderPipelineState> s2, MTLRenderPipelineReflection *r, NSError *e2) {
            (void)r;
            prep_general_done(p, d, s2, e2, t_pipe, false);
        }];
        return;
    }
    if (!prep_retry_source(p)) prep_finish(p, ZR_MTL_COMPILE, e ? e.localizedDescription : @"pipeline creation failed");
}

static void prep_after_library(ZrPrep *p, id<MTLLibrary> lib) {
    if (prep_closed(p)) {
        prep_finish(p, ZR_MTL_COMPILE, @"released while compiling");
        return;
    }
    uint64_t t_pipe = prep_now(); // from here: the functions (the general fragment function is specialized) and the pipelines
    NSError *e = nil;
    p->library = lib;
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = [lib newFunctionWithName:@"vs"];
    d.fragmentFunction = ps_function(lib, ZR_PS_SIMPLE, &e);
    if (!d.vertexFunction || !d.fragmentFunction) {
        if (!prep_retry_source(p)) prep_finish(p, ZR_MTL_COMPILE, @"MSL has no vs/ps function");
        return;
    }
    prep_blend(d);
    p->pipeline_desc = d;
    // Keep the template descriptor free of binaryArchives so parking p->archive actually releases the MTLBinaryArchive.
    MTLRenderPipelineDescriptor *lookup = [d copy];
    if (p->archive) lookup.binaryArchives = @[p->archive];
    if (p->archive_loaded) {
        // The lookup is the synchronous call, never the one with a completion handler: on a miss Metal's compiler answers with a reply it has
        // not filled in, and the driver retains a stray pointer from it when it passes the reply on to a handler (macOS 27, AGX: with
        // several misses in one process it dies nearly every time, and never here). This is a background thread already.
        id<MTLRenderPipelineState> found = [p->device newRenderPipelineStateWithDescriptor:lookup options:MTLPipelineOptionFailOnBinaryArchiveMiss
                                                                               reflection:nil error:&e];
        prep_general_done(p, lookup, found, e, t_pipe, true);
        return;
    }
    [p->device newRenderPipelineStateWithDescriptor:lookup options:MTLPipelineOptionNone
                                  completionHandler:^(id<MTLRenderPipelineState> st, MTLRenderPipelineReflection *r, NSError *err) {
        (void)r;
        prep_general_done(p, lookup, st, err, t_pipe, false);
    }];
}

// The prebuilt library, when there is one and Metal takes it: loaded synchronously (no compile, a few milliseconds), and kept only if it has
// the functions the pipelines are made of. Otherwise the origin becomes LOAD_FAILED and nil is returned: the caller compiles the MSL.
static id<MTLLibrary> prep_load_prebuilt(ZrPrep *p) {
    dispatch_data_t data = nil;
    if (p->lib_ptr && p->lib_len > 0) {
        // Zero-copy over static .rodata embedded metallib; empty destructor block avoids dispatch_data copying.
        data = dispatch_data_create(p->lib_ptr, p->lib_len, nil, ^{});
    } else if (p->lib_data) {
        NSData *bytes = p->lib_data;
        // No copy: the block keeps the NSData (not the prep, which would make a cycle through the library) until Metal lets the data go.
        data = dispatch_data_create(bytes.bytes, bytes.length, nil, ^{
            (void)bytes;
        });
    } else {
        return nil;
    }
    NSError *e = nil;
    id<MTLLibrary> lib = [p->device newLibraryWithData:data error:&e];
    if (lib) {
        NSArray<NSString *> *names = lib.functionNames;
        for (NSString *need in @[ @"vs", @"ps", @"halve" ]) {
            if (![names containsObject:need]) {
                lib = nil;
                break;
            }
        }
    }
    if (!lib) {
        p->library_origin = ZR_MTL_LIBRARY_LOAD_FAILED;
        p->lib_data = nil;
        p->lib_ptr = NULL;
        p->lib_len = 0;
    }
    return lib;
}

// Compiles `src` on Metal's queue and goes on with its library. `library_ns` adds the compile (after a refused or failed prebuilt library it
// already holds that library's load).
static void prep_compile_source(ZrPrep *p) {
    if (!p->src && p->msl_ptr && p->msl_len > 0) {
        p->src = [[NSString alloc] initWithBytes:p->msl_ptr length:p->msl_len encoding:NSUTF8StringEncoding];
    }
    if (!p->src) {
        prep_finish(p, ZR_MTL_COMPILE, @"MSL source is not UTF-8");
        return;
    }
    uint64_t t_lib = prep_now();
    [p->device newLibraryWithSource:p->src options:nil completionHandler:^(id<MTLLibrary> lib, NSError *e) {
        @autoreleasepool {
            p->library_ns += prep_now() - t_lib;
            if (!lib) prep_finish(p, ZR_MTL_COMPILE, e ? e.localizedDescription : @"MSL compile failed");
            else prep_after_library(p, lib);
        }
    }];
}

// A pipeline step failed (a function did not specialize, a pipeline was refused) with the prebuilt library Metal had loaded: once, drop that
// library and everything made of it, and start again from the MSL compile. The origin becomes LOAD_FAILED, the one reported fallback
// (`Prep.reportLibrary`), and the archive is the source library's file (archive_key without the metallib). Returns false when there is
// nothing to retry (the library is already the source compile's, or the prep was released): the caller then fails the prep.
static bool prep_retry_source(ZrPrep *p) {
    if (p->library_origin != ZR_MTL_LIBRARY_PREBUILT || prep_closed(p)) return false;
    // Drain any in-flight archive add dispatched by prep_general_done before clearing prebuilt archive state.
    if (p->save_queue) dispatch_sync(p->save_queue, ^{});
    p->library_origin = ZR_MTL_LIBRARY_LOAD_FAILED;
    p->lib_data = nil;
    p->lib_ptr = NULL;
    p->lib_len = 0;
    p->library = nil;
    p->pipeline_desc = nil;
    p->pipeline_simple = nil;
    p->halve = nil;
    // No save has run (only a ready prep saves), so the prebuilt archive is dropped unwritten; the source one is opened as at a start.
    p->archive = nil;
    p->archive_path = nil;
    p->archive_writable = false;
    p->archive_loaded = false;
    p->archive_dirty = false;
    p->archive_parked = false;
    p->defer_archive = false;
    p->archive_bytes = 0;
    p->archive_outcome = ZR_MTL_ARCHIVE_NONE;
    prep_open_archive(p);
    prep_compile_source(p);
    return true;
}

static ZrPrep *prep_make(const char *msl, size_t len, const uint8_t *lib, size_t lib_len, uint32_t lib_state, const char *cache_dir,
                         void (*done)(void *), void *user, bool held) {
    ZrPrep *p = [ZrPrep new];
    p->hold = held ? dispatch_semaphore_create(0) : nil;
    p->t0 = prep_now();
    p->lock = [NSLock new];
    p->group = dispatch_group_create();
    p->save_queue = dispatch_queue_create("zrowui.pipelines.save", DISPATCH_QUEUE_SERIAL);
    p->src = [[NSString alloc] initWithBytes:msl length:len encoding:NSUTF8StringEncoding];
    p->lib_data = lib ? [[NSData alloc] initWithBytes:lib length:lib_len] : nil; // prep_args_ok: a lib comes with PREBUILT and only with it
    p->library_origin = lib_state;
    p->cache_dir = cache_dir && *cache_dir ? [NSString stringWithUTF8String:cache_dir] : nil;
    p->done_fn = done;
    p->done_user = user;
    p->device = MTLCreateSystemDefaultDevice();
    dispatch_group_enter(p->group);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        if (p->hold) dispatch_semaphore_wait(p->hold, DISPATCH_TIME_FOREVER);
        @autoreleasepool {
            if (!p->device) {
                prep_finish(p, ZR_MTL_NO_DEVICE, @"no Metal device");
                return;
            }
            if (!p->src) {
                prep_finish(p, ZR_MTL_COMPILE, @"MSL source is not UTF-8");
                return;
            }
            if (prep_closed(p)) {
                prep_finish(p, ZR_MTL_COMPILE, @"released while compiling");
                return;
            }
            uint64_t t_lib = prep_now();
            // The prebuilt library first: its origin (PREBUILT, or LOAD_FAILED when Metal refuses it) picks the archive file.
            id<MTLLibrary> prebuilt = prep_load_prebuilt(p);
            p->library_ns = prep_now() - t_lib;
            prep_open_archive(p);
            if (prebuilt) prep_after_library(p, prebuilt);
            else prep_compile_source(p);
        }
    });
    return p;
}

// A library comes with ZR_MTL_LIBRARY_PREBUILT and that state only with one; LOAD_FAILED is this shim's to decide, never the caller's.
static bool prep_args_ok(const char *msl, const uint8_t *lib, size_t lib_len, uint32_t lib_state) {
    if (!msl) return false;
    if (lib_state == ZR_MTL_LIBRARY_PREBUILT) return lib && lib_len > 0;
    if (lib || lib_len) return false;
    return lib_state == ZR_MTL_LIBRARY_SOURCE || lib_state == ZR_MTL_LIBRARY_CORRUPT || lib_state == ZR_MTL_LIBRARY_STALE;
}

int zr_mtl_prepare(const char *msl, size_t msl_len, const uint8_t *lib, size_t lib_len, uint32_t lib_state, const char *cache_dir,
                   void (*done)(void *), void *user, zr_mtl_prep **out) {
    if (!out) return ZR_MTL_INVALID;
    *out = NULL;
    if (!prep_args_ok(msl, lib, lib_len, lib_state)) return ZR_MTL_INVALID;
    *out = (zr_mtl_prep *)CFBridgingRetain(prep_make(msl, msl_len, lib, lib_len, lib_state, cache_dir, done, user, false));
    return ZR_MTL_OK;
}

static uint32_t prep_read_u32_le(const uint8_t *b, size_t off) {
    return (uint32_t)b[off]
        | ((uint32_t)b[off + 1] << 8)
        | ((uint32_t)b[off + 2] << 16)
        | ((uint32_t)b[off + 3] << 24);
}

static uint64_t prep_read_u64_le(const uint8_t *b, size_t off) {
    return (uint64_t)prep_read_u32_le(b, off) | ((uint64_t)prep_read_u32_le(b, off + 4) << 32);
}

// Matches pkg/gpu_metal/metallib.blood ZRMTLLB\0 56-byte container format.
static uint32_t check_embedded_metallib(const uint8_t *blob, size_t blen,
                                        const uint8_t *msl, size_t msl_len,
                                        const uint8_t **out_ptr, size_t *out_len) {
    *out_ptr = NULL;
    *out_len = 0;
    if (!blob || blen == 0) return ZR_MTL_LIBRARY_SOURCE;
    enum { HDR = 56, MAX_LEN = 16u << 20 };
    if (blen < HDR) return ZR_MTL_LIBRARY_CORRUPT;
    if (memcmp(blob, "ZRMTLLB\0", 8) != 0) return ZR_MTL_LIBRARY_CORRUPT;
    if (prep_read_u32_le(blob, 8) != 1u) return ZR_MTL_LIBRARY_CORRUPT;
    if (prep_read_u32_le(blob, 12) != 0u) return ZR_MTL_LIBRARY_CORRUPT;
    uint64_t lib_len = prep_read_u64_le(blob, 48);
    if (lib_len < 4u || lib_len > MAX_LEN || lib_len != (uint64_t)(blen - HDR)) return ZR_MTL_LIBRARY_CORRUPT;
    if (memcmp(blob + HDR, "MTLB", 4) != 0) return ZR_MTL_LIBRARY_CORRUPT;
    uint8_t digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(msl, (CC_LONG)msl_len, digest);
    if (memcmp(blob + 16, digest, CC_SHA256_DIGEST_LENGTH) != 0) return ZR_MTL_LIBRARY_STALE;
    *out_ptr = blob + HDR;
    *out_len = (size_t)lib_len;
    return ZR_MTL_LIBRARY_PREBUILT;
}

static ZrPrep *prep_make_embedded(const char *cache_dir, bool held, bool defer_archive) {
    ZrPrep *p = [ZrPrep new];
    p->hold = held ? dispatch_semaphore_create(0) : nil;
    p->t0 = prep_now();
    p->lock = [NSLock new];
    p->group = dispatch_group_create();
    p->dev_group = dispatch_group_create();
    p->save_queue = dispatch_queue_create("zrowui.pipelines.save", DISPATCH_QUEUE_SERIAL);
    p->msl_ptr = (const uint8_t *)(uintptr_t)zr_mtl_shader_msl_ptr();
    p->msl_len = (size_t)zr_mtl_shader_msl_len();
    p->embed_blob_ptr = (const uint8_t *)(uintptr_t)zr_mtl_shader_metallib_ptr();
    p->embed_blob_len = (size_t)zr_mtl_shader_metallib_len();
    p->library_origin = ZR_MTL_LIBRARY_SOURCE;
    p->defer_archive = defer_archive;
    p->cache_dir = cache_dir && *cache_dir ? [NSString stringWithUTF8String:cache_dir] : nil;
    dispatch_group_enter(p->group);
    dispatch_group_enter(p->dev_group);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INTERACTIVE, 0), ^{
        @autoreleasepool {
            p->device = MTLCreateSystemDefaultDevice();
        }
        dispatch_group_leave(p->dev_group);
        if (p->hold) dispatch_semaphore_wait(p->hold, DISPATCH_TIME_FOREVER);
        @autoreleasepool {
            if (!p->device) {
                prep_finish(p, ZR_MTL_NO_DEVICE, @"no Metal device");
                return;
            }
            if (!p->msl_ptr || p->msl_len == 0) {
                prep_finish(p, ZR_MTL_COMPILE, @"embedded MSL source is empty");
                return;
            }
            if (prep_closed(p)) {
                prep_finish(p, ZR_MTL_COMPILE, @"released while compiling");
                return;
            }
            uint64_t t_lib = prep_now();
            const uint8_t *lib_p = NULL;
            size_t lib_n = 0;
            p->library_origin = check_embedded_metallib(p->embed_blob_ptr, p->embed_blob_len,
                                                        p->msl_ptr, p->msl_len, &lib_p, &lib_n);
            p->lib_ptr = lib_p;
            p->lib_len = lib_n;
            id<MTLLibrary> prebuilt = prep_load_prebuilt(p);
            p->library_ns = prep_now() - t_lib;
            if (prebuilt && p->defer_archive) {
                p->archive_parked = (p->cache_dir != nil);
            } else {
                p->defer_archive = false;
                prep_open_archive(p);
            }
            if (prebuilt) prep_after_library(p, prebuilt);
            else prep_compile_source(p);
        }
    });
    return p;
}

int zr_mtl_prepare_embedded(const char *cache_dir, int held, int defer_archive, zr_mtl_prep **out) {
    if (!out) return ZR_MTL_INVALID;
    *out = NULL;
    *out = (zr_mtl_prep *)CFBridgingRetain(prep_make_embedded(cache_dir, held != 0, defer_archive != 0));
    return ZR_MTL_OK;
}

int zr_mtl_prepare_held(const char *msl, size_t msl_len, const uint8_t *lib, size_t lib_len, uint32_t lib_state, const char *cache_dir,
                        void (*done)(void *), void *user, zr_mtl_prep **out) {
    if (!out) return ZR_MTL_INVALID;
    *out = NULL;
    if (!prep_args_ok(msl, lib, lib_len, lib_state)) return ZR_MTL_INVALID;
    *out = (zr_mtl_prep *)CFBridgingRetain(prep_make(msl, msl_len, lib, lib_len, lib_state, cache_dir, done, user, true));
    return ZR_MTL_OK;
}

size_t zr_mtl_prep_function_names(zr_mtl_prep *prep, char *out, size_t cap) {
    ZrPrep *p = (__bridge ZrPrep *)prep;
    if (!p || !out || atomic_load_explicit(&p->state, memory_order_acquire) != ZR_MTL_PREP_READY) return 0;
    size_t n = 0;
    @autoreleasepool {
        for (NSString *name in [p->library.functionNames sortedArrayUsingSelector:@selector(compare:)]) {
            const char *u = name.UTF8String;
            size_t len = strlen(u);
            if (n + len + 1 > cap) break;
            memcpy(out + n, u, len);
            out[n + len] = '\n';
            n += len + 1;
        }
    }
    return n;
}

void zr_mtl_prep_unhold(zr_mtl_prep *prep) {
    ZrPrep *p = (__bridge ZrPrep *)prep;
    if (!p || !p->hold) return;
    bool expected = false;
    if (atomic_compare_exchange_strong(&p->unheld, &expected, true)) dispatch_semaphore_signal(p->hold);
}

int zr_mtl_prep_wait(zr_mtl_prep *prep, uint32_t timeout_ms) {
    ZrPrep *p = (__bridge ZrPrep *)prep;
    if (!p) return ZR_MTL_PREP_FAILED;
    if (atomic_load_explicit(&p->state, memory_order_acquire) == ZR_MTL_PREP_PENDING)
        (void)dispatch_group_wait(p->group, dispatch_time(DISPATCH_TIME_NOW, (int64_t)timeout_ms * NSEC_PER_MSEC));
    return atomic_load_explicit(&p->state, memory_order_acquire);
}

void *zr_mtl_prep_device(zr_mtl_prep *prep) {
    ZrPrep *p = (__bridge ZrPrep *)prep;
    if (!p) return NULL;
    if (p->dev_group) (void)dispatch_group_wait(p->dev_group, DISPATCH_TIME_FOREVER);
    return (__bridge void *)p->device;
}

void zr_mtl_prep_info_get(zr_mtl_prep *prep, zr_mtl_prep_info *info, char *err, size_t err_cap) {
    ZrPrep *p = (__bridge ZrPrep *)prep;
    if (!p || !info) return;
    int s = atomic_load_explicit(&p->state, memory_order_acquire);
    memset(info, 0, sizeof *info);
    info->state = (uint32_t)s;
    if (s == ZR_MTL_PREP_PENDING) return;
    info->status = p->status;
    info->archive = p->archive_outcome;
    info->library = p->library_origin;
    info->library_ns = p->library_ns;
    info->pipeline_ns = p->pipeline_ns;
    info->ready_ns = p->ready_ns;
    info->archive_bytes = p->archive_bytes;
    if (s == ZR_MTL_PREP_FAILED && err && err_cap) set_err(err, err_cap, p->message);
}

void zr_mtl_prep_flush(zr_mtl_prep *prep) {
    ZrPrep *p = (__bridge ZrPrep *)prep;
    if (!p) return;
    (void)zr_mtl_prep_wait(prep, 120000);
    dispatch_sync(p->save_queue, ^{ prep_save(p); });
}

#ifdef ZR_TEST_HOOKS
// Tests: parks the archive now (saved first), as ZR_MTL_ARCHIVE_PARK_MS without a build would. 1 when it is parked afterwards.
int zr_mtl_test_prep_park(zr_mtl_prep *prep) {
    ZrPrep *p = (__bridge ZrPrep *)prep;
    if (!p) return 0;
    dispatch_sync(p->save_queue, ^{ prep_park_now(p, 0); });
    return zr_mtl_test_prep_parked(prep);
}

int zr_mtl_test_prep_parked(zr_mtl_prep *prep) {
    ZrPrep *p = (__bridge ZrPrep *)prep;
    if (!p) return 0;
    [p->lock lock];
    int parked = p->archive_parked ? 1 : 0;
    [p->lock unlock];
    return parked;
}
#endif

void zr_mtl_prep_release(zr_mtl_prep *prep) {
    if (!prep) return;
    ZrPrep *p = (ZrPrep *)CFBridgingRelease(prep);
    // No async work outlives its owner: stop the next stage, wait (bounded) for the one in flight to publish the state and run `done`,
    // then drain the archive writes. The blocks still hold their own references, so a straggler after a timeout touches live memory.
    atomic_store_explicit(&p->closed, true, memory_order_release);
    zr_mtl_prep_unhold((__bridge zr_mtl_prep *)p); // a held prep released before its start: the start sees `closed` and fails
    (void)dispatch_group_wait(p->group, dispatch_time(DISPATCH_TIME_NOW, (int64_t)120 * NSEC_PER_SEC));
    dispatch_sync(p->save_queue, ^{
    });
}

int zr_mtl_create(const char *msl, size_t msl_len, zr_mtl_prep *prep, uint32_t w, uint32_t h, uint32_t stride,
                  uint32_t max_instances, zr_mtl **out, char *err, size_t err_cap) {
    if (!out) return ZR_MTL_INVALID;
    *out = NULL;
    if ((!msl && !prep) || w == 0 || h == 0 || w > 16384 || h > 16384 || stride == 0 || max_instances == 0 ||
        (uint64_t)stride * max_instances > (1u << 30)) {
        set_err(err, err_cap, @"invalid size, stride or capacity");
        return ZR_MTL_INVALID;
    }
    @autoreleasepool {
        ZrMtl *c = [ZrMtl new];
        c->stride = stride; c->max_instances = max_instances;
        // The compiled library and pipelines come from a prep: the caller's (running in the background or done), else one made and waited for here.
        ZrPrep *p = (__bridge ZrPrep *)prep;
        if (!p) {
            p = prep_make(msl, msl_len, NULL, 0, ZR_MTL_LIBRARY_SOURCE, NULL, NULL, NULL, false);
            (void)zr_mtl_prep_wait((__bridge zr_mtl_prep *)p, 120000);
        }
        int ps = atomic_load_explicit(&p->state, memory_order_acquire);
        if (ps == ZR_MTL_PREP_PENDING) {
            set_err(err, err_cap, @"the shaders are still compiling");
            return ZR_MTL_BUSY;
        }
        if (ps == ZR_MTL_PREP_FAILED) {
            set_err(err, err_cap, p->message);
            return p->status;
        }
        c->prep = p;
        c->device = p->device;
        c->library = p->library;
        c->pipeline_desc = p->pipeline_desc;
        c->pipeline_simple = p->pipeline_simple;
        c->halve = p->halve;
        c->queue = [c->device newCommandQueue];
        c->pic_out = [NSMutableArray new];
        c->pic_jobs = [NSMutableArray new];
        c->pic_changes = [NSMutableArray new];
        c->pic_fresh = [NSMutableArray new];
        c->atlas_stage_pool = [NSMutableArray new];
        c->image_budget = ZR_MTL_IMAGE_BUDGET;
        c->image_idle = ZR_MTL_IMAGE_IDLE_FRAMES;
        c->image_frame_budget = ZR_MTL_IMAGE_FRAME_BUDGET;
        c->img_lock = [NSLock new];
        c->fx6a_done = [NSCondition new];
        c->drop_lock = [NSLock new];
        c->drop_keys = [NSMutableArray new];
        {
            MTLTextureDescriptor *ed = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatRGBA8Unorm width:1 height:1 mipmapped:NO];
            ed.usage = MTLTextureUsageShaderRead;
            c->image_empty = [c->device newTextureWithDescriptor:ed];
            if (c->image_empty) {
                const uint8_t zero[4] = {0, 0, 0, 0};
                [c->image_empty replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:zero bytesPerRow:4];
            }
        }
        {
            MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
            sd.minFilter = MTLSamplerMinMagFilterLinear;
            sd.magFilter = MTLSamplerMinMagFilterLinear;
            sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
            sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
            c->fx6a_sampler = [c->device newSamplerStateWithDescriptor:sd];
            MTLSamplerDescriptor *csd = [MTLSamplerDescriptor new];
            csd.minFilter = MTLSamplerMinMagFilterLinear;
            csd.magFilter = MTLSamplerMinMagFilterLinear;
            csd.sAddressMode = MTLSamplerAddressModeClampToZero;
            csd.tAddressMode = MTLSamplerAddressModeClampToZero;
            c->fx6a_copy_sampler = [c->device newSamplerStateWithDescriptor:csd];
        }
        c->pipe_lock = [NSLock new];
        c->pipe_queue = dispatch_queue_create("zrowui.pipelines", DISPATCH_QUEUE_SERIAL);
        c->cb_group = dispatch_group_create();
        for (int k = 0; k < 2; k++) {
            MTLTextureDescriptor *ad = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:k ? MTLPixelFormatRGBA8Unorm : MTLPixelFormatR8Unorm
                                                                                          width:1 height:1 mipmapped:NO];
            ad.usage = MTLTextureUsageShaderRead;
            c->atlas[k] = [c->device newTextureWithDescriptor:ad];
            if (c->atlas[k]) {
                uint8_t zero[4] = {0, 0, 0, 0};
                [c->atlas[k] replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:zero bytesPerRow:4];
            }
        }
        c->main = make_surface(c, w, h);
        const char *nd = getenv("ZROWUI_MAC_NO_DAMAGE");
        c->no_damage = (nd && nd[0] && strcmp(nd, "0") != 0);
        const char *gs = getenv("ZROWUI_GPU_STATS");
        if (gs && gs[0] && strcmp(gs, "0") != 0) {
            c->gpu_stats = true;
            c->gpu_stats_lock = OS_UNFAIR_LOCK_INIT;
            c->gpu_stats_file = (gs[0] == '/') ? fopen(gs, "a") : stderr;
            if (!c->gpu_stats_file) c->gpu_stats_file = stderr;
        }
        if (!c->queue || !c->main || !c->cb_group || !c->atlas[0] || !c->atlas[1] || !c->image_empty || !c->fx6a_sampler || !c->fx6a_copy_sampler) {
            set_err(err, err_cap, @"cannot create queue, target or instance buffer");
            return ZR_MTL_RESOURCE;
        }
        c->main->keep = c;
#if !TARGET_OS_IPHONE
        if (@available(macOS 10.13, *)) {
            uint64_t watched_id = c->device.registryID;
            __weak ZrMtl *weak_c = c;
            id<NSObject> obs = nil;
            NSArray<id<MTLDevice>> *devs = MTLCopyAllDevicesWithObserver(&obs, ^(id<MTLDevice> dev, MTLDeviceNotificationName name) {
                if (!dev || dev.registryID != watched_id) return;
                if ([name isEqualToString:MTLDeviceWasRemovedNotification] ||
                    [name isEqualToString:MTLDeviceRemovalRequestedNotification]) {
                    ZrMtl *strong = weak_c;
                    if (strong) atomic_store_explicit(&strong->device_lost, true, memory_order_release);
                }
            });
            (void)devs;
            c->device_observer = obs;
        }
#endif
        *out = (zr_mtl *)CFBridgingRetain(c);
        return ZR_MTL_OK;
    }
}

void *zr_mtl_device(zr_mtl *ctx) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    return c ? (__bridge void *)c->device : NULL;
}

zr_mtl_surface *zr_mtl_main_surface(zr_mtl *ctx) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    return c ? (zr_mtl_surface *)(__bridge void *)c->main : NULL;
}

int zr_mtl_surface_create(zr_mtl *ctx, uint32_t w, uint32_t h, zr_mtl_surface **out, char *err, size_t err_cap) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!out) return ZR_MTL_INVALID;
    *out = NULL;
    if (!c || w == 0 || h == 0 || w > 16384 || h > 16384) {
        set_err(err, err_cap, @"invalid surface size");
        return ZR_MTL_INVALID;
    }
    @autoreleasepool {
        ZrSurface *s = make_surface(c, w, h);
        if (!s) {
            set_err(err, err_cap, @"cannot create the surface's target or instance buffers");
            return ZR_MTL_RESOURCE;
        }
        s->keep = c;
        *out = (zr_mtl_surface *)CFBridgingRetain(s);
        return ZR_MTL_OK;
    }
}

// Takes every frame slot of the surface and gives them back: returns once none of its command buffers is in flight (bounded). 0 = idle.
static int wait_idle(ZrSurface *s, int64_t timeout_ns) {
    dispatch_time_t deadline = dispatch_time(DISPATCH_TIME_NOW, timeout_ns);
    int got = 0;
    for (; got < ZR_MTL_FRAMES; got++)
        if (dispatch_semaphore_wait(s->slots, deadline) != 0) break;
    for (int i = 0; i < got; i++) dispatch_semaphore_signal(s->slots);
    return got == ZR_MTL_FRAMES ? 0 : -1;
}

int zr_mtl_surface_wait_idle(zr_mtl_surface *surface, uint32_t timeout_ms) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    return s ? wait_idle(s, (int64_t)timeout_ms * NSEC_PER_MSEC) : ZR_MTL_INVALID;
}

void zr_mtl_surface_notify(zr_mtl_surface *surface, void (*fn)(void *), void *user) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s) return;
    @synchronized(s) {
        s->notify = fn;
        s->notify_user = user;
        atomic_store_explicit(&s->has_completion_sink, (s->notify || s->completed_sink) ? 1u : 0u, memory_order_release);
    }
}

void zr_mtl_surface_set_present_sink(zr_mtl_surface *surface, uint32_t *sink, uint64_t *seq, uint64_t *time_ns, uint32_t *timing, uint32_t *completed,
                                     uint32_t *invalid) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s) return;
    @synchronized(s) {
        s->present_sink = sink;
        s->present_seq_sink = seq;
        s->present_time_sink = time_ns;
        s->present_timing_sink = timing;
        s->completed_sink = completed;
        s->invalid_present_sink = invalid;
        atomic_store_explicit(&s->has_completion_sink, (s->notify || s->completed_sink) ? 1u : 0u, memory_order_release);
        uint32_t obs = (s->present_hook || s->present_sink || s->present_seq_sink || s->present_time_sink || s->present_timing_sink || s->invalid_present_sink) ? 1u : 0u;
        atomic_store_explicit(&s->has_present_observer, obs, memory_order_release);
    }
}

void zr_mtl_surface_set_present_hook(zr_mtl_surface *surface, zr_mtl_present_hook hook, void *user) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s) return;
    @synchronized(s) {
        s->present_hook = hook;
        s->present_hook_user = hook ? user : NULL;
        uint32_t obs = (s->present_hook || s->present_sink || s->present_seq_sink || s->present_time_sink || s->present_timing_sink || s->invalid_present_sink) ? 1u : 0u;
        atomic_store_explicit(&s->has_present_observer, obs, memory_order_release);
    }
}

void zr_mtl_surface_note_presented(zr_mtl_surface *surface, uint32_t seq, uint64_t ts, uint32_t timing) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (s) surface_presented(s, seq, ts, timing == ZR_MTL_TIMING_EXACT ? ZR_MTL_TIMING_EXACT : ZR_MTL_TIMING_ESTIMATED);
}

uint32_t zr_mtl_surface_present_timing(zr_mtl_surface *surface) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    return s ? atomic_load(&s->timing_last) : 0;
}

int zr_mtl_surface_bind(zr_mtl_surface *surface, void *layer, zr_mtl_commit_hook pre_commit, void *user) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s || !layer || s->bound) return ZR_MTL_INVALID;
    CAMetalLayer *l = (__bridge CAMetalLayer *)layer;
    if (!l.device) {
#if TARGET_OS_IPHONE
        id<MTLDevice> dev = s->c->device;
        if (NSThread.isMainThread) l.device = dev;
        else dispatch_sync(dispatch_get_main_queue(), ^{ if (!l.device) l.device = dev; });
#else
        l.device = s->c->device;
#endif
    }
    else if (l.device != s->c->device) return ZR_MTL_INVALID; // its drawables would be another device's textures
    s->bound = l;
    s->binds++;
    const char *path = getenv("ZROWUI_MAC_PRESENT");
    s->drawables_only = (path && strcmp(path, "drawable") == 0) || ![l.superlayer.delegate respondsToSelector:@selector(zrCanCompose)];
    atomic_store(&s->folded_at_ns, 0);
    s->pre_commit = pre_commit;
    s->pre_commit_user = pre_commit ? user : NULL;
    return ZR_MTL_OK;
}

uint64_t zr_mtl_surface_shown_state(zr_mtl_surface *surface) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s || !s->bound || atomic_load(&s->c->img_last_deferred)) return 0;
    return ((uint64_t)s->binds << 33) | ((uint64_t)(s->bound.pixelFormat == MTLPixelFormatRGBA16Float) << 32) | atomic_load(&s->gpu_errors);
}

void zr_mtl_surface_reset(zr_mtl_surface *surface) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s) return;
    @autoreleasepool {
        stop_composition(s);
        atomic_store(&s->folded_at_ns, 0);
        for (uint32_t i = 0; i < ZR_MTL_KEEP; i++) s->keep_valid[i] = false;
        s->keep_count = 0;
        if (wait_idle(s, 0) == 0) s->readback = nil;
        if (s->bound) {
#if !TARGET_OS_IPHONE
            // App-thread mutation of CAMetalLayer.presentsWithTransaction on iOS breaks D2D and can stall occluded unpark presentation.
            s->bound.presentsWithTransaction = YES;
#endif
            s->binds++;
        }
    }
}

int zr_mtl_device_lost(zr_mtl *ctx) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c) return 0;
    return atomic_load_explicit(&c->device_lost, memory_order_acquire) ? 1 : 0;
}

int zr_mtl_surface_unbind(zr_mtl_surface *surface) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s || !s->bound) return 0;
    stop_composition(s);
    zr_mtl_surface_gate(surface, 0); // a held frame (tests) must be able to finish before the bounded wait below
    int idle;
    @autoreleasepool {
        idle = wait_idle(s, 2 * (int64_t)NSEC_PER_SEC); // bounded, like zr_mtl_surface_destroy
        if (idle == 0) s->readback = nil;
        s->pre_commit = NULL;
        s->pre_commit_user = NULL;
        s->bound = nil;
    }
    return idle;
}

#ifdef ZR_TEST_HOOKS
void *zr_mtl_test_surface_bound(zr_mtl_surface *surface) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    return s ? (__bridge void *)s->bound : NULL;
}

void zr_mtl_test_fail_commit(zr_mtl_surface *surface) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (s) s->fail_commit = true;
}

void *zr_mtl_test_layer_foreign(uint32_t w, uint32_t h) {
    @autoreleasepool {
        CAMetalLayer *l = [CAMetalLayer layer];
        l.device = nil;
        l.pixelFormat = MTLPixelFormatBGRA8Unorm;
        l.drawableSize = CGSizeMake(w, h);
        return (void *)CFBridgingRetain(l);
    }
}

@interface ZrWeakProbe : NSObject {
@public
    __weak id target;
}
@end
@implementation ZrWeakProbe
@end

void *zr_mtl_test_weak_new(void *object) {
    ZrWeakProbe *p = [ZrWeakProbe new];
    p->target = (__bridge id)object;
    return (void *)CFBridgingRetain(p);
}

int zr_mtl_test_weak_alive(void *probe) {
    if (!probe) return 0;
    @autoreleasepool {
        [CATransaction flush];
        ZrWeakProbe *p = (__bridge ZrWeakProbe *)probe;
        return p->target != nil;
    }
}

void zr_mtl_test_weak_free(void *probe) {
    if (probe) CFRelease(probe);
}
#endif

int zr_mtl_surface_gate(zr_mtl_surface *surface, int armed) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s) return ZR_MTL_INVALID;
    if (armed) {
        if (s->gate) return ZR_MTL_INVALID;
        s->gate = [s->c->device newSharedEvent];
        return s->gate ? ZR_MTL_OK : ZR_MTL_RESOURCE;
    }
    if (s->gate) s->gate.signaledValue = 1;  // frames already encoded keep their own reference to the event
    s->gate = nil;
    return ZR_MTL_OK;
}

void zr_mtl_surface_destroy(zr_mtl_surface *surface) {
    zr_mtl_surface_set_present_sink(surface, NULL, NULL, NULL, NULL, NULL, NULL); // a presented handler that outlives the surface's owner must not reach the owner's memory
    zr_mtl_surface_set_present_hook(surface, NULL, NULL);
    zr_mtl_surface_notify(surface, NULL, NULL);
    zr_mtl_surface_gate(surface, 0);  // a held frame must be able to finish before the bounded wait below
    (void)zr_mtl_surface_unbind(surface); // a surface destroyed while bound lets go of its layer too (the window unbinds first)
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (s) @synchronized(s) { s->fx6a_ready = NULL; s->fx6a_ready_user = NULL; } // no idle callback reaches the owner once this returns
    if (!s || s->c->main == s) return; // the main surface goes with its context
    @autoreleasepool {
        (void)wait_idle(s, 2 * (int64_t)NSEC_PER_SEC); // bounded, like zr_mtl_destroy
        s = (ZrSurface *)CFBridgingRelease(surface);
        (void)s;
    }
}

int zr_mtl_resize_target(zr_mtl_surface *surface, uint32_t w, uint32_t h, char *err, size_t err_cap) {
    ZrSurface *c = (__bridge ZrSurface *)surface;
    if (!c || w == 0 || h == 0 || w > 16384 || h > 16384) {
        set_err(err, err_cap, @"invalid target size");
        return ZR_MTL_INVALID;
    }
    if (c->w == w && c->h == h && (c->target != nil || (w == 1 && h == 1))) return ZR_MTL_OK;
    @autoreleasepool {
        if (wait_idle(c, 2 * (int64_t)NSEC_PER_SEC) != 0) {
            set_err(err, err_cap, @"frames still in flight");
            return ZR_MTL_BUSY;
        }
        if (w == 1 && h == 1 && !c->target) {
            c->w = w;
            c->h = h;
            c->readback = nil;
            return ZR_MTL_OK;
        }
        id<MTLTexture> t = make_target(c->c, w, h);
        if (!t) {
            set_err(err, err_cap, @"cannot create the target texture");
            return ZR_MTL_RESOURCE;
        }
        c->target = t;
        c->readback = nil;
        c->w = w;
        c->h = h;
        return ZR_MTL_OK;
    }
}

static int new_atlas(ZrMtl *c, uint32_t which, uint32_t w, uint32_t h, char *err, size_t err_cap) {
    MTLTextureDescriptor *ad = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:which ? MTLPixelFormatRGBA8Unorm : MTLPixelFormatR8Unorm
                                                                                  width:w height:h mipmapped:NO];
    ad.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> t = [c->device newTextureWithDescriptor:ad];
    if (!t) {
        set_err(err, err_cap, @"cannot create atlas texture");
        return ZR_MTL_RESOURCE;
    }
    c->atlas[which] = t; // frames in flight, on any surface, keep the old texture alive (command buffers retain what they use)
    atomic_fetch_add(&c->atlas_gen, 1);
    return ZR_MTL_OK;
}

int zr_mtl_set_atlas(zr_mtl *ctx, uint32_t which, uint32_t w, uint32_t h, const uint8_t *pixels, size_t len,
                     char *err, size_t err_cap) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c || which > 1 || !pixels || w == 0 || h == 0 || w > 16384 || h > 16384 ||
        len != (size_t)w * h * (which ? 4 : 1)) {
        set_err(err, err_cap, @"invalid atlas arguments");
        return ZR_MTL_INVALID;
    }
    @autoreleasepool {
        // Always a new texture, never an in-place rewrite: frames in flight on any surface keep the old one.
        int rc = new_atlas(c, which, w, h, err, err_cap);
        if (rc != ZR_MTL_OK) return rc;
        id<MTLTexture> t = c->atlas[which];
        [t replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:0 withBytes:pixels bytesPerRow:(NSUInteger)w * (which ? 4 : 1)];
        return ZR_MTL_OK;
    }
}

// An atlas set (zr_mtl_atlas_set_*, metal_offscreen.h): a parked pair of atlas textures and whether it is the context's current pair.
@interface ZrAtlasSet : NSObject {
  @public
    id<MTLTexture> atlas[2];
    bool in;
}
@end
@implementation ZrAtlasSet
@end

static id<MTLTexture> empty_atlas(ZrMtl *c, uint32_t which) {
    MTLTextureDescriptor *ad = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:which ? MTLPixelFormatRGBA8Unorm : MTLPixelFormatR8Unorm
                                                                                  width:1 height:1 mipmapped:NO];
    ad.usage = MTLTextureUsageShaderRead;
    id<MTLTexture> t = [c->device newTextureWithDescriptor:ad];
    if (t) {
        const uint8_t zero[4] = {0, 0, 0, 0};
        [t replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:zero bytesPerRow:4];
    }
    return t;
}

int zr_mtl_atlas_set_create(zr_mtl *ctx, zr_mtl_atlas_set **out, char *err, size_t err_cap) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    if (!c || !out) {
        set_err(err, err_cap, @"invalid atlas set arguments");
        return ZR_MTL_INVALID;
    }
    *out = NULL;
    @autoreleasepool {
        ZrAtlasSet *set = [ZrAtlasSet new];
        for (uint32_t k = 0; k < 2; k++) {
            set->atlas[k] = empty_atlas(c, k);
            if (!set->atlas[k]) {
                set_err(err, err_cap, @"cannot create atlas texture");
                return ZR_MTL_RESOURCE;
            }
        }
        *out = (zr_mtl_atlas_set *)CFBridgingRetain(set);
        return ZR_MTL_OK;
    }
}

void zr_mtl_atlas_set_swap(zr_mtl *ctx, zr_mtl_atlas_set *set) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    ZrAtlasSet *s = (__bridge ZrAtlasSet *)set;
    if (!c || !s) return;
    for (int k = 0; k < 2; k++) {
        id<MTLTexture> t = c->atlas[k];
        c->atlas[k] = s->atlas[k];
        s->atlas[k] = t;
    }
    atomic_fetch_add(&c->atlas_gen, 1);
    s->in = !s->in;
}

void zr_mtl_atlas_set_destroy(zr_mtl *ctx, zr_mtl_atlas_set *set) {
    if (!set) return;
    @autoreleasepool {
        ZrAtlasSet *s = (__bridge ZrAtlasSet *)set;
        if (s->in) zr_mtl_atlas_set_swap(ctx, set);
        s = (ZrAtlasSet *)CFBridgingRelease(set); // the pair goes with it; command buffers in flight retain what they bound
        (void)s;
    }
}

// Copies a rectangle of the CPU atlas into the texture on the GPU timeline. The rows are staged in a shared buffer (row stride aligned
// to the texture's minimum linear alignment) and a blit encoder on the context's one queue copies them in. The texture is tracked, so
// Metal orders the copy after the command buffers already submitted (frames that sample these texels read the old values) and before
// the ones submitted after it. Committed here, not waited for.
static int blit_region(ZrMtl *c, id<MTLTexture> t, uint32_t full_w, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint8_t *pixels,
                       size_t bpp, char *err, size_t err_cap) {
    const NSUInteger align = [c->device minimumLinearTextureAlignmentForPixelFormat:t.pixelFormat];
    const NSUInteger row = ((NSUInteger)w * bpp + align - 1) / align * align;
    const NSUInteger bytes = row * h;
    id<MTLBuffer> stage = nil;
    os_unfair_lock_lock(&c->atlas_stage_lock);
    for (NSUInteger i = 0; i < c->atlas_stage_pool.count; i++) {
        id<MTLBuffer> cand = c->atlas_stage_pool[i];
        if (cand.length >= bytes && cand.length <= bytes * 4 + 16384) {
            stage = cand;
            [c->atlas_stage_pool removeObjectAtIndex:i];
            break;
        }
    }
    os_unfair_lock_unlock(&c->atlas_stage_lock);
    if (!stage) {
        stage = [c->device newBufferWithLength:bytes options:MTLResourceStorageModeShared];
    }
    if (!stage) {
        set_err(err, err_cap, @"cannot create atlas staging buffer");
        return ZR_MTL_RESOURCE;
    }
    uint8_t *dst = stage.contents;
    for (uint32_t r = 0; r < h; r++) memcpy(dst + (size_t)r * row, pixels + ((size_t)(y + r) * full_w + x) * bpp, (size_t)w * bpp);
    id<MTLCommandBuffer> cb = [c->queue commandBuffer];
    if (!cb) {
        set_err(err, err_cap, @"cannot create atlas upload command buffer");
        return ZR_MTL_RESOURCE;
    }
    id<MTLBlitCommandEncoder> blit = [cb blitCommandEncoder];
    if (!blit) {
        set_err(err, err_cap, @"cannot create atlas upload blit encoder");
        return ZR_MTL_RESOURCE;
    }
    [blit copyFromBuffer:stage sourceOffset:0 sourceBytesPerRow:row sourceBytesPerImage:bytes sourceSize:MTLSizeMake(w, h, 1)
               toTexture:t destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(x, y, 0)];
    [blit endEncoding];
    __weak ZrMtl *weak_c = c;
    atomic_fetch_add_explicit(&c->atlas_copies, 1, memory_order_release);
    [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
        (void)done;
        ZrMtl *live = weak_c;
        if (!live) return;
        atomic_fetch_sub_explicit(&live->atlas_copies, 1, memory_order_release);
        if (stage.length > (128u << 10)) return;
        os_unfair_lock_lock(&live->atlas_stage_lock);
        if (live->atlas_stage_pool.count < 2) [live->atlas_stage_pool addObject:stage];
        os_unfair_lock_unlock(&live->atlas_stage_lock);
    }];
    [cb commit];
    return ZR_MTL_OK;
}

int zr_mtl_update_atlas(zr_mtl *ctx, uint32_t which, uint32_t full_w, uint32_t full_h, uint32_t x, uint32_t y,
                        uint32_t w, uint32_t h, int replace, const uint8_t *pixels, size_t len, char *err, size_t err_cap) {
    ZrMtl *c = (__bridge ZrMtl *)ctx;
    const size_t bpp = which ? 4 : 1;
    if (!c || which > 1 || !pixels || full_w == 0 || full_h == 0 || full_w > 16384 || full_h > 16384 ||
        len != (size_t)full_w * full_h * bpp || (uint64_t)x + w > full_w || (uint64_t)y + h > full_h) {
        set_err(err, err_cap, @"invalid atlas arguments");
        return ZR_MTL_INVALID;
    }
    @autoreleasepool {
        id<MTLTexture> t = c->atlas[which];
        if (replace == 1 || !t || t.width != full_w || t.height != full_h) {
            // A new texture and a whole upload. A frame still reading the old one retains it.
            int rc = new_atlas(c, which, full_w, full_h, err, err_cap);
            if (rc != ZR_MTL_OK) return rc;
            [c->atlas[which] replaceRegion:MTLRegionMake2D(0, 0, full_w, full_h) mipmapLevel:0 withBytes:pixels
                               bytesPerRow:(NSUInteger)full_w * bpp];
            return ZR_MTL_OK;
        }
        if (w == 0 || h == 0) return ZR_MTL_OK;
        if (replace) atomic_fetch_add(&c->atlas_gen, 1);
        // With nothing under way on the GPU the rectangle is written in place: no staging buffer, no command buffer. An earlier copy
        // counts as well, not only a frame: it would lay its older rows over these (the frame after it may have been skipped).
        if (atomic_load_explicit(&c->async_inflight, memory_order_acquire) == 0 &&
            atomic_load_explicit(&c->atlas_copies, memory_order_acquire) == 0 &&
            t.storageMode == MTLStorageModeShared) {
            [t replaceRegion:MTLRegionMake2D(x, y, w, h)
                 mipmapLevel:0
                   withBytes:pixels + ((size_t)y * full_w + x) * bpp
                 bytesPerRow:(NSUInteger)full_w * bpp];
            return ZR_MTL_OK;
        }
        return blit_region(c, t, full_w, x, y, w, h, pixels, bpp, err, err_cap);
    }
}

// Takes a frame slot. wait_ns 0 = only if one is free now, negative = forever.
static int acquire(ZrSurface *c, int64_t wait_ns, uint32_t *slot) {
    dispatch_time_t t = wait_ns < 0 ? DISPATCH_TIME_FOREVER : dispatch_time(DISPATCH_TIME_NOW, wait_ns);
    if (dispatch_semaphore_wait(c->slots, t) != 0) return ZR_MTL_BUSY;
    *slot = c->next_slot; // not advanced here: a slot given back unused must stay the next one, or the ring would hand out a slot still in flight
    return ZR_MTL_OK;
}

static int batches_ok(const zr_mtl_batch *batches, uint32_t nbatches, uint32_t count, uint32_t tw, uint32_t th, uint32_t nimages) {
    for (uint32_t b = 0; b < nbatches; b++) {
        const zr_mtl_batch *x = &batches[b];
        if ((uint64_t)x->first + x->count > count || x->w == 0 || x->h == 0 || (uint64_t)x->x + x->w > tw ||
            (uint64_t)x->y + x->h > th || x->image > nimages)
            return 0;
    }
    return 1;
}

typedef struct {
    float rect[4];
    float radii[4];
    float color[4];
    float kind;
    float extra;
    uint32_t border;
    uint32_t clip;
} zr_mtl_inst_chk;

// Validates every drawn instance's extended rows, world descriptor/coverage rows, analytic chain, and clip chain
// against `count` before GPU submission to prevent OOB device reads and GPU watchdog timeouts.
static int instances_ok(const void *instances, uint32_t stride, uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches) {
    if (!instances || stride != sizeof(zr_mtl_inst_chk)) return 1;
    const zr_mtl_inst_chk *insts = (const zr_mtl_inst_chk *)instances;
    const uint32_t EXT_BIT = 0x80000000u;
    const uint32_t WORLD_BIT = 0x40000000u;
    const uint32_t ROW_MASK = 0x3FFFFFFFu;
    for (uint32_t b = 0; b < nbatches; b++) {
        const zr_mtl_batch *x = &batches[b];
        uint32_t end = x->first + x->count;
        for (uint32_t iid = x->first; iid < end; iid++) {
            const zr_mtl_inst_chk *ins = &insts[iid];
            uint32_t clip = ins->clip;
            if (clip == 0u && ins->kind <= 3.5f) continue;
            // Skip non-draw payload rows (KIND_CLIP = 4, KIND_EXT = 5).
            if (ins->kind > 3.5f && ins->kind < 5.5f) continue;
            bool has_ext = (clip & EXT_BIT) != 0u;
            if (ins->kind > 5.5f || has_ext) {
                if ((uint64_t)iid + 1u >= count) return 0;
            }
            if (has_ext && (ins->kind < 1.5f || ins->kind > 5.5f)) {
                const zr_mtl_inst_chk *ext = &insts[iid + 1u];
                uint32_t n_stops = ext->border >> 8u;
                uint32_t side_rows = (ins->kind < 1.5f && (ext->border & 4u) != 0u) ? 4u : 0u;
                if (n_stops > 64u || (uint64_t)iid + 2u + n_stops + side_rows > count) return 0;
            }
            uint32_t row = clip & ROW_MASK;
            if ((clip & WORLD_BIT) != 0u) {
                if (row == 0u || row >= count) return 0;
                const zr_mtl_inst_chk *cov = &insts[row];
                if (cov->extra > 1.5f) {
                    if (cov->border == 0u || !(cov->rect[0] >= 0.0f && cov->rect[0] <= 64.0f)) return 0;
                    uint32_t n_shapes = (uint32_t)cov->rect[0];
                    if ((uint64_t)(cov->border - 1u) + 3ull * n_shapes > count) return 0;
                }
            } else if (row != 0u) {
                uint32_t cur = row;
                uint32_t steps = 0;
                while (cur != 0u) {
                    if (cur > count || ++steps > 256u) return 0;
                    cur = insts[cur - 1u].clip & ROW_MASK;
                }
            }
        }
    }
    return 1;
}

// ---- picture textures (G0b)

// The size of level k of a w x h picture: halved and rounded up each time, never below 1 (integer ceiling halve).
static void level_size(uint32_t w, uint32_t h, uint32_t k, uint32_t *lw, uint32_t *lh) {
    for (uint32_t i = 0; i < k; i++) {
        w = (w + 1) / 2;
        h = (h + 1) / 2;
    }
    *lw = w;
    *lh = h;
}

// Bytes a pixel of a picture's format; 0 for a format the shim does not know (refused like a side over the limit).
static uint32_t image_bpp(uint32_t format) {
    return format == ZR_MTL_IMAGE_RGBA8 ? 4 : (format == ZR_MTL_IMAGE_R8 ? 1 : 0);
}

// The textures of the picture, made at its first draw: level 0 is copied from the CPU pixels (the other levels come when a frame samples
// them, `make_levels`, in the same format). nil if the device cannot make it. Counts the upload.
static ZrTexture *make_picture(ZrMtl *g, const zr_mtl_image *im) {
    const uint32_t bpp = image_bpp(im->format);
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:im->format == ZR_MTL_IMAGE_R8 ? MTLPixelFormatR8Unorm : MTLPixelFormatRGBA8Unorm
                                                                                  width:im->w height:im->h mipmapped:NO];
    td.usage = MTLTextureUsageShaderRead; // level 0 is only read: by the shader and by the kernel making level 1
    td.storageMode = MTLStorageModeShared;
    profile_stage(&g->profile,P_UPLOAD);
    id<MTLTexture> t = [g->device newTextureWithDescriptor:td];
    if (!t) {
        profile_stage(&g->profile,P_ENCODE);
        return nil;
    }
    [t replaceRegion:MTLRegionMake2D(0, 0, im->w, im->h) mipmapLevel:0 withBytes:im->pixels bytesPerRow:(NSUInteger)im->w * bpp];
    profile_stage(&g->profile,P_ENCODE);
    ZrTexture *z = [ZrTexture new];
    z->levels[0] = t;
    z->w = im->w;
    z->h = im->h;
    z->have = 1;
    z->valid = 1;
    z->gen = 0;
    z->pinned = (im->format != ZR_MTL_IMAGE_LIVE) && ((im->reserved & ZR_MTL_IMAGE_PINNED) != 0u);
    z->total = 1;
    for (uint32_t lw = im->w, lh = im->h; lw > 1 || lh > 1; z->total++) {
        lw = (lw + 1) / 2;
        lh = (lh + 1) / 2;
    }
    if (z->total > ZR_MAX_LEVELS) z->total = ZR_MAX_LEVELS; // (a side over ZR_MTL_IMAGE_MAX_SIDE never gets here)
    z->bytes = t.allocatedSize;
    atomic_fetch_add(&g->img_uploads, 1);
    atomic_fetch_add(&g->img_upload_bytes, (uint64_t)im->w * im->h * bpp);
    return z;
}

static void note_uploaded(ZrMtl *g, uint64_t key) {
    if (g->uploaded_count == g->uploaded_cap) {
        uint32_t nc = g->uploaded_cap ? g->uploaded_cap * 2u : 32u;
        uint64_t *nb = realloc(g->uploaded_keys, (size_t)nc * sizeof *nb);
        if (!nb) return;
        g->uploaded_keys = nb;
        g->uploaded_cap = nc;
    }
    g->uploaded_keys[g->uploaded_count++] = key;
}

static void drop_mips(ZrMtl *g, ZrTexture *z) {
    while (z->have > 1) {
        id<MTLTexture> t = z->levels[--z->have];
        z->levels[z->have] = nil;
        if (t) {
            uint64_t sz = t.allocatedSize;
            z->bytes -= sz;
            g->image_bytes -= sz;
        }
    }
    if (z->valid > 1) z->valid = 1;
}

static void drop_key(ZrMtl *g, uint64_t k) {
    ZrTexture *z = pic_get(&g->pics, k);
    if (!z) return;
    g->image_bytes -= z->bytes;
    pic_del(&g->pics, k);
}

// The picture that is a texture already: found under its key while its number is the same, else the new one takes the place of the one before.
static ZrTexture *live_picture(ZrMtl *g, id<MTLCommandBuffer> cb, const zr_mtl_image *im) {
    const zr_mtl_live *live = (const void *)im->pixels;
    if (!live || !live->texture) return nil;
    ZrTexture *z = pic_get(&g->pics, im->key);
    if (!z || z->gen != im->reserved || z->levels[0] != (__bridge id<MTLTexture>)live->texture) {
        drop_key(g, im->key);
        z = [ZrTexture new];
        z->levels[0] = (__bridge id<MTLTexture>)live->texture;
        z->owner = (__bridge id)live->owner;
        z->w = im->w;
        z->h = im->h;
        z->have = z->valid = z->total = 1;
        z->gen = im->reserved;
        if (!pic_put(&g->pics, im->key, z)) return nil;
    }
    if (z->used != g->image_frame) {
        // A command buffer retains its textures, not the buffer of the camera behind one.
        id owner = z->owner;
        [cb addCompletedHandler:^(id<MTLCommandBuffer> b) { (void)b; (void)owner; }];
        z->used = g->image_frame;
    }
    return z;
}

// Makes the levels of `z` up to `need` (a count: level 0 is the first; clamped to the levels the picture has) that it lacks, as textures, and appends
// each (source, destination) pair to `jobs` for the kernel pass. Adds the texels of the new levels to *made. False if the device cannot make one:
// the levels made so far stay.
static bool make_levels(ZrMtl *g, ZrTexture *z, uint32_t need, NSMutableArray<id<MTLTexture>> *jobs, uint64_t *made) {
    if (need > ZR_MAX_LEVELS) need = ZR_MAX_LEVELS;
    if (need > z->total) need = z->total;
    // Every level has level 0's format (the kernel averages each channel it reads and writes the same channels back).
    const MTLPixelFormat format = z->levels[0].pixelFormat;
    const uint64_t bpp = format == MTLPixelFormatR8Unorm ? 1 : 4;
    while (z->valid < need) {
        uint32_t lw, lh;
        level_size(z->w, z->h, z->valid, &lw, &lh);
        id<MTLTexture> t = nil;
        if (z->valid < z->have) {
            t = z->levels[z->valid];
        } else {
            MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format width:lw height:lh mipmapped:NO];
            td.usage = MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
            td.storageMode = MTLStorageModePrivate;
            profile_stage(&g->profile,P_UPLOAD);
            t = [g->device newTextureWithDescriptor:td];
            profile_stage(&g->profile,P_ENCODE);
            if (!t) return false;
            z->levels[z->have++] = t;
            z->bytes += t.allocatedSize;
            g->image_bytes += t.allocatedSize;
            atomic_fetch_add(&g->img_levels, 1);
        }
        [jobs addObject:z->levels[z->valid - 1]];
        [jobs addObject:t];
        z->valid++;
        *made += (uint64_t)lw * lh * bpp;
    }
    return true;
}

// The levels a picture needs for a batch that asks for `need`, as a count.
static uint32_t levels_wanted(const ZrTexture *z, uint32_t need) {
    if (need > ZR_MAX_LEVELS) need = ZR_MAX_LEVELS;
    return need > z->total ? z->total : need;
}

// Drops the pictures whose command buffer failed (queued by the completion handler). Caller holds img_lock.
static void drain_drops(ZrMtl *g) {
    [g->drop_lock lock];
    NSArray<NSNumber *> *keys = g->drop_keys.count ? [g->drop_keys copy] : nil; // (rare: only after a failed command buffer)
    [g->drop_keys removeAllObjects];
    [g->drop_lock unlock];
    for (NSNumber *k in keys) {
        uint64_t key = k.unsignedLongLongValue;
        ZrTexture *z = pic_get(&g->pics, key);
        if (!z) continue;
        atomic_fetch_add(&g->img_dropped, 1);
        if (z->pinned) drop_mips(g, z);
        else drop_key(g, key);
    }
}

// Undoes what a frame added that was never filled: the picture loses the levels it gained (it keeps level 0, which the CPU filled, and makes
// the others again when a frame samples them). Caller holds img_lock.
static void rollback_locked(ZrMtl *g, NSArray<ZrChange *> *changes) {
    for (ZrChange *ch in changes) {
        ZrTexture *z = ch->z;
        bool listed = pic_get(&g->pics, ch->key) == z; // a picture dropped meanwhile took its bytes off whole
        while (z->have > ch->have_before) {
            id<MTLTexture> t = z->levels[--z->have];
            z->levels[z->have] = nil;
            z->bytes -= t.allocatedSize;
            if (listed) g->image_bytes -= t.allocatedSize;
        }
        if (z->valid > ch->valid_before) z->valid = ch->valid_before;
        atomic_fetch_add(&g->img_rolled_back, 1);
    }
}

static void rollback(ZrMtl *g, NSArray<ZrChange *> *changes) {
    if (!changes.count) return;
    [g->img_lock lock];
    rollback_locked(g, changes);
    [g->img_lock unlock];
}

// Makes room in the eviction buffer for n keys.
static bool evict_reserve(ZrMtl *g, uint32_t n) {
    if (n <= g->evict_cap) return true;
    uint64_t *nb = realloc(g->evict_buf, (size_t)n * sizeof *nb);
    if (!nb) return false;
    g->evict_buf = nb;
    g->evict_cap = n;
    return true;
}

// Drops the textures no frame needs: unused for image_idle frames (looked for every 16th frame), then the least recently used while the
// total passes the budget. A texture drawn by the frame being encoded is never dropped. Command buffers retain what they bound, so a
// dropped texture lives on for frames in flight. Caller holds img_lock.
static void evict_pictures(ZrMtl *g) {
    ZrPictures *p = &g->pics;
    if (p->count == 0) return;
    if (g->image_frame % 16 == 0 && evict_reserve(g, p->count)) {
        uint32_t n = 0;
        for (uint32_t i = 0; i < p->cap; i++) {
            if (p->slots[i].key == 0) continue;
            ZrTexture *z = (__bridge ZrTexture *)p->slots[i].tex;
            if (g->image_frame - z->used >= g->image_idle) {
                if (z->pinned) {
                    if (z->have > 1) drop_mips(g, z);
                } else {
                    g->evict_buf[n++] = p->slots[i].key;
                }
            }
        }
        for (uint32_t i = 0; i < n; i++) {
            drop_key(g, g->evict_buf[i]);
            atomic_fetch_add(&g->img_evictions, 1);
        }
    }
    while (g->image_bytes > g->image_budget) {
        uint64_t oldest = 0;
        uint64_t used = UINT64_MAX;
        ZrTexture *oldest_tex = nil;
        for (uint32_t i = 0; i < p->cap; i++) {
            if (p->slots[i].key == 0) continue;
            ZrTexture *z = (__bridge ZrTexture *)p->slots[i].tex;
            if (z->pinned && z->have <= 1) continue;
            if (z->used < g->image_frame && z->used < used) {
                used = z->used;
                oldest = p->slots[i].key;
                oldest_tex = z;
            }
        }
        if (oldest == 0) return; // everything left is in use by this frame: over budget for the frame
        if (oldest_tex && oldest_tex->pinned) drop_mips(g, oldest_tex);
        else drop_key(g, oldest);
        atomic_fetch_add(&g->img_evictions, 1);
    }
}

// What a picture's slot in resolve_pictures' result holds when it has no textures this frame: NSNull (they could not be made: counted in `failed`)
// or kDeferred (the frame's upload budget was spent: counted in `deferred`, the picture comes in a later frame).
#define kDeferredPicture ((id)@0)

// The pictures the batches draw (one entry per image index: the ZrTexture, NSNull, or kDeferredPicture for pictures no batch uses, that could not
// be made or that wait for a later frame), with the levels each batch samples made: new textures are filled by the kernel in a compute pass that
// precedes the render pass in `cb` (level 0 is copied now, each further level is made by the GPU from the one before, in order). *changes_out
// lists what was added so the caller can undo it (`rollback`) when the frame is not committed, or drop it when its command buffer fails.
//
// Upload budget (S5): a picture whose textures are not all there starts new work only while the frame has made fewer than `image_frame_budget`
// bytes of texture (level 0 uploads and level texels); the work of the one that starts under it is not cut, so a picture larger than the budget
// still uploads, alone. The rest are skipped THIS frame (their batches undrawn, counted) and made in later ones.
// CE8c: the frame's shades ask for their image inputs' pictures too (level 0 each), after the batches' requests, in the same order and budget.
static NSArray *resolve_pictures(ZrMtl *g, id<MTLCommandBuffer> cb, const zr_mtl_batch *batches, uint32_t nbatches, const zr_mtl_image *images,
                                 uint32_t nimages, const zr_mtl_shade *shades, uint32_t nshades, NSArray<ZrChange *> **changes_out) {
    *changes_out = nil;
    if (nimages == 0 && nshades == 0 && atomic_load_explicit(&g->has_pic_work, memory_order_acquire) == 0) {
        return nil;
    }
    [g->img_lock lock];
    drain_drops(g);
    g->image_frame++;
    g->image_frame_bytes = 0;
    NSMutableArray *out = nil;
    NSMutableArray<id<MTLTexture>> *jobs = g->pic_jobs;
    NSMutableArray<ZrChange *> *changes = g->pic_changes;
    NSMutableArray<ZrChange *> *fresh = g->pic_fresh;
    [jobs removeAllObjects];
    [changes removeAllObjects];
    [fresh removeAllObjects];
    // The requests: the batches' pictures at the levels they sample, then each shade's two image inputs at level 0.
    for (uint32_t r = 0; r < nbatches + 2 * nshades; r++) {
        uint32_t idx, levels;
        if (r < nbatches) {
            if (batches[r].count == 0) continue;
            idx = batches[r].image;
            levels = batches[r].levels;
        } else {
            idx = shades[(r - nbatches) / 2].images[(r - nbatches) % 2];
            levels = 1;
        }
        if (idx == 0 || idx > nimages) continue;
        if (!out) {
            out = g->pic_out;
            [out removeAllObjects];
            for (uint32_t i = 0; i < nimages; i++) [out addObject:NSNull.null];
        }
        const zr_mtl_image *im = &images[idx - 1];
        if (im->format == ZR_MTL_IMAGE_LIVE) {
            ZrTexture *live = live_picture(g, cb, im);
            if (live) out[idx - 1] = live;
            continue;
        }
        uint64_t key = im->key;
        ZrTexture *z = pic_get(&g->pics, key);
        bool created = false;
        if (z) {
            atomic_fetch_add(&g->img_hits, 1);
            if (!z->pinned && ((im->reserved & ZR_MTL_IMAGE_PINNED) != 0u)) {
                z->pinned = true;
                note_uploaded(g, key);
            }
            if (z->valid < levels_wanted(z, levels) && g->image_frame_bytes >= g->image_frame_budget) {
                out[idx - 1] = kDeferredPicture;
                continue;
            }
        } else {
            // A side over the limit is refused (it would also need more levels than the pyramid has room for); the pixels are the caller's.
            if (im->w == 0 || im->h == 0 || im->w > ZR_MTL_IMAGE_MAX_SIDE || im->h > ZR_MTL_IMAGE_MAX_SIDE || !im->pixels || image_bpp(im->format) == 0) continue;
            if (g->image_frame_bytes >= g->image_frame_budget) {
                out[idx - 1] = kDeferredPicture;
                continue;
            }
            if ((z = make_picture(g, im)) == nil) continue;
            if (!pic_put(&g->pics, key, z)) continue; // (out of memory for the table: the batch is left undrawn)
            if (z->pinned) note_uploaded(g, key);
            g->image_bytes += z->bytes;
            g->image_frame_bytes += (uint64_t)im->w * im->h * image_bpp(im->format);
            created = true;
        }
        // A picture that needs nothing new (a hit with the levels it is asked for) records nothing: a steady frame makes no object here.
        if ((created || z->valid < levels_wanted(z, levels)) && z->mark != g->image_frame) {
            z->mark = g->image_frame;
            ZrChange *ch = [ZrChange new];
            ch->key = key;
            ch->z = z;
            ch->have_before = created ? 1 : z->have;
            ch->valid_before = created ? 1 : z->valid;
            [changes addObject:ch];
        }
        uint64_t made = 0;
        bool ok = make_levels(g, z, levels, jobs, &made);
        g->image_frame_bytes += made;
        if (!ok) continue;
        z->used = g->image_frame;
        out[idx - 1] = z;
    }
    // Only the levels the GPU has to fill can be wrong if the frame does not complete.
    for (ZrChange *ch in changes)
        if (ch->z->valid > ch->valid_before) [fresh addObject:ch];
    if (jobs.count) {
        id<MTLComputePipelineState> halve_pipe = ensure_halve(g);
        id<MTLComputeCommandEncoder> ce = nil;
#ifdef ZR_TEST_HOOKS
        if (atomic_load(&g->img_fault) & ZR_MTL_FAULT_COMPUTE_ENCODER) atomic_fetch_and(&g->img_fault, ~(uint32_t)ZR_MTL_FAULT_COMPUTE_ENCODER);
        else
#endif
        if (halve_pipe)
            ce = [cb computeCommandEncoder];
        if (!ce) {
            // The levels would never be filled: undo them, and leave the pictures that changed out of this frame (their batches are undrawn).
            rollback_locked(g, fresh);
            for (ZrChange *ch in fresh)
                for (uint32_t i = 0; i < nimages; i++)
                    if (out[i] == ch->z) out[i] = NSNull.null;
            [fresh removeAllObjects];
        } else {
            [ce setComputePipelineState:halve_pipe];
            for (NSUInteger k = 0; k + 1 < jobs.count; k += 2) {
                id<MTLTexture> dst = jobs[k + 1];
                [ce setTexture:dst atIndex:0];
                [ce setTexture:jobs[k] atIndex:1];
                [ce dispatchThreads:MTLSizeMake(dst.width, dst.height, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
            }
            [ce endEncoding];
        }
    }
    evict_pictures(g);
    uint32_t has_work = (g->pics.count != 0 || fresh.count != 0) ? 1u : 0u;
    if (!has_work) {
        [g->drop_lock lock];
        has_work = g->drop_keys.count != 0 ? 1u : 0u;
        [g->drop_lock unlock];
    }
    atomic_store_explicit(&g->has_pic_work, has_work, memory_order_release);
    [g->img_lock unlock];
    *changes_out = fresh.count ? fresh : nil; // (valid until the next frame's resolve; the caller consumes it at once)
    return out;
}
