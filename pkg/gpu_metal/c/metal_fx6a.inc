// FX6a: the frame's effect plan (render/effect_plan.zig) is interpreted in order. No render graph and no walk of the effect records here: the plan
// is checked, sized and ordered in portable Zig, and its refusals arrive before any step (`s->plan_refusal`).
// Refused frames never touch the target; deferred uploads alone may commit to retain mip progress.
// The context budget (shared by every window) is checked here: effects.zig holds the per-frame caps the plan applies.
// The Vulkan backend keeps a Zig copy of the scratch and context-budget policy (gpu/fx6a_scratch.zig, device-free); the shared FX6a GPU tests
// (gpu/fx6a_cases.zig) are the parity harness of the two copies: a rule changed here is changed there.
enum { FX6A_FRAME_BYTES = 64*1024*1024, FX6A_CONTEXT_BYTES = 64*1024*1024 };
typedef zr_mtl_args FX6aArgs;
_Static_assert(sizeof(zr_mtl_effect) == 52, "FX6a effect mirror (render/ops.zig Effect)");
_Static_assert(sizeof(FX6aArgs)==40, "FX6a Metal argument layout");
_Static_assert(sizeof(zr_mtl_step) == 80, "effect plan step layout (render/effect_plan.zig Step)");
#ifdef ZR_TEST_HOOKS
// The layout of FX6aArgs, for the test that compares it field by field with gpu/shader_layout.zig's Fx6aArgs (the GLSL interface the
// generated shaders read): the size, then each field's offset in declaration order (origin and dst are x, y pairs here).
void zr_mtl_test_fx6a_args_layout(uint32_t out[11]) {
    const uint32_t layout[11] = {
        sizeof(FX6aArgs), offsetof(FX6aArgs, d), offsetof(FX6aArgs, radius), offsetof(FX6aArgs, sigma), offsetof(FX6aArgs, vertical),
        offsetof(FX6aArgs, x), offsetof(FX6aArgs, y), offsetof(FX6aArgs, tint), offsetof(FX6aArgs, rgba), offsetof(FX6aArgs, dx), offsetof(FX6aArgs, dy),
    };
    memcpy(out, layout, sizeof layout);
}
#endif

enum { FX6A_MAX_STEPS = 4096 };

void zr_mtl_surface_effects(zr_mtl_surface *surface, const zr_mtl_effect *effects, uint32_t count, uint32_t pad,
                            const zr_mtl_step *steps, uint32_t nsteps, uint32_t refusal, const zr_mtl_shade *shades, uint32_t nshades) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s) return;
    s->effect_count = count;
    s->effect_pad = pad;
    if (count <= ZR_MTL_MAX_EFFECTS && count && effects) memcpy(s->effects, effects, count * sizeof *effects);
    else if (count) s->effect_count = ZR_MTL_MAX_EFFECTS + 1; // malformed internal plan fails closed

    s->plan_refusal = refusal;
    s->nsteps = 0;
    if (nsteps > 0) {
        if (!steps || nsteps > FX6A_MAX_STEPS) {
            s->effect_count = ZR_MTL_MAX_EFFECTS + 1;
        } else {
            if (nsteps > s->steps_cap) {
                zr_mtl_step *grown = realloc(s->steps, (size_t)nsteps * sizeof *grown);
                if (!grown) {
                    s->effect_count = ZR_MTL_MAX_EFFECTS + 1;
                } else {
                    s->steps = grown;
                    s->steps_cap = nsteps;
                }
            }
            if (s->steps && s->steps_cap >= nsteps) {
                memcpy(s->steps, steps, (size_t)nsteps * sizeof *steps);
                s->nsteps = nsteps;
            }
        }
    }

    s->nshades = 0;
    if (nshades > 0) {
        if (!shades || nshades > ZR_MTL_MAX_SHADES) {
            s->nshades = ZR_MTL_MAX_SHADES + 1; // fails closed in encode_fx6a
        } else {
            bool shades_ok = true;
            for (uint32_t i = 0; i < nshades; i++) {
                s->shades[i] = shades[i];
                uint32_t words = shades[i].words;
                if (words > 64u || (words > 0u && !shades[i].block)) {
                    shades_ok = false;
                    break;
                }
                if (words > 0u) {
                    memcpy(s->shade_blocks[i], shades[i].block, (size_t)words * sizeof(uint32_t));
                    s->shades[i].block = s->shade_blocks[i];
                } else {
                    s->shades[i].block = NULL;
                }
            }
            s->nshades = shades_ok ? nshades : (ZR_MTL_MAX_SHADES + 1);
        }
    }
}

static id<MTLRenderPipelineState> build_replace_pipeline(ZrMtl *g, MTLPixelFormat fmt) {
    os_unfair_lock_lock(&g->fx6a_lock);
    id<MTLRenderPipelineState> existing = (fmt == MTLPixelFormatRGBA16Float) ? g->wide_replace : g->fx6a_replace;
    if (existing) {
        os_unfair_lock_unlock(&g->fx6a_lock);
        return existing;
    }
    NSError *error = nil;
    MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new];
    p.vertexFunction = [g->library newFunctionWithName:@"vs"];
    p.fragmentFunction = ps_function_named(g->library, @"ps_replace", ZR_PS_GENERAL, &error);
    MTLRenderPipelineColorAttachmentDescriptor *ca = p.colorAttachments[0];
    ca.pixelFormat = fmt;
    ca.blendingEnabled = YES;
    ca.sourceRGBBlendFactor = MTLBlendFactorOne;
    ca.sourceAlphaBlendFactor = MTLBlendFactorOne;
    ca.destinationRGBBlendFactor = MTLBlendFactorOneMinusSource1Color;
    ca.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSource1Alpha;
    id<MTLRenderPipelineState> made = (p.vertexFunction && p.fragmentFunction)
        ? [g->device newRenderPipelineStateWithDescriptor:p error:&error]
        : nil;
    if (fmt == MTLPixelFormatRGBA16Float) g->wide_replace = made;
    else g->fx6a_replace = made;
    os_unfair_lock_unlock(&g->fx6a_lock);
    return made;
}

static bool fx6a_pipelines(ZrMtl *g) {
    NSError *error = nil;
    if (!g->fx6a_down) g->fx6a_down = [g->device newComputePipelineStateWithFunction:[g->library newFunctionWithName:@"fx6a_down"] error:&error];
    if (!g->fx6a_gaussian) g->fx6a_gaussian = [g->device newComputePipelineStateWithFunction:[g->library newFunctionWithName:@"fx6a_gaussian"] error:&error];
    if (!g->fx6a_copy) {
        MTLRenderPipelineDescriptor *p = [MTLRenderPipelineDescriptor new];
        p.vertexFunction = [g->library newFunctionWithName:@"fx6a_vs"];
        p.fragmentFunction = [g->library newFunctionWithName:@"fx6a_copy"];
        p.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
        g->fx6a_copy = [g->device newRenderPipelineStateWithDescriptor:p error:&error];
    }
    if (!g->fx6a_sampler) {
        MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
        sd.minFilter = MTLSamplerMinMagFilterLinear;
        sd.magFilter = MTLSamplerMinMagFilterLinear;
        sd.sAddressMode = MTLSamplerAddressModeClampToEdge;
        sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
        g->fx6a_sampler = [g->device newSamplerStateWithDescriptor:sd];
    }
    if (!g->fx6a_replace) (void)build_replace_pipeline(g, MTLPixelFormatBGRA8Unorm);
    return g->fx6a_down && g->fx6a_gaussian && g->fx6a_copy && g->fx6a_sampler && g->fx6a_copy_sampler && g->fx6a_replace;
}

static void fx6a_release(ZrSurface *s, uint32_t slot, uint32_t index) {
    if (!s->scratch[slot][index]) return;
    s->scratch[slot][index] = nil;
    s->scratch_bytes[slot] -= s->scratch_cost[slot][index];
    atomic_fetch_sub(&s->c->fx6a_bytes, s->scratch_cost[slot][index]);
    s->scratch_cost[slot][index] = 0;
}

// A window whose frames stop carrying effects (a modal or popover with a material closed) lets go of its whole FX6a scratch, the target-sized canvases
// included, once a full ring of its frames carried none: FX6A_IDLE_FRAMES frames committed since its last effect frame, the ring's depth. Frames are
// counted, not time (a window that goes idle before the ring is full lets go through `zr_mtl_surface_fx6a_idle` below). By then the slot of the last effect frame was acquired again, so that
// frame completed; the check of `fx6a_busy` keeps the rule local (no slot whose FX6a frame is in flight is let go, the next frame without effects tries
// again). An effect that comes back makes its set again once (the frames after it take it from their completed slots). The render thread of the
// context, at the encode of a frame without effects; under `fx6a_lock` like the reclaim and the stats.
enum { FX6A_IDLE_FRAMES = ZR_MTL_FRAMES };
// Lets go of every slot's scratch of a surface none of whose FX6a frames is in flight (the caller checked `fx6a_busy`); true when something was held.
static bool fx6a_let_go(ZrSurface *s) {
    s->fx6a_idle = FX6A_IDLE_FRAMES + 1;
    memset(s->keep_valid, 0, sizeof s->keep_valid); // the kept layers' textures go with the rest
    bool held = false;
    for (uint32_t j = 0; j < ZR_MTL_FRAMES && !held; j++)
        for (uint32_t k = 0; k < ZR_MTL_INDICES && !held; k++) held = s->scratch[j][k] != nil;
    if (!held) return false;
    os_unfair_lock_lock(&s->c->fx6a_lock);
    for (uint32_t j = 0; j < ZR_MTL_FRAMES; j++)
        for (uint32_t k = 0; k < ZR_MTL_INDICES; k++) fx6a_release(s, j, k);
    os_unfair_lock_unlock(&s->c->fx6a_lock);
    return true;
}
static void fx6a_idle_frame(ZrSurface *s) {
    if (s->fx6a_idle > FX6A_IDLE_FRAMES) return; // let go already (or nothing held): only a frame with effects fills the scratch again
    if (s->fx6a_idle < FX6A_IDLE_FRAMES) s->fx6a_idle++;
    if (s->fx6a_idle < FX6A_IDLE_FRAMES || atomic_load(&s->fx6a_busy)) return;
    if (fx6a_let_go(s)) { atomic_fetch_add(&s->c->fx6a_released, 1); atomic_fetch_add(&s->fx6a_released, 1); }
}

