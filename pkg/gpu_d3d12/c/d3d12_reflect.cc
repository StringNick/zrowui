// Direct3D 12 shader reflection helper.
// Compiled as C++ because the Microsoft Windows SDK's <d3d12shader.h> exposes C++-only interfaces.
#include "d3d12_bridge.h"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <d3d12shader.h>
#include <string.h>

extern "C" void zr_d3d12_reflect_bindings_impl(
    void *refl_raw,
    zr_d3d12_effect_binding *out,
    uint32_t cap,
    uint32_t *out_count
) {
    if (out_count) *out_count = 0;
    if (!refl_raw) return;
    ID3D12ShaderReflection *refl = reinterpret_cast<ID3D12ShaderReflection *>(refl_raw);
    D3D12_SHADER_DESC sd;
    memset(&sd, 0, sizeof(sd));
    if (FAILED(refl->GetDesc(&sd))) {
        refl->Release();
        return;
    }
    uint32_t count = sd.BoundResources;
    if (out_count) *out_count = count;
    uint32_t n = count < cap ? count : cap;
    for (uint32_t i = 0; i < n; i++) {
        D3D12_SHADER_INPUT_BIND_DESC bd;
        memset(&bd, 0, sizeof(bd));
        if (FAILED(refl->GetResourceBindingDesc(i, &bd))) continue;
        zr_d3d12_effect_binding *dst = &out[i];
        memset(dst, 0, sizeof(*dst));
        dst->index = bd.BindPoint;
        if (bd.Type == D3D_SIT_CBUFFER) {
            dst->type = ZR_D3D12_BINDING_BUFFER;
            ID3D12ShaderReflectionConstantBuffer *cb = refl->GetConstantBufferByName(bd.Name);
            if (cb) {
                D3D12_SHADER_BUFFER_DESC cbd;
                memset(&cbd, 0, sizeof(cbd));
                if (SUCCEEDED(cb->GetDesc(&cbd))) {
                    dst->size = cbd.Size;
                }
            }
        } else if (bd.Type == D3D_SIT_TEXTURE) {
            dst->type = ZR_D3D12_BINDING_TEXTURE;
        } else if (bd.Type == D3D_SIT_SAMPLER) {
            dst->type = ZR_D3D12_BINDING_SAMPLER;
        } else {
            dst->type = ZR_D3D12_BINDING_OTHER;
        }
        if (bd.Name) {
            size_t nl = strlen(bd.Name);
            if (nl >= sizeof(dst->name)) nl = sizeof(dst->name) - 1;
            memcpy(dst->name, bd.Name, nl);
        }
    }
    refl->Release();
}

#else

extern "C" void zr_d3d12_reflect_bindings_impl(
    void *refl_raw,
    zr_d3d12_effect_binding *out,
    uint32_t cap,
    uint32_t *out_count
) {
    (void)refl_raw;
    (void)out;
    (void)cap;
    if (out_count) *out_count = 0;
}

#endif