// The window goes idle (docs/CONTRACT.md FX6a "Caps"): its display link stops as soon as nothing is dirty, so a modal removed without an exit costs it
// ONE frame without effects, fewer than the ring above (counted in a real window, gui-tests/fx6a-idle.test.tsx). When the last frame committed carried
// no effects (`fx6a_idle` 1..FX6A_IDLE_FRAMES), the scratch is let go now, on the owner thread under `fx6a_lock` as above. An FX6a frame still in flight
// keeps it (never let go of what the GPU may read): `ready` is armed first and `fx6a_busy` read after, and the completion handler clears its bit before
// it takes `ready` (both under @synchronized(s)), so either the handler sees `ready` and calls it, or this call sees no frame in flight and lets go.
// Both may happen; a second call finds nothing held. The call `ready` schedules on the owner thread lets go then, unless a frame with effects came first.
int zr_mtl_surface_fx6a_idle(zr_mtl_surface *surface, void (*ready)(void *), void *user) {
    ZrSurface *s = (__bridge ZrSurface *)surface;
    if (!s) return ZR_MTL_INVALID;
    if (s->fx6a_idle == 0 || s->fx6a_idle > FX6A_IDLE_FRAMES) return ZR_MTL_OK; // the last frame shows effects (kept), or nothing is held
    @synchronized(s) { s->fx6a_ready = ready; s->fx6a_ready_user = user; }
    if (atomic_load(&s->fx6a_busy)) return ZR_MTL_BUSY;
    @synchronized(s) { s->fx6a_ready = NULL; s->fx6a_ready_user = NULL; }
    if (fx6a_let_go(s)) { atomic_fetch_add(&s->c->fx6a_released_idle, 1); atomic_fetch_add(&s->fx6a_released_idle, 1); }
    return ZR_MTL_OK;
}

// A frame's completion handler: its FX6a slot is no longer in flight; the last one in flight calls an armed `ready` (zr_mtl_surface_fx6a_idle).
static void fx6a_completed(ZrSurface *s, uint32_t slot) {
    uint32_t was = atomic_fetch_and(&s->fx6a_busy, ~(1u<<slot));
    if (was != (1u<<slot)) return;
    @synchronized(s) {
        void (*ready)(void *) = s->fx6a_ready;
        void *user = s->fx6a_ready_user;
        s->fx6a_ready = NULL;
        s->fx6a_ready_user = NULL;
        if (ready) ready(user);
    }
}

// Whether (`slot`, `index`) holds a kept layer's result (`fx6a_keep_plan`): verticalOf(i) = 4 + 4i of a kept effect i, in the slot that drew it. A pinned
// texture is never moved to another index or slot and never let go for the budget; only a frame that draws that layer again writes it.
static inline bool fx6a_pinned(ZrSurface *s, uint32_t slot, uint32_t index) {
    if (index == 0 || (index & 3) != 0) return false;
    uint32_t i = index / 4 - 1;
    return i < ZR_MTL_KEEP && s->keep_valid[i] && s->keep_slot[i] == slot;
}

// The scratch index marks of a slot's frame being encoded (`scratch_used`, one bit per index).
static inline void fx6a_mark(ZrSurface *s, uint32_t slot, uint32_t index) { s->scratch_used[slot][index >> 6] |= 1ull << (index & 63); }
static inline bool fx6a_marked(ZrSurface *s, uint32_t slot, uint32_t index) { return (s->scratch_used[slot][index >> 6] >> (index & 63)) & 1; }
static inline void fx6a_unmark_all(ZrSurface *s, uint32_t slot) { memset(s->scratch_used[slot], 0, sizeof s->scratch_used[slot]); }

// A texture of the shape a need asks for: the size, BGRA, and budgeted or not (the canvas is not).
static inline bool fx6a_shape_is(id<MTLTexture> t, uint32_t w, uint32_t h, uint64_t cost, bool budgeted) {
    return t && t.width == w && t.height == h && t.pixelFormat == MTLPixelFormatBGRA8Unorm && (cost != 0) == budgeted;
}

// Moves the texture at (`from_slot`, `from`) of `s` to (`to_slot`, `to`), its budget bytes with it (under `fx6a_lock`; the destination is empty).
static id<MTLTexture> fx6a_move(ZrSurface *s, uint32_t from_slot, uint32_t from, uint32_t to_slot, uint32_t to) {
    id<MTLTexture> t = s->scratch[from_slot][from];
    uint64_t cost = s->scratch_cost[from_slot][from];
    s->scratch[from_slot][from] = nil;
    s->scratch_cost[from_slot][from] = 0;
    s->scratch_bytes[from_slot] -= cost;
    s->scratch[to_slot][to] = t;
    s->scratch_cost[to_slot][to] = cost;
    s->scratch_bytes[to_slot] += cost;
    return t;
}

// Room for `need` more budgeted bytes under the context budget, before refusing: first this slot's textures the frame being encoded has not used (an
// old plan's or size's), then whole slots of the context's surfaces whose frames completed (their textures are kept only to be reused), from the
// surface holding the most, which pays for its share first. ZR_MTL_OK when the bytes fit. ZR_MTL_BUSY (`scratch_limit` 3) when they would fit once
// frames in flight complete: back-pressure, the frame is drawn again later (a window at its next tick, `render_target` after waiting). ZR_MTL_LIMIT
// (`scratch_limit` 2) otherwise, which a valid plan never reaches: a frame's own textures are within the per-frame budget, a third of the context's.
static int fx6a_reclaim(ZrSurface *s, uint32_t slot, uint64_t need) {
    ZrMtl *g = s->c;
#define FX6A_FITS() (atomic_load(&g->fx6a_bytes) + need <= FX6A_CONTEXT_BYTES)
    uint64_t held = 0;
    os_unfair_lock_lock(&g->fx6a_lock);
    for (uint32_t k = 1; k < ZR_MTL_INDICES && !FX6A_FITS(); k++)
        if (!fx6a_marked(s, slot, k) && !fx6a_pinned(s, slot, k)) fx6a_release(s, slot, k);
    while (!FX6A_FITS()) {
        ZrSurface *best = nil;
        uint32_t best_slot = 0;
        uint64_t most = 0;
        for (uint32_t i = 0; i < g->fx6a_nsurfaces; i++) {
            ZrSurface *o = (__bridge ZrSurface *)g->fx6a_surfaces[i];
            uint32_t busy = atomic_load(&o->fx6a_busy);
            uint64_t total = 0, largest = 0;
            uint32_t at = 0;
            for (uint32_t j = 0; j < ZR_MTL_FRAMES; j++) {
                total += o->scratch_bytes[j];
                uint64_t free_bytes = o->scratch_bytes[j];
                for (uint32_t i = 0; i < ZR_MTL_KEEP; i++)
                    if (fx6a_pinned(o, j, 4 + 4 * i)) free_bytes -= o->scratch_cost[j][4 + 4 * i];
                if ((o == s && j == slot) || (busy & (1u << j)) || free_bytes <= largest) continue;
                largest = free_bytes;
                at = j;
            }
            if (largest && total > most) {
                most = total;
                best = o;
                best_slot = at;
            }
        }
        if (!best) break;
        // A kept layer's texture stays (its window's frames may publish it); a slot that holds nothing else ends the search.
        bool released = false;
        for (uint32_t k = 1; k < ZR_MTL_INDICES; k++)
            if (best->scratch_cost[best_slot][k] && !fx6a_pinned(best, best_slot, k)) { fx6a_release(best, best_slot, k); released = true; }
        if (!released) break;
        g->fx6a_evictions++;
    }
    if (!FX6A_FITS())
        for (uint32_t i = 0; i < g->fx6a_nsurfaces; i++) {
            ZrSurface *o = (__bridge ZrSurface *)g->fx6a_surfaces[i];
            uint32_t busy = atomic_load(&o->fx6a_busy);
            for (uint32_t j = 0; j < ZR_MTL_FRAMES; j++)
                if (busy & (1u << j)) held += o->scratch_bytes[j];
        }
    os_unfair_lock_unlock(&g->fx6a_lock);
    if (FX6A_FITS()) return ZR_MTL_OK;
    uint64_t now = atomic_load(&g->fx6a_bytes);
    s->scratch_limit = held && now - MIN(held, now) + need <= FX6A_CONTEXT_BYTES ? 3 : 2;
#undef FX6A_FITS
    return s->scratch_limit == 3 ? ZR_MTL_BUSY : ZR_MTL_LIMIT;
}

// A held slot is free, not in flight. Reuse its memory only, NEVER its old pixels. `budgeted`: counts toward the retained context budget (every texture but
// the canvas, which is target-sized like the drawable it is copied to). The pool (CE7-1, "a size-matched pool"): the index's own texture when it has the
// shape; else a texture of the shape that the slot holds at an index this frame has not used yet, else one a completed slot of this surface holds (taken,
// its bytes move with it); else a new texture. Textures a frame does not use stay in the pool until the budget needs them (`fx6a_reclaim`), so a row
// list whose layer count changes from frame to frame keeps its textures, and a fixed plan allocates nothing after its first frame.
static id<MTLTexture> fx6a_texture(ZrSurface *s, uint32_t slot, uint32_t index, uint32_t w, uint32_t h, bool budgeted, int *rc) {
    ZrMtl *g = s->c;
    if (index >= ZR_MTL_INDICES || w == 0 || h == 0 || w > 16384 || h > 16384) { *rc = ZR_MTL_INVALID; return nil; }
#ifdef ZR_TEST_HOOKS
    if (atomic_load(&g->img_fault) & 8) { atomic_fetch_and(&g->img_fault, ~(uint32_t)8); *rc = ZR_MTL_NO_MEMORY; return nil; }
#endif
    // Under `fx6a_lock` (a reclaim may let go of these slots): check reuse, release an old shape, or take from the pool.
    os_unfair_lock_lock(&g->fx6a_lock);
    if (index == 0) {
        // Release stale-size unbudgeted canvases held by idle slots after a window resize.
        uint32_t busy0 = atomic_load(&s->fx6a_busy);
        for (uint32_t j = 0; j < ZR_MTL_FRAMES; j++) {
            if (j == slot || (busy0 & (1u << j))) continue;
            id<MTLTexture> stale = s->scratch[j][0];
            if (stale && (stale.width != w || stale.height != h)) {
                fx6a_release(s, j, 0);
            }
        }
    }
    if (fx6a_shape_is(s->scratch[slot][index], w, h, s->scratch_cost[slot][index], budgeted)) {
        id<MTLTexture> keep = s->scratch[slot][index];
        fx6a_mark(s, slot, index);
        os_unfair_lock_unlock(&g->fx6a_lock);
        return keep;
    }
    fx6a_release(s, slot, index); // a shape of an old plan or size
    {
        // This slot's unused indices first, then the completed slots of this surface.
        uint32_t busy = atomic_load(&s->fx6a_busy);
        id<MTLTexture> moved = nil;
        for (uint32_t j = 0; j < ZR_MTL_FRAMES && !moved; j++) {
            if (j != slot && (busy & (1u << j))) continue;
            for (uint32_t k = 0; k < ZR_MTL_INDICES && !moved; k++) {
                if (j == slot && (k == index || fx6a_marked(s, slot, k))) continue;
                if (fx6a_pinned(s, j, k) || !fx6a_shape_is(s->scratch[j][k], w, h, s->scratch_cost[j][k], budgeted)) continue;
                moved = fx6a_move(s, j, k, slot, index);
            }
        }
        if (moved) fx6a_mark(s, slot, index);
        os_unfair_lock_unlock(&g->fx6a_lock);
        if (moved) {
            atomic_fetch_add(&g->fx6a_taken, 1);
            return moved;
        }
    }
    MTLTextureDescriptor *d = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:w height:h mipmapped:NO];
    d.storageMode = MTLStorageModePrivate;
    d.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead | MTLTextureUsageShaderWrite;
    uint64_t bytes=MAX((uint64_t)w*h*4,[g->device heapTextureSizeAndAlignWithDescriptor:d].size);
    if (budgeted && atomic_load(&g->fx6a_bytes)+bytes>FX6A_CONTEXT_BYTES && (*rc=fx6a_reclaim(s,slot,bytes))!=ZR_MTL_OK) return nil;
    profile_stage(&g->profile,P_UPLOAD);
    id<MTLTexture> texture = [g->device newTextureWithDescriptor:d];
    profile_stage(&g->profile,P_ENCODE);
    if (!texture) { *rc = ZR_MTL_NO_MEMORY; return nil; }
    atomic_fetch_add(&g->fx6a_allocations, 1);
    atomic_fetch_add(&s->fx6a_allocations, 1);
    bytes=MAX(bytes,texture.allocatedSize);
    if (budgeted && atomic_load(&g->fx6a_bytes)+bytes>FX6A_CONTEXT_BYTES && (*rc=fx6a_reclaim(s,slot,bytes))!=ZR_MTL_OK) return nil;
    os_unfair_lock_lock(&g->fx6a_lock);
    fx6a_release(s, slot, index);
    s->scratch[slot][index] = texture;
    fx6a_mark(s, slot, index);
    if (budgeted) {
        s->scratch_cost[slot][index]=bytes;
        s->scratch_bytes[slot] += bytes;
        uint64_t now=atomic_fetch_add(&g->fx6a_bytes, bytes)+bytes;
        if (now>g->fx6a_peak) g->fx6a_peak=now;
    }
    os_unfair_lock_unlock(&g->fx6a_lock);
    return texture;
}

// Persistent bindings across consecutive `fx6a_draw` calls into the same open render encoder.
typedef struct {
    __unsafe_unretained id<MTLRenderPipelineState> bound_pipeline;
    __unsafe_unretained id bound_picture;
    bool image_slots_bound;
} FX6aDrawState;

// Draws batches [first, end) into `target`. `*open` is the render pass the step before left open on the same target at the same origin (the caller
// checks; a draw that clears never continues one): the batches go into it. Otherwise a pass is begun and left open in `*open` for the caller to end,
// so consecutive draws into one target are one pass (`encode_fx6a`). On failure the pass is ended and `*open` cleared.
static bool fx6a_draw(ZrSurface *s, id<MTLCommandBuffer> cb, uint32_t slot, id<MTLTexture> target, int32_t ox, int32_t oy,
                     const zr_mtl_inst *inst_rows, uint32_t inst_count,
                     const zr_mtl_batch *batches, uint32_t first, uint32_t end, NSArray *pictures, bool clear, const float color[4],
                     __strong id<MTLRenderCommandEncoder> *open, FX6aDrawState *ds) {
    id<MTLRenderCommandEncoder> enc = *open;
    if (!enc) {
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    rp.colorAttachments[0].texture = target;
    rp.colorAttachments[0].loadAction = clear ? MTLLoadActionClear : MTLLoadActionLoad;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(color[0],color[1],color[2],color[3]);
#ifdef ZR_TEST_HOOKS
    if (atomic_load(&s->c->img_fault) & ZR_MTL_FAULT_RENDER_ENCODER) atomic_fetch_and(&s->c->img_fault, ~(uint32_t)ZR_MTL_FAULT_RENDER_ENCODER);
    else
#endif
        enc = [cb renderCommandEncoderWithDescriptor:rp];
    if (!enc) return false;
    [enc setViewport:(MTLViewport){0, 0, (double)target.width, (double)target.height, 0, 1}];
    const float push[4] = {(float)target.width, (float)target.height, (float)ox, (float)oy};
    uint32_t bi = s->slot_inst[slot];
    [enc setVertexBuffer:s->instances[bi] offset:0 atIndex:0];
    [enc setFragmentBuffer:s->instances[bi] offset:0 atIndex:0];
    [enc setVertexBytes:push length:sizeof push atIndex:1];
    [enc setFragmentBytes:push length:sizeof push atIndex:1];
    [enc setFragmentTexture:s->c->atlas[0] atIndex:14];
    [enc setFragmentTexture:s->c->atlas[1] atIndex:15];
    ds->bound_pipeline = nil;
    ds->bound_picture = nil;
    ds->image_slots_bound = false;
    *open = enc;
    }
    // Specialized non-image pipelines (`kImage == false`, `ps_core`) never read slots 0..13 or imageSampler:
    // bind image slots lazily on first image/general batch, matching `metal_offscreen.m`.
    __unsafe_unretained id<MTLTexture> textures[ZR_MAX_LEVELS];
    const bool ready = s->bound == nil || atomic_load_explicit(&s->committed, memory_order_relaxed) > 0;
    for (uint32_t b = first; b < end; b++) {
        const zr_mtl_batch *x = &batches[b];
        if (!x->count) continue;
        uint32_t run_first = x->first;
        uint32_t run_end = x->first + x->count;
        int64_t bx0 = (int64_t)x->x;
        int64_t by0 = (int64_t)x->y;
        int64_t bx1 = (int64_t)x->x + (int64_t)x->w;
        int64_t by1 = (int64_t)x->y + (int64_t)x->h;
        if (inst_rows && can_coalesce_proj(inst_rows, inst_count, x)) {
            while (b + 1 < end) {
                const zr_mtl_batch *nx = &batches[b + 1];
                if (!nx->count || nx->pclass != x->pclass || nx->first < run_end) break;
                if (!can_coalesce_proj(inst_rows, inst_count, nx)) break;
                bool gap_ok = true;
                for (uint32_t k = run_end; k < nx->first; k++) {
                    const float kd = inst_rows[k].kind;
                    if (!(kd > 3.5f && kd < 5.5f)) { gap_ok = false; break; }
                }
                if (!gap_ok) break;
                run_end = nx->first + nx->count;
                if ((int64_t)nx->x < bx0) bx0 = (int64_t)nx->x;
                if ((int64_t)nx->y < by0) by0 = (int64_t)nx->y;
                if ((int64_t)nx->x + (int64_t)nx->w > bx1) bx1 = (int64_t)nx->x + (int64_t)nx->w;
                if ((int64_t)nx->y + (int64_t)nx->h > by1) by1 = (int64_t)nx->y + (int64_t)nx->h;
                b++;
            }
        }
        int64_t x0 = MAX(bx0 - ox, 0), y0 = MAX(by0 - oy, 0);
        int64_t x1 = MIN(bx1 - ox, (int64_t)target.width), y1 = MIN(by1 - oy, (int64_t)target.height);
        if (x1 <= x0 || y1 <= y0) continue;
        if (x->image && x->image > pictures.count) { [enc endEncoding]; *open = nil; return false; }
        ZrTexture *p = x->image ? pictures[x->image - 1] : nil;
        if (x->image && ![p isKindOfClass:ZrTexture.class]) { [enc endEncoding]; *open = nil; return false; }
        id<MTLRenderPipelineState> pipeline = pipeline_for(s->c, x->pclass, ready);
        if (!pipeline) { [enc endEncoding]; *open = nil; return false; }
        const bool needs_img_slots = x->image != 0 || pipeline == s->c->pipeline || pipeline == s->c->wide_pipeline
            || (x->pclass & 0x80000000u) == 0u || (x->pclass & 32u) != 0u;
        if (x->image != 0) {
            if (!ds->image_slots_bound || p != ds->bound_picture) {
                for (uint32_t k = 0; k < ZR_MAX_LEVELS; k++) textures[k] = p->levels[MIN(k, p->valid - 1)];
                [enc setFragmentTextures:textures withRange:NSMakeRange(0, ZR_MAX_LEVELS)];
                if (!ds->image_slots_bound) [enc setFragmentSamplerState:s->c->fx6a_sampler atIndex:0];
                ds->bound_picture = p;
                ds->image_slots_bound = true;
            }
        } else if (needs_img_slots && !ds->image_slots_bound) {
            for (uint32_t k = 0; k < ZR_MAX_LEVELS; k++) textures[k] = s->c->image_empty;
            [enc setFragmentTextures:textures withRange:NSMakeRange(0, ZR_MAX_LEVELS)];
            [enc setFragmentSamplerState:s->c->fx6a_sampler atIndex:0];
            ds->bound_picture = nil;
            ds->image_slots_bound = true;
        }
        if (pipeline != ds->bound_pipeline) {
            [enc setRenderPipelineState:pipeline];
            ds->bound_pipeline = pipeline;
        }
        [enc setScissorRect:(MTLScissorRect){(NSUInteger)x0, (NSUInteger)y0, (NSUInteger)(x1 - x0), (NSUInteger)(y1 - y0)}];
        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:(run_end - run_first) baseInstance:run_first];
    }
    return true;
}

// CE3 shade (`ZR_MTL_STEP_SHADE`): the program's fragment over the backdrop `source`, into `target` (the layer, cleared to transparent first). The vertex
// stage (`effect_vs`) reads its push block at vertex buffer 0 (frame, origin, size, local: the layer's size in points, so the quad covers the target,
// and the layer's origin relative to the owner's box). The fragment bindings are the interface the validator checked: the builtins at buffer 0 (std140,
// 48 bytes: zr_size (the box), zr_scale, zr_time, zr_origin, zr_target, zr_layer),
// the block at buffer 1, the backdrop at texture 0 and its sampler at sampler 0. zr_origin is the layer's origin in the backdrop (`ox`, `oy`, device
// pixels), zr_target the backdrop's size. A shade whose program has no pipeline is cleared and drawn nothing (its owner then reads as plain).
// CE6-2: `content` (the step's `end`, a group's source; nil for a shade with no content) is set 1 binding 1 of the program: texture 1 and its sampler
// at sampler 1 (spirv-cross `--msl-decoration-binding` keeps the binding as the index; `effect_program_gpu_test.zig` checks it by reflection). The
// content texture is the target's size: the program reads it at `(p - zr_layer.xy) / zr_layer.zw`.
// CE8a: `blur` (the step's `image`, the blurred backdrop, a layer-sized texture; nil = none) is set binding 2 and sampler 2 (`zr_backdropBlur`).
// CE8b: a group's pass with the content blur names its blurred content the same way, at binding `blur_slot` 3 (`zr_contentBlur`, sampler 3).
// A step whose source is its target reads no backdrop: the program draws its `w` x `h` box over what the target holds, at (`ox`, `oy`).
static bool fx6a_shade(ZrSurface *s, id<MTLCommandBuffer> cb, id<MTLTexture> source, id<MTLTexture> content, id<MTLTexture> blur, uint32_t blur_slot, id<MTLTexture> target, const zr_mtl_shade *shade, uint32_t w, uint32_t h, int32_t ox, int32_t oy, id<MTLTexture> image0, id<MTLTexture> image1) {
    ZrMtl *g = s->c;
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    const bool direct = source == target;
    rp.colorAttachments[0].texture = target;
    rp.colorAttachments[0].loadAction = direct ? MTLLoadActionLoad : MTLLoadActionClear;
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(0, 0, 0, 0);
    id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
    if (!enc) return false;
    id<MTLRenderPipelineState> pipeline = (__bridge id<MTLRenderPipelineState>)shade->pipeline;
    if (pipeline) {
        float scale = shade->scale > 0 ? shade->scale : 1;
        float frame[2] = {(float)target.width / scale, (float)target.height / scale};
        float size[2] = {direct ? (float)w / scale : frame[0], direct ? (float)h / scale : frame[1]};
        // frame, origin, size, local (the layer's origin relative to the box); zr_size is the box, zr_layer its layer (interface version 2)
        float push[8] = {frame[0], frame[1], direct ? (float)ox / scale : 0, direct ? (float)oy / scale : 0, size[0], size[1], shade->local[0], shade->local[1]};
        float builtins[12] = {shade->box[0], shade->box[1], scale, shade->time, (float)ox, (float)oy, (float)source.width, (float)source.height,
                              shade->local[0], shade->local[1], size[0], size[1]}; // zr_size, zr_scale, zr_time, zr_origin, zr_target, zr_layer
        [enc setRenderPipelineState:pipeline];
        [enc setViewport:(MTLViewport){0, 0, (double)target.width, (double)target.height, 0, 1}];
        [enc setVertexBytes:push length:sizeof push atIndex:0];
        [enc setFragmentBytes:builtins length:sizeof builtins atIndex:0];
        if (shade->words && shade->block) [enc setFragmentBytes:shade->block length:(NSUInteger)shade->words * 4 atIndex:1];
        if (!direct) [enc setFragmentTexture:source atIndex:0]; // a pass never samples what it draws into
        [enc setFragmentSamplerState:g->fx6a_sampler atIndex:0];
        if (content) {
            [enc setFragmentTexture:content atIndex:1];
            [enc setFragmentSamplerState:g->fx6a_sampler atIndex:1];
        }
        if (blur) {
            [enc setFragmentTexture:blur atIndex:blur_slot];
            [enc setFragmentSamplerState:g->fx6a_sampler atIndex:blur_slot];
        }
        // CE8c: the picture inputs at binding 4 and 5 (`zr_image0(uv)`, `zr_image1(uv)`), linear and clamped (`fx6a_sampler`).
        if (image0) {
            [enc setFragmentTexture:image0 atIndex:4];
            [enc setFragmentSamplerState:g->fx6a_sampler atIndex:4];
        }
        if (image1) {
            [enc setFragmentTexture:image1 atIndex:5];
            [enc setFragmentSamplerState:g->fx6a_sampler atIndex:5];
        }
        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
    }
    [enc endEncoding];
    return true;
}

// `w` x `h` threads (the part of `target` written). Reuses `*open_comp` (a serial `MTLComputeCommandEncoder`)
// across consecutive kernel dispatches so Metal tracks RAW texture hazards without encoder recreate overhead.

typedef struct {
    uint32_t pair_count;
    uint32_t vertical;
    uint32_t tint;
    uint32_t rgba;
    float pairs[32][2]; // [i] = {offset, weight}, pairs[0].x = 0.0 (center)
} FX6aGaussPaired;

static id<MTLComputePipelineState> fx6a_gauss_paired_pipe(ZrMtl *g) {
    os_unfair_lock_lock(&g->fx6a_lock);
    id<MTLComputePipelineState> p = g->fx6a_gauss_paired;
    if (!p && !g->fx6a_gauss_paired_tried) {
        g->fx6a_gauss_paired_tried = true;
        NSString *src =
            @"#include <metal_stdlib>\n"
            @"using namespace metal;\n"
            @"struct GP { uint pair_count; uint vertical; uint tint; uint rgba; float2 pairs[32]; };\n"
            @"kernel void fx6a_gauss_p(constant GP& g [[buffer(0)]],\n"
            @"  texture2d<float, access::write> dst [[texture(0)]],\n"
            @"  texture2d<float> src [[texture(1)]],\n"
            @"  uint2 p [[thread_position_in_grid]]) {\n"
            @"  uint2 ts = uint2(dst.get_width(), dst.get_height());\n"
            @"  if (p.x >= ts.x || p.y >= ts.y) return;\n"
            @"  constexpr sampler smp(coord::pixel, filter::linear, address::clamp_to_zero);\n"
            @"  float2 c = float2(p) + 0.5;\n"
            @"  float2 dir = g.vertical ? float2(0.0, 1.0) : float2(1.0, 0.0);\n"
            @"  float4 s0 = src.read(p, 0);\n"
            @"  float4 sum = g.tint ? (s0 * s0.w) : s0;\n"
            @"  float wsum = g.tint ? s0.w : 1.0;\n"
            @"  for (uint i = 1; i < g.pair_count; i++) {\n"
            @"    float2 ow = g.pairs[i];\n"
            @"    float w = ow.y;\n"
            @"    float4 sp = src.sample(smp, c + dir * ow.x);\n"
            @"    float4 sn = src.sample(smp, c - dir * ow.x);\n"
            @"    sum += (sp + sn) * w;\n"
            @"    wsum += g.tint ? ((sp.w + sn.w) * w) : (2.0 * w);\n"
            @"  }\n"
            @"  float4 res = wsum > 0.0 ? (sum / wsum) : float4(0.0);\n"
            @"  if (g.tint && g.vertical) {\n"
            @"    if (g.rgba == 553648127u) {\n"
            @"      res = float4(0.1254902035) + res * 0.8745098114;\n"
            @"    } else {\n"
            @"      float a = float(g.rgba >> 24) / 255.0;\n"
            @"      float3 rgb = float3(float(g.rgba & 255u), float((g.rgba >> 8) & 255u), float((g.rgba >> 16) & 255u)) / 255.0;\n"
            @"      res = float4(rgb * a, a) + res * (1.0 - a);\n"
            @"    }\n"
            @"  }\n"
            @"  dst.write(res, p);\n"
            @"}\n";
        NSError *e = nil;
        id<MTLLibrary> lib = [g->device newLibraryWithSource:src options:nil error:&e];
        id<MTLFunction> fn = lib ? [lib newFunctionWithName:@"fx6a_gauss_p"] : nil;
        if (fn) p = [g->device newComputePipelineStateWithFunction:fn error:&e];
        g->fx6a_gauss_paired = p;
    }
    os_unfair_lock_unlock(&g->fx6a_lock);
    return p;
}

static uint32_t fx6a_gauss_fill_pairs(ZrMtl *g, uint32_t radius, float sigma, float out_pairs[32][2]) {
    if (radius > 60) return 0;
    os_unfair_lock_lock(&g->fx6a_lock);
    if (g->fx6a_gauss_cache_r == radius && g->fx6a_gauss_cache_s == sigma && g->fx6a_gauss_cache_n > 0) {
        uint32_t n = g->fx6a_gauss_cache_n;
        memcpy(out_pairs, g->fx6a_gauss_cache_pairs, n * sizeof(float[2]));
        os_unfair_lock_unlock(&g->fx6a_lock);
        return n;
    }
    float w[65];
    w[0] = 1.0f;
    if (radius > 0 && sigma > 0.0f) {
        float inv = -0.5f / (sigma * sigma);
        for (uint32_t i = 1; i <= radius; i++) w[i] = expf((float)(i * i) * inv);
    }
    uint32_t n = 1;
    out_pairs[0][0] = 0.0f;
    out_pairs[0][1] = 1.0f;
    for (uint32_t i = 1; i <= radius && n < 32; i += 2) {
        if (i + 1 <= radius) {
            float wp = w[i] + w[i + 1];
            out_pairs[n][0] = (float)i + (wp > 0.0f ? w[i + 1] / wp : 0.0f);
            out_pairs[n][1] = wp;
        } else {
            out_pairs[n][0] = (float)i;
            out_pairs[n][1] = w[i];
        }
        n++;
    }
    g->fx6a_gauss_cache_r = radius;
    g->fx6a_gauss_cache_s = sigma;
    g->fx6a_gauss_cache_n = n;
    memcpy(g->fx6a_gauss_cache_pairs, out_pairs, n * sizeof(float[2]));
    os_unfair_lock_unlock(&g->fx6a_lock);
    return n;
}

static bool fx6a_compute(ZrMtl *g, id<MTLCommandBuffer> cb, id<MTLComputePipelineState> pipeline, id<MTLTexture> source, id<MTLTexture> target,
                         FX6aArgs args, uint32_t w, uint32_t h,
                         __strong id<MTLComputeCommandEncoder> *open_comp, __unsafe_unretained id<MTLComputePipelineState> *bound_pipe) {
    (void)g; // only fault injection needs the shared context
    if (source == target || !w || !h) return false;
    id<MTLComputeCommandEncoder> enc = *open_comp;
    if (!enc) {
#ifdef ZR_TEST_HOOKS
        if (atomic_load(&g->img_fault) & ZR_MTL_FAULT_COMPUTE_ENCODER) atomic_fetch_and(&g->img_fault, ~(uint32_t)ZR_MTL_FAULT_COMPUTE_ENCODER);
        else
#endif
            enc = [cb computeCommandEncoder];
        if (!enc) return false;
        *open_comp = enc;
        *bound_pipe = nil;
    }
    if (pipeline != *bound_pipe) {
        [enc setComputePipelineState:pipeline];
        *bound_pipe = pipeline;
    }
    [enc setTexture:target atIndex:0]; [enc setTexture:source atIndex:1];
    [enc setBytes:&args length:sizeof args atIndex:0];
    [enc dispatchThreads:MTLSizeMake(w, h, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
    return true;
}

// Retained backdrop layers. A material (kind 1) or a shade (kind 2) reads the canvas as the batches before it drew it, and its passes (the blur kernels, the
// program) are a function of that and of its own record: the effect, the shade's program, block and parameters, the target's size and clear colour, the
// glyph atlases, the pictures those batches sample, and what the layers before it published. When all of it is the frame's that drew the layer, the
// layer's result, kept in the scratch texture that frame wrote (pinned in its slot: `fx6a_pinned`), is published again and its passes are skipped; the
// canvas draws around it then join into one pass. Only the leading layers of a frame that read the canvas itself (groups may stand between them; not nested in a layer's source,
// no picture input) are kept: a later one's canvas holds the earlier composites, which repeat exactly when the earlier layers repeat. Every input is
// compared, nothing is declared, so a frame that changes anything a layer reads draws it.
typedef struct { const void *picture; uint32_t gen; uint16_t have, synthetic; } FX6aPicture;
_Static_assert(sizeof(FX6aPicture) == 16, "FX6a kept picture identity");

// A group of batches drawn aside and put back (an opacity, a mask, an edge that fades): it reads its own batches and nothing of the canvas.
// One with a program is none: the program may read the canvas and the time.
static bool fx6a_group(const zr_mtl_effect *e) { return e->kind == 0 || (e->kind == 3 && e->shade == UINT32_MAX); }

static bool fx6a_keep_kind(ZrSurface *s, const zr_mtl_effect *e) {
    if (e->kind == 1) return true;
    if (e->kind != 2 || e->shade >= s->nshades) return false;
    const zr_mtl_shade *sh = &s->shades[e->shade];
    return !sh->images[0] && !sh->images[1] && sh->words <= 64 && (sh->words == 0 || sh->block);
}

static bool fx6a_same_shade(const zr_mtl_shade *kept, const uint32_t *kept_block, const zr_mtl_shade *now) {
    return kept->pipeline == now->pipeline && kept->words == now->words && kept->scale == now->scale && kept->time == now->time &&
           kept->local[0] == now->local[0] && kept->local[1] == now->local[1] && kept->box[0] == now->box[0] && kept->box[1] == now->box[1] &&
           (kept->words == 0 || !memcmp(kept_block, now->block, (size_t)kept->words * 4));
}

// The pictures' identity of batch `b`: the texture object and the levels it has made (a level made later changes what a batch samples); a picture an
// effect publishes in this frame is that layer's, compared through the layer.
static FX6aPicture fx6a_picture_of(ZrSurface *s, const zr_mtl_batch *x, NSArray *pictures) {
    uint32_t image = x->image;
    if (!image) return (FX6aPicture){ 0 };
    for (uint32_t j = 0; j < s->effect_count; j++) if (s->effects[j].image == image) return (FX6aPicture){ .synthetic = 1 };
    id p = image <= pictures.count ? pictures[image - 1] : nil;
    if (![p isKindOfClass:ZrTexture.class]) return (FX6aPicture){ .synthetic = 2 };
    return (FX6aPicture){ .picture = (__bridge const void *)p, .gen = ((ZrTexture *)p)->gen, .have = (uint16_t)((ZrTexture *)p)->valid, .synthetic = 0 };
}

// Decides which layers of the frame publish their kept result (the returned bits) and records this frame's inputs for the next frame. `*eligible` gets
// the layers this frame keeps: a reused one stays pinned where it is, the others are pinned in this frame's slot once their passes are encoded
// (`fx6a_keep_commit`). Called before the steps, after the pictures are resolved; `instances` holds the frame's CPU-side instances.
static uint32_t fx6a_keep_plan(ZrSurface *s, uint32_t tw, uint32_t th, const zr_mtl_batch *batches, uint32_t nbatches, const void *instances,
                               uint32_t count, NSArray *pictures, const float clear[4], uint32_t *eligible) {
    ZrMtl *g = s->c;
    const size_t stride = g->stride;
    // Read the caller's CPU-cached `instances` rather than `s->instances[slot].contents`: the slot MTLBuffer is
    // MTLResourceCPUCacheModeWriteCombined, so CPU readback from it is uncached/slow.
    const uint8_t *inst = (const uint8_t *)instances;
    uint32_t keep = 0, groups = 0, end = 0, open_end = 0;
    for (uint32_t i = 0; i < s->effect_count && i < ZR_MTL_KEEP; i++) {
        const zr_mtl_effect *e = &s->effects[i];
        if (e->first < open_end || e->first > nbatches) break; // nested in a layer's source: the run ends
        if (fx6a_group(e)) { groups |= 1u << i; open_end = e->end; continue; }
        if (!fx6a_keep_kind(s, e)) break;
        keep |= 1u << i;
        end = e->first;
    }
    *eligible = keep;
    // The instances the batches below the last kept layer draw: every row a draw reads (its clip chain, its extension rows, a mask) was appended before
    // it or inside its batch, so the rows up to the end of the last of those batches.
    uint32_t rows = 0;
    for (uint32_t b = 0; b < end; b++) rows = MAX(rows, batches[b].first + batches[b].count);
    if (rows > count) rows = count;
    const uint64_t atlas = atomic_load(&g->atlas_gen);
    bool same = keep && s->keep_w == tw && s->keep_h == th && !memcmp(s->keep_clear, clear, sizeof s->keep_clear);
    const bool atlas_changed = s->keep_atlas_gen != atlas;
    // The kept prefix: the batches, their pictures, then the instance rows.
    const zr_mtl_batch *kb = (const zr_mtl_batch *)s->keep_prefix;
    const FX6aPicture *kp = s->keep_prefix ? (const FX6aPicture *)(s->keep_prefix + (size_t)s->keep_nbatches * sizeof *batches) : NULL;
    const uint8_t *ki = s->keep_prefix ? s->keep_prefix + (size_t)s->keep_nbatches * (sizeof *batches + sizeof(FX6aPicture)) : NULL;
    uint32_t reuse = 0, checked_batches = 0, checked_rows = 0;
    for (uint32_t i = 0; same && i < ZR_MTL_KEEP && (((keep | groups) >> i) & 1); i++) {
        const zr_mtl_effect *e = &s->effects[i];
        // A group is drawn every frame. The layers after it see what they saw when its record repeats: its batches are among those compared below.
        if ((groups >> i) & 1) {
            if (i >= s->keep_count || memcmp(&s->keep_effects[i], e, sizeof *e)) break;
            continue;
        }
        if (!s->keep_valid[i] || i >= s->keep_count || memcmp(&s->keep_effects[i], e, sizeof *e)) break;
        if (e->kind == 2 && !fx6a_same_shade(&s->keep_shades[i], s->keep_blocks[i], &s->shades[e->shade])) break;
        if (!s->scratch[s->keep_slot[i]][4 + 4 * i]) break;
        // The batches and rows below this layer that the layers before it did not compare.
        uint32_t layer_rows = 0;
        for (uint32_t b = 0; b < e->first; b++) layer_rows = MAX(layer_rows, batches[b].first + batches[b].count);
        if (layer_rows > count || e->first > s->keep_nbatches || layer_rows > s->keep_ninstances) break;
        if (e->first > checked_batches) {
            if (atlas_changed) {
                bool uses_atlas = false;
                for (uint32_t b = checked_batches; b < e->first; b++) {
                    if (!(batches[b].pclass & 0x80000000u) || (batches[b].pclass & 16u)) {
                        uses_atlas = true;
                        break;
                    }
                }
                if (uses_atlas) break;
            }
            if (memcmp(kb + checked_batches, batches + checked_batches, (size_t)(e->first - checked_batches) * sizeof *batches)) break;
            bool pictures_same = true;
            for (uint32_t b = checked_batches; b < e->first && pictures_same; b++) {
                FX6aPicture now = fx6a_picture_of(s, &batches[b], pictures);
                pictures_same = !memcmp(&now, &kp[b], sizeof now);
            }
            if (!pictures_same) break;
            checked_batches = e->first;
        }
        if (layer_rows > checked_rows) {
            if (memcmp(ki + (size_t)checked_rows * stride, inst + (size_t)checked_rows * stride, (size_t)(layer_rows - checked_rows) * stride)) break;
            checked_rows = layer_rows;
        }
        reuse |= 1u << i;
    }
    // This frame's inputs, for the next frame. A layer reused here was drawn from the same inputs, so the record stays true of its kept texture.
    if (reuse) {
        s->keep_miss = 0;
        s->keep_skip = 0;
    } else if (keep) {
        if (s->keep_miss < 100u) s->keep_miss++;
    }
    if (reuse != keep) {
        bool skip_copy = (!reuse && s->keep_miss >= 8u && ((++s->keep_skip) & 15u) != 0u);
        if (skip_copy) {
            *eligible = 0;
            os_unfair_lock_lock(&g->fx6a_lock);
            for (uint32_t i = 0; i < ZR_MTL_KEEP; i++) s->keep_valid[i] = false;
            os_unfair_lock_unlock(&g->fx6a_lock);
            return 0;
        }
        size_t bytes = (size_t)end * (sizeof *batches + sizeof(FX6aPicture)) + (size_t)rows * stride;
        if (bytes > s->keep_prefix_cap) {
            uint8_t *grown = realloc(s->keep_prefix, bytes);
            if (!grown) { keep = 0; reuse = 0; *eligible = 0; end = 0; rows = 0; }
            else { s->keep_prefix = grown; s->keep_prefix_cap = bytes; }
        }
        if (keep) {
            if (end) {
                memcpy(s->keep_prefix, batches, (size_t)end * sizeof *batches);
                FX6aPicture *pp = (FX6aPicture *)(s->keep_prefix + (size_t)end * sizeof *batches);
                for (uint32_t b = 0; b < end; b++) pp[b] = fx6a_picture_of(s, &batches[b], pictures);
            }
            if (rows) memcpy(s->keep_prefix + (size_t)end * (sizeof *batches + sizeof(FX6aPicture)), inst, (size_t)rows * stride);
        }
        s->keep_nbatches = end;
        s->keep_ninstances = rows;
        s->keep_w = tw;
        s->keep_h = th;
        memcpy(s->keep_clear, clear, sizeof s->keep_clear);
        s->keep_atlas_gen = atlas;
        s->keep_count = MIN(s->effect_count, ZR_MTL_KEEP);
        for (uint32_t i = 0; i < s->keep_count; i++) {
            s->keep_effects[i] = s->effects[i];
            if ((keep >> i) & 1 && s->effects[i].kind == 2) {
                const zr_mtl_shade *sh = &s->shades[s->effects[i].shade];
                s->keep_shades[i] = *sh;
                if (sh->words) memcpy(s->keep_blocks[i], sh->block, (size_t)sh->words * 4);
            }
        }
    }
    // The layers drawn this frame are not kept until their passes are encoded: their old texture is no longer pinned (the pool may give it out).
    os_unfair_lock_lock(&g->fx6a_lock);
    for (uint32_t i = 0; i < ZR_MTL_KEEP; i++) if (!((reuse >> i) & 1)) s->keep_valid[i] = false;
    os_unfair_lock_unlock(&g->fx6a_lock);
    if (reuse) atomic_fetch_add(&g->fx6a_kept, (uint64_t)__builtin_popcount(reuse));
    return reuse;
}

// The frame's passes are encoded: the layers it drew and keeps are pinned in its slot (after the slot is marked in flight, so a reclaim never sees the
// texture unpinned and free).
static void fx6a_keep_commit(ZrSurface *s, uint32_t slot, uint32_t eligible, uint32_t reuse) {
    os_unfair_lock_lock(&s->c->fx6a_lock);
    for (uint32_t i = 0; i < ZR_MTL_KEEP; i++)
        if (((eligible & ~reuse) >> i) & 1 && s->scratch[slot][4 + 4 * i]) { s->keep_valid[i] = true; s->keep_slot[i] = slot; }
    os_unfair_lock_unlock(&s->c->fx6a_lock);
}

// Resolves a logical scratch index `t` on its first write, aliasing dead non-published
// transient intermediates (`1+4i`, `2+4i`, `3+4i`, single NEED) from earlier effects with
// identical (w, h, budgeted) so hoisted multi-panel effects (e.g. frosted glass panels)
// reuse one transient pair instead of allocating one pair per panel.
static bool fx6a_resolve_target(ZrSurface *s, uint32_t slot, uint32_t step_idx, uint32_t t,
                                const uint32_t need_w[ZR_MTL_INDICES], const uint32_t need_h[ZR_MTL_INDICES],
                                const uint8_t need_budget[ZR_MTL_INDICES], const uint32_t last_use[ZR_MTL_INDICES],
                                uint16_t alias[ZR_MTL_INDICES], uint8_t phys_live[ZR_MTL_INDICES],
                                uint32_t phys_owner[ZR_MTL_INDICES], uint32_t phys_free_after[ZR_MTL_INDICES],
                                uint32_t phys_w[ZR_MTL_INDICES], uint32_t phys_h[ZR_MTL_INDICES],
                                uint8_t phys_budget[ZR_MTL_INDICES], uint32_t *out_phys, int *rc) {
    if (t >= ZR_MTL_INDICES) { *rc = ZR_MTL_INVALID; return false; }
    if (alias[t] != UINT16_MAX) {
        *out_phys = alias[t];
        return s->scratch[slot][*out_phys] != nil;
    }
    uint32_t w = need_w[t], h = need_h[t];
    if (w == 0 || h == 0) { *rc = ZR_MTL_INVALID; return false; }
    bool budgeted = need_budget[t] != 0u;
    uint32_t t_owner = (t - 1u) / 4u;
    uint32_t chosen = t;
    for (uint32_t p = 1u; p < ZR_MTL_INDICES; p++) {
        if (!phys_live[p]) continue;
        if (phys_owner[p] == t_owner) continue;
        if (phys_free_after[p] >= step_idx) continue;
        if (phys_w[p] != w || phys_h[p] != h || phys_budget[p] != need_budget[t]) continue;
        chosen = p;
        break;
    }
    if (!fx6a_texture(s, slot, chosen, w, h, budgeted, rc)) return false;
    alias[t] = (uint16_t)chosen;
    phys_live[chosen] = 1u;
    phys_owner[chosen] = t_owner;
    phys_free_after[chosen] = last_use[t];
    phys_w[chosen] = w;
    phys_h[chosen] = h;
    phys_budget[chosen] = need_budget[t];
    *out_phys = chosen;
    return true;
}

// The steps of the frame, in order (render/effect_plan.zig): `need` allocates a scratch texture (the canvas is the target's padded size), `draw`
// draws a batch range into one (the canvas clears to the frame's colour, a layer to transparent), `kernel` runs a compute pass, `publish` makes a
// layer's result a picture for the batches after it, and `present` composites the canvas into the drawable. Each encoder is ended before the next
// step reads what it wrote, as the walk ended them.
static id<MTLCommandBuffer> encode_fx6a(ZrSurface *s, uint32_t slot, id<MTLTexture> target, uint32_t tw, uint32_t th, const void *instances,
                                      uint32_t count, const zr_mtl_batch *batches, uint32_t nbatches, const zr_mtl_image *images,
                                      uint32_t nimages, const float clear[4], char *err, size_t err_cap, int *rc) {
    ZrMtl *g = s->c;
    id<MTLCommandBuffer> cb = nil;
    NSArray<ZrChange *> *changes = nil;
    NSMutableArray *pictures = nil;
    NSString *failure = @"FX6a invalid ordered effect plan";
    id<MTLRenderCommandEncoder> open = nil; // the draw pass left open for the next draw into the same target (`fx6a_draw`)
    FX6aDrawState draw_state = { nil, nil, false };
    id<MTLComputeCommandEncoder> open_comp = nil; // serial compute pass reused across consecutive kernels (`fx6a_compute`)
    __unsafe_unretained id<MTLComputePipelineState> bound_comp_pipe = nil;
    const zr_mtl_inst *inst_rows = (g->stride == sizeof(zr_mtl_inst)) ? (const zr_mtl_inst *)instances : NULL;
    uint32_t open_target = 0, eligible = 0, reuse = 0;
    int32_t open_x = 0, open_y = 0;
    const float zero[4]={0,0,0,0};
    *rc = ZR_MTL_FRAME;
    s->scratch_limit=0;
    s->fx6a_idle=0; // a frame with effects: the window's scratch is in use again (`fx6a_idle_frame`)
    if (s->effect_count > ZR_MTL_MAX_EFFECTS || s->effect_pad != 208 || s->nshades > ZR_MTL_MAX_SHADES) goto failed;
    // The plan's refusals, with the statuses the walk returned for them (the same texts). A refused plan has no steps: this comes first.
    switch (s->plan_refusal) {
        case ZR_MTL_PLAN_NONE: break;
        case ZR_MTL_PLAN_KERNEL: *rc=ZR_MTL_LIMIT; failure=@"FX6a source/sigma/kernel limit"; goto failed;
        case ZR_MTL_PLAN_SCRATCH: *rc=ZR_MTL_LIMIT; failure=@"FX6a per-frame scratch limit"; goto failed;
        case ZR_MTL_PLAN_SAMPLES: *rc=ZR_MTL_LIMIT; failure=@"FX6a kernel sample limit"; goto failed;
        default: goto failed;
    }
    if (s->effect_count && !s->nsteps) goto failed; // a plan with layers and no steps is malformed
    failure=@"FX6a pipeline unavailable";
    if (!fx6a_pipelines(g)) goto failed;
    failure=@"FX6a command buffer unavailable";
    cb = [g->queue commandBuffer];
    if (!cb) goto failed;
    failure=@"FX6a missing or deferred image source";
    // CE8c: a shade's image index names one of the frame's pictures (a bad one fails the frame before any picture is made).
    for (uint32_t k=0;k<s->nshades;k++) for (uint32_t j=0;j<2;j++) if (s->shades[k].images[j] > nimages) goto failed;
    bool any_real_img = false;
    for (uint32_t ii = 0; ii < nimages; ii++) {
        if (images[ii].key != 0 || images[ii].pixels != NULL) { any_real_img = true; break; }
    }
    if (any_real_img) {
        pictures = [resolve_pictures(g,cb,batches,nbatches,images,nimages,s->shades,s->nshades,&changes) mutableCopy];
    }
    if (!pictures && nimages) {
        // Nil means that no batch asked for a picture, not a failure: every effect of the frame is hidden and its batch was culled. Their steps
        // still publish into this list.
        pictures = [NSMutableArray arrayWithCapacity:nimages];
        for (uint32_t i=0;i<nimages;i++) [pictures addObject:NSNull.null];
    }
    // Only nonempty batches sample images; missing real inputs still refuse the whole frame.
    uint32_t deferred=0;
    for (uint32_t b=0;b<nbatches;b++) {
        uint32_t image=batches[b].image;
        if (!image || !batches[b].count) continue;
        bool synthetic=false;
        for (uint32_t j=0;j<s->effect_count;j++) if (s->effects[j].image==image) synthetic=true;
        if (synthetic) continue;
        id picture=pictures[image-1];
        if (picture == kDeferredPicture || [picture isKindOfClass:NSNumber.class]) { deferred++; continue; }
        if (![picture isKindOfClass:ZrTexture.class]) goto failed;
    }
    // CE8c: a shade's picture inputs are needed whole: one still waiting for the upload budget defers the frame (BUSY); one that could not be made
    // refuses the frame (the shade has no texture to read, as a batch with no picture would draw it wrong).
    for (uint32_t k=0;k<s->nshades;k++) for (uint32_t j=0;j<2;j++) {
        uint32_t image=s->shades[k].images[j];
        if (!image) continue;
        id picture=pictures[image-1];
        if (picture == kDeferredPicture || [picture isKindOfClass:NSNumber.class]) { deferred++; continue; }
        if (![picture isKindOfClass:ZrTexture.class]) goto failed;
    }
    if (deferred) {
        // Budget-limited upload preflight only: no target/draw work and no synchronous CPU wait.
        // Serial MTLCommandQueue orders mip uploads before the next frame; track failures asynchronously.
        profile_end(s->profile, g->profile.stage, 0, g->profile.start);
        {
            NSArray<NSNumber *> *filled = copy_change_keys(changes);
            dispatch_group_t group = g->cb_group;
            dispatch_group_enter(group);
            [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
                if (done.status == MTLCommandBufferStatusError) {
                    if (filled) {
                        [g->drop_lock lock];
                        [g->drop_keys addObjectsFromArray:filled];
                        atomic_store_explicit(&g->has_pic_work, 1u, memory_order_release);
                        [g->drop_lock unlock];
                    }
                    atomic_fetch_add(&g->img_frame_failures, 1);
                }
                dispatch_group_leave(group);
            }];
        }
        [cb commit];
        atomic_store(&g->img_last_deferred, deferred);
        *rc = ZR_MTL_BUSY;
        set_err(err, err_cap, failure);
        dispatch_semaphore_signal(s->slots);
        return nil;
    }
    if (s->gate) [cb encodeWaitForEvent:s->gate value:1];
    fx6a_unmark_all(s,slot);
    reuse = fx6a_keep_plan(s,tw,th,batches,nbatches,instances,count,pictures,clear,&eligible);
    uint32_t last_use[ZR_MTL_INDICES];
    uint32_t need_w[ZR_MTL_INDICES], need_h[ZR_MTL_INDICES];
    uint8_t need_budget[ZR_MTL_INDICES], need_count[ZR_MTL_INDICES], is_pub[ZR_MTL_INDICES];
    uint16_t alias[ZR_MTL_INDICES];
    uint32_t phys_owner[ZR_MTL_INDICES], phys_free_after[ZR_MTL_INDICES];
    uint32_t phys_w[ZR_MTL_INDICES], phys_h[ZR_MTL_INDICES];
    uint8_t phys_budget[ZR_MTL_INDICES], phys_live[ZR_MTL_INDICES];
    memset(last_use, 0, sizeof last_use);
    memset(need_w, 0, sizeof need_w);
    memset(need_h, 0, sizeof need_h);
    memset(need_budget, 0, sizeof need_budget);
    memset(need_count, 0, sizeof need_count);
    memset(is_pub, 0, sizeof is_pub);
    memset(phys_live, 0, sizeof phys_live);
    for (uint32_t idx = 0; idx < ZR_MTL_INDICES; idx++) alias[idx] = UINT16_MAX;
    for (uint32_t k = 0; k < s->nsteps; k++) {
        const zr_mtl_step *st = &s->steps[k];
        if (st->target >= ZR_MTL_INDICES || st->source >= ZR_MTL_INDICES) break;
        const uint32_t owner = st->target ? (st->target - 1u) / 4u : ZR_MTL_KEEP;
        const bool kept = owner < ZR_MTL_KEEP && ((reuse >> owner) & 1u) && st->kind != ZR_MTL_STEP_DRAW && st->kind != ZR_MTL_STEP_PRESENT;
        if (kept) continue;
        switch (st->kind) {
            case ZR_MTL_STEP_NEED:
                if (need_count[st->target] < 255u) need_count[st->target]++;
                break;
            case ZR_MTL_STEP_DRAW:
                last_use[st->target] = k;
                break;
            case ZR_MTL_STEP_KERNEL:
                last_use[st->source] = k;
                last_use[st->target] = k;
                break;
            case ZR_MTL_STEP_PUBLISH:
                is_pub[st->target] = 1u;
                last_use[st->target] = k;
                break;
            case ZR_MTL_STEP_SHADE:
                last_use[st->source] = k;
                last_use[st->target] = k;
                if (st->end && st->end < ZR_MTL_INDICES) last_use[st->end] = k;
                if (st->image && st->image < ZR_MTL_INDICES) last_use[st->image] = k;
                break;
            case ZR_MTL_STEP_PRESENT:
                last_use[0] = k;
                break;
            default:
                break;
        }
    }
    bool steps_ok = true;
    @try {
        for (uint32_t k = 0; k < s->nsteps; k++) {
            const zr_mtl_step *st = &s->steps[k];
            // Every scratch index a step names is inside the table (the plan's are; a bad one fails the frame before any texture is touched).
            if (st->target >= ZR_MTL_INDICES || st->source >= ZR_MTL_INDICES) { *rc = ZR_MTL_INVALID; steps_ok = false; break; }
            // A kept layer's steps (its textures, kernels, shade) are skipped; its publish names the kept texture.
            const uint32_t owner = st->target ? (st->target - 1) / 4 : ZR_MTL_KEEP;
            const bool kept = owner < ZR_MTL_KEEP && ((reuse >> owner) & 1) && st->kind != ZR_MTL_STEP_DRAW && st->kind != ZR_MTL_STEP_PRESENT;
            if (kept && st->kind != ZR_MTL_STEP_PUBLISH) continue;
            // A pass the step does not continue ends the open draw or compute encoder (`NEED`/`PUBLISH` touch no encoder).
            if (open && !(st->kind == ZR_MTL_STEP_DRAW && !(st->flag & 1) && st->target == open_target && st->args.x == open_x && st->args.y == open_y) &&
                st->kind != ZR_MTL_STEP_NEED && st->kind != ZR_MTL_STEP_PUBLISH) {
                [open endEncoding];
                open = nil;
            }
            if (open_comp && st->kind != ZR_MTL_STEP_KERNEL && st->kind != ZR_MTL_STEP_NEED && st->kind != ZR_MTL_STEP_PUBLISH) {
                [open_comp endEncoding];
                open_comp = nil;
                bound_comp_pipe = nil;
            }
            switch (st->kind) {
                case ZR_MTL_STEP_NEED: {
                    failure = @"FX6a retained context scratch limit";
                    uint32_t w = st->target == 0 ? tw : st->w;
                    uint32_t h = st->target == 0 ? th : st->h;
                    if (w == 0 || h == 0 || w > 16384 || h > 16384) { *rc = ZR_MTL_INVALID; failure = @"FX6a invalid texture size"; steps_ok = false; break; }
                    need_w[st->target] = w;
                    need_h[st->target] = h;
                    need_budget[st->target] = (st->flag != 0) ? 1u : 0u;
                    bool can_defer = (st->target != 0u) && ((st->target & 3u) != 0u) && !is_pub[st->target] && (need_count[st->target] == 1u);
                    if (!can_defer) {
                        if (!fx6a_texture(s, slot, st->target, w, h, st->flag != 0, rc)) { steps_ok = false; break; }
                        alias[st->target] = (uint16_t)st->target;
                    } else {
                        alias[st->target] = UINT16_MAX;
                    }
                    break;
                }
                case ZR_MTL_STEP_DRAW: {
                    // flag bit 1: the composite (the canvas's last draw, before present); bit 0: clear the target first.
                    failure = (st->flag & 2) ? @"FX6a final render/composite encoder unavailable" : @"FX6a render encoder unavailable";
                    // Fuse the final non-clearing canvas composite draw directly with PRESENT into one render pass on `target`.
                    if (!open && st->target == 0 && !(st->flag & 1) && k + 1 == s->nsteps - 1 &&
                        s->steps[k + 1].kind == ZR_MTL_STEP_PRESENT && alias[0] != UINT16_MAX) {
                        id<MTLTexture> canvas = s->scratch[slot][alias[0]];
                        if (!canvas || canvas.width != target.width || canvas.height != target.height || st->first > st->end || st->end > nbatches) { *rc = ZR_MTL_INVALID; failure = @"FX6a invalid draw step"; steps_ok = false; break; }
                        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
                        rp.colorAttachments[0].texture = target;
                        rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
                        rp.colorAttachments[0].storeAction = MTLStoreActionStore;
                        id<MTLRenderCommandEncoder> enc = [cb renderCommandEncoderWithDescriptor:rp];
                        if (!enc) { steps_ok = false; break; }
                        [enc setViewport:(MTLViewport){0, 0, (double)target.width, (double)target.height, 0, 1}];
                        [enc setRenderPipelineState:g->fx6a_copy];
                        [enc setFragmentTexture:canvas atIndex:0];
                        [enc setFragmentSamplerState:g->fx6a_copy_sampler atIndex:0];
                        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
                        const float push[4] = {(float)target.width, (float)target.height, (float)st->args.x, (float)st->args.y};
                        uint32_t bi = s->slot_inst[slot];
                        [enc setVertexBuffer:s->instances[bi] offset:0 atIndex:0];
                        [enc setFragmentBuffer:s->instances[bi] offset:0 atIndex:0];
                        [enc setVertexBytes:push length:sizeof push atIndex:1];
                        [enc setFragmentBytes:push length:sizeof push atIndex:1];
                        [enc setFragmentTexture:s->c->atlas[0] atIndex:14];
                        [enc setFragmentTexture:s->c->atlas[1] atIndex:15];
                        draw_state.bound_pipeline = nil;
                        draw_state.bound_picture = nil;
                        draw_state.image_slots_bound = false;
                        open = enc;
                        if (!fx6a_draw(s, cb, slot, target, st->args.x, st->args.y, inst_rows, count, batches, st->first, st->end, pictures, false, clear, &open, &draw_state)) { steps_ok = false; break; }
                        k++; // skip the fused PRESENT step
                        break;
                    }
                    uint32_t phys_dst = 0;
                    if (!fx6a_resolve_target(s, slot, k, st->target, need_w, need_h, need_budget, last_use,
                                             alias, phys_live, phys_owner, phys_free_after, phys_w, phys_h, phys_budget, &phys_dst, rc)) {
                        if (*rc == ZR_MTL_INVALID) failure = @"FX6a invalid draw step";
                        steps_ok = false;
                        break;
                    }
                    id<MTLTexture> dst = s->scratch[slot][phys_dst];
                    if (!dst || st->first > st->end || st->end > nbatches) { *rc = ZR_MTL_INVALID; failure = @"FX6a invalid draw step"; steps_ok = false; break; }
                    if (!fx6a_draw(s, cb, slot, dst, st->args.x, st->args.y, inst_rows, count, batches, st->first, st->end, pictures, (st->flag & 1) != 0, st->target == 0 ? clear : zero, &open, &draw_state)) { steps_ok = false; break; }
                    open_target = st->target; open_x = st->args.x; open_y = st->args.y;
                    break;
                }
                case ZR_MTL_STEP_KERNEL: {
                    failure = @"FX6a compute encoder unavailable";
                    uint32_t phys_src = alias[st->source];
                    uint32_t phys_dst = 0;
                    if (phys_src == UINT16_MAX ||
                        !fx6a_resolve_target(s, slot, k, st->target, need_w, need_h, need_budget, last_use,
                                             alias, phys_live, phys_owner, phys_free_after, phys_w, phys_h, phys_budget, &phys_dst, rc)) {
                        if (*rc == ZR_MTL_INVALID || phys_src == UINT16_MAX) { *rc = ZR_MTL_INVALID; failure = @"FX6a invalid kernel textures"; }
                        steps_ok = false;
                        break;
                    }
                    id<MTLTexture> src_tex = s->scratch[slot][phys_src];
                    id<MTLTexture> dst_tex = s->scratch[slot][phys_dst];
                    if (!src_tex || !dst_tex || phys_src == phys_dst || st->w == 0 || st->h == 0) { *rc = ZR_MTL_INVALID; failure = @"FX6a invalid kernel textures"; steps_ok = false; break; }
                    if (st->op == ZR_MTL_PASS_DOWN) {
                        if (st->args.d == 0 || st->args.d > 64) { *rc = ZR_MTL_INVALID; failure = @"FX6a invalid downsample factor"; steps_ok = false; break; }
                    } else if (st->op == ZR_MTL_PASS_GAUSSIAN) {
                        if (st->args.radius > 64 || (st->args.radius > 0 && (!isfinite(st->args.sigma) || st->args.sigma <= 0.0f))) { *rc = ZR_MTL_INVALID; failure = @"FX6a invalid gaussian kernel"; steps_ok = false; break; }
                    } else {
                        *rc = ZR_MTL_INVALID; failure = @"FX6a unknown kernel op"; steps_ok = false; break;
                    }
                    bool has_replace = false;
                    for (uint32_t rb = 0; rb < nbatches; rb++) { if (batches[rb].pclass & ZR_CLASS_REPLACE) { has_replace = true; break; } }
                    bool opaque_ok = !has_replace && s->nshades == 0 && (clear[3] >= 1.0f) && (!s->bound || s->bound.opaque);
                    if (st->op == ZR_MTL_PASS_GAUSSIAN && st->args.radius <= 60 && (st->args.tint == 0 || opaque_ok)) {
                        id<MTLComputePipelineState> ppipe = fx6a_gauss_paired_pipe(g);
                        if (ppipe) {
                            FX6aGaussPaired gp;
                            gp.pair_count = fx6a_gauss_fill_pairs(g, st->args.radius, st->args.sigma, gp.pairs);
                            gp.vertical = st->args.vertical;
                            gp.tint = st->args.tint;
                            gp.rgba = st->args.rgba;
                            if (gp.pair_count > 0 && src_tex != dst_tex && st->w && st->h) {
                                id<MTLComputeCommandEncoder> enc = open_comp;
                                if (!enc) { enc = [cb computeCommandEncoder]; if (!enc) { steps_ok = false; break; } open_comp = enc; bound_comp_pipe = nil; }
                                if (ppipe != bound_comp_pipe) { [enc setComputePipelineState:ppipe]; bound_comp_pipe = ppipe; }
                                [enc setTexture:dst_tex atIndex:0];
                                [enc setTexture:src_tex atIndex:1];
                                [enc setBytes:&gp length:(NSUInteger)(16u + gp.pair_count * 8u) atIndex:0];
                                [enc dispatchThreads:MTLSizeMake(st->w, st->h, 1) threadsPerThreadgroup:MTLSizeMake(8, 8, 1)];
                                break;
                            }
                        }
                    }
                    id<MTLComputePipelineState> pipeline = st->op == ZR_MTL_PASS_DOWN ? g->fx6a_down : g->fx6a_gaussian;
                    if (!fx6a_compute(g, cb, pipeline, src_tex, dst_tex, st->args, st->w, st->h, &open_comp, &bound_comp_pipe)) { steps_ok = false; break; }
                    break;
                }
                case ZR_MTL_STEP_PUBLISH: {
                    if (st->image == 0 || st->image > pictures.count) { *rc = ZR_MTL_INVALID; failure = @"FX6a publish image index out of bounds"; steps_ok = false; break; }
                    id<MTLTexture> pub_tex = kept ? s->scratch[s->keep_slot[owner]][st->target]
                                                  : (alias[st->target] != UINT16_MAX ? s->scratch[slot][alias[st->target]] : nil);
                    if (!pub_tex) { *rc = ZR_MTL_INVALID; failure = @"FX6a publish texture missing"; steps_ok = false; break; }
                    ZrTexture *result = [ZrTexture new];
                    result->levels[0] = pub_tex; result->have = result->valid = result->total = 1; result->w = st->w; result->h = st->h;
                    pictures[st->image - 1] = result;
                    break;
                }
                case ZR_MTL_STEP_SHADE: {
                    failure = @"FX6a shade encoder unavailable";
                    if (st->first >= s->nshades) { *rc = ZR_MTL_INVALID; steps_ok = false; break; }
                    if (st->end >= ZR_MTL_INDICES || (st->end && (st->end == st->target || st->end == st->source))) { *rc = ZR_MTL_INVALID; steps_ok = false; break; }
                    if (st->image >= ZR_MTL_INDICES || (st->image && (st->image == st->target || st->image == st->source || st->image == st->end))) { *rc = ZR_MTL_INVALID; steps_ok = false; break; }
                    uint32_t phys_src = alias[st->source];
                    uint32_t phys_dst = 0;
                    uint32_t phys_end = st->end ? alias[st->end] : 0;
                    uint32_t phys_img = st->image ? alias[st->image] : 0;
                    if (phys_src == UINT16_MAX || (st->end && phys_end == UINT16_MAX) || (st->image && phys_img == UINT16_MAX) ||
                        !fx6a_resolve_target(s, slot, k, st->target, need_w, need_h, need_budget, last_use,
                                             alias, phys_live, phys_owner, phys_free_after, phys_w, phys_h, phys_budget, &phys_dst, rc)) {
                        if (*rc == ZR_MTL_INVALID || phys_src == UINT16_MAX || (st->end && phys_end == UINT16_MAX) || (st->image && phys_img == UINT16_MAX)) {
                            *rc = ZR_MTL_INVALID;
                            failure = @"FX6a shade texture missing";
                        }
                        steps_ok = false;
                        break;
                    }
                    if ((st->end && (phys_end == phys_dst || phys_end == phys_src)) ||
                        (st->image && (phys_img == phys_dst || phys_img == phys_src || (st->end && phys_img == phys_end)))) {
                        *rc = ZR_MTL_INVALID;
                        failure = @"FX6a shade texture alias conflict";
                        steps_ok = false;
                        break;
                    }
                    id<MTLTexture> src_tex = s->scratch[slot][phys_src];
                    id<MTLTexture> dst_tex = s->scratch[slot][phys_dst];
                    id<MTLTexture> content_tex = st->end ? s->scratch[slot][phys_end] : nil;
                    id<MTLTexture> blur_tex = st->image ? s->scratch[slot][phys_img] : nil;
                    if (!src_tex || !dst_tex || (st->end && !content_tex) || (st->image && !blur_tex)) { *rc = ZR_MTL_INVALID; failure = @"FX6a shade texture missing"; steps_ok = false; break; }
                    const zr_mtl_shade *shade = &s->shades[st->first];
                    id<MTLTexture> image[2] = {nil, nil};
                    bool imgs_ok = true;
                    for (uint32_t j = 0; j < 2; j++) {
                        if (shade->images[j]) {
                            if (shade->images[j] > pictures.count || ![pictures[shade->images[j] - 1] isKindOfClass:ZrTexture.class]) {
                                imgs_ok = false;
                                break;
                            }
                            image[j] = ((ZrTexture *)pictures[shade->images[j] - 1])->levels[0];
                        }
                    }
                    if (!imgs_ok) { *rc = ZR_MTL_INVALID; failure = @"FX6a shade image input invalid"; steps_ok = false; break; }
                    if (!fx6a_shade(s, cb, src_tex, content_tex, blur_tex, (st->flag & ZR_MTL_SHADE_CONTENT_BLUR) ? 3u : 2u, dst_tex, shade, st->w, st->h, st->args.x, st->args.y, image[0], image[1])) { steps_ok = false; break; }
                    break;
                }
                case ZR_MTL_STEP_PRESENT: {
                    failure = @"FX6a final render/composite encoder unavailable";
                    id<MTLTexture> canvas = s->scratch[slot][0];
                    if (!canvas) { *rc = ZR_MTL_INVALID; failure = @"FX6a present canvas missing"; steps_ok = false; break; }
                    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
                    rp.colorAttachments[0].texture = target;
                    rp.colorAttachments[0].loadAction = MTLLoadActionDontCare;
                    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
                    id<MTLRenderCommandEncoder> final = [cb renderCommandEncoderWithDescriptor:rp];
                    if (!final) { steps_ok = false; break; }
                    [final setRenderPipelineState:g->fx6a_copy];
                    [final setFragmentTexture:canvas atIndex:0];
                    [final setFragmentSamplerState:g->fx6a_copy_sampler atIndex:0];
                    [final drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4];
                    [final endEncoding];
                    break;
                }
                default:
                    *rc = ZR_MTL_INVALID;
                    steps_ok = false;
                    break;
            }
            if (!steps_ok) break;
        }
    } @catch (NSException *ex) {
        if (open) { [open endEncoding]; open = nil; }
        if (open_comp) { [open_comp endEncoding]; open_comp = nil; }
        failure = ex.reason ?: @"FX6a Objective-C exception";
        *rc = ZR_MTL_FRAME;
        steps_ok = false;
    }
    if (!steps_ok) goto failed;
    if (open) { [open endEncoding]; open = nil; }
    if (open_comp) { [open_comp endEncoding]; open_comp = nil; }
    // The slot's textures this plan did not use stay in the slot's pool (`fx6a_texture`): the budget lets them go when it needs them, and a slot's
    // idle frames let all of them go (`fx6a_idle_frame`). Nothing here releases them: an in-flight command buffer still retains what it reads.
    s->last_slot=slot; s->next_slot=(slot+1)%ZR_MTL_FRAMES;
    // In flight from here (the caller commits on every path): its scratch is not let go for the budget until it completes. A frame a test gate holds
    // does not count as one the offscreen path may wait for.
    atomic_fetch_or(&s->fx6a_busy, 1u<<slot);
    fx6a_keep_commit(s, slot, eligible, reuse);
    bool counted=!s->gate;
    if (counted) { [g->fx6a_done lock]; g->fx6a_inflight++; [g->fx6a_done unlock]; }
    // Keep the block's ARC capture lifetime outside the shared failure path.
    {
        NSArray<NSNumber *> *filled = copy_change_keys(changes);
        PROFILE(zr_profile_sink profile=s->profile;
        if (profile.retain) profile.retain(profile.ctx);)
        dispatch_group_t group = g->cb_group;
        uint32_t fx_bi = s->slot_inst[slot];
        dispatch_group_enter(group);
        [cb addCompletedHandler:^(id<MTLCommandBuffer> done) {
            if (done.status==MTLCommandBufferStatusError) {
                atomic_fetch_add(&s->gpu_errors, 1);
                if (filled) {
                    [g->drop_lock lock];
                    [g->drop_keys addObjectsFromArray:filled];
                    [g->drop_lock unlock];
                }
                atomic_fetch_add(&g->img_frame_failures,1);
            }
            profile_completed(profile,done);
            if (done.GPUEndTime>done.GPUStartTime) atomic_store(&s->last_gpu_ns,(uint64_t)((done.GPUEndTime-done.GPUStartTime)*1e9));
            atomic_fetch_add(&s->completed,1);
            fx6a_completed(s, slot);
            if (counted) { [g->fx6a_done lock]; g->fx6a_inflight--; [g->fx6a_done broadcast]; [g->fx6a_done unlock]; }
            @synchronized(s) {
                if (s->completed_sink) atomic_fetch_add_explicit((_Atomic uint32_t *)s->completed_sink, 1, memory_order_release);
                if (s->notify) s->notify(s->notify_user);
            }
            atomic_fetch_and_explicit(&s->inst_busy, ~(1u << fx_bi), memory_order_release);
            dispatch_semaphore_signal(s->slots);
            dispatch_group_leave(group);
        }];
    }
    atomic_store(&g->img_last_deferred,0);
    *rc=ZR_MTL_OK;
    return cb;
failed:
    if (open) [open endEncoding];
    if (open_comp) [open_comp endEncoding];
    // What this frame recorded for its kept layers may name textures it did not draw: nothing is kept.
    os_unfair_lock_lock(&g->fx6a_lock);
    memset(s->keep_valid, 0, sizeof s->keep_valid);
    os_unfair_lock_unlock(&g->fx6a_lock);
    rollback(g,changes);
    if (s->scratch_limit==3) g->fx6a_busy_frames++;
    set_err(err,err_cap,*rc==ZR_MTL_NO_MEMORY?@"FX6a texture allocation failed":s->scratch_limit==2?@"FX6a retained context scratch limit":s->scratch_limit==3?@"FX6a context budget held by frames in flight":failure);
    atomic_fetch_and_explicit(&s->inst_busy, ~(1u << s->slot_inst[slot]), memory_order_release);
    dispatch_semaphore_signal(s->slots);
    return nil;
}
