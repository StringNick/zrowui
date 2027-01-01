// Direct3D 12 shader reflection helper.
// Pure C using private COM vtables and SDK-matching struct layouts so builds never require a C++ compiler or C++-only <d3d12shader.h>.
#include "d3d12_bridge.h"

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>
#include <unknwn.h>
#include <string.h>

// D3D_SHADER_INPUT_TYPE values (matching Windows SDK <d3dcommon.h>).
enum {
    ZR_D3D_SIT_CBUFFER = 0,
    ZR_D3D_SIT_TEXTURE = 2,
    ZR_D3D_SIT_SAMPLER = 3
};

// Exact struct layouts matching Windows SDK <d3d12shader.h>.
// All D3D_* enum fields are 32-bit ints in both MSVC and MinGW ABIs.
typedef struct ZrD3D12ShaderDesc {
    UINT Version;
    LPCSTR Creator;
    UINT Flags;
    UINT ConstantBuffers;
    UINT BoundResources;
    UINT InputParameters;
    UINT OutputParameters;
    UINT InstructionCount;
    UINT TempRegisterCount;
    UINT TempArrayCount;
    UINT DefCount;
    UINT DclCount;
    UINT TextureNormalInstructions;
    UINT TextureLoadInstructions;
    UINT TextureCompInstructions;
    UINT TextureBiasInstructions;
    UINT TextureGradientInstructions;
    UINT FloatInstructionCount;
    UINT IntInstructionCount;
    UINT UintInstructionCount;
    UINT StaticFlowControlCount;
    UINT DynamicFlowControlCount;
    UINT MacroInstructionCount;
    UINT ArrayInstructionCount;
    UINT CutInstructionCount;
    UINT EmitInstructionCount;
    int GSOutputTopology;
    UINT GSMaxOutputVertexCount;
    int InputPrimitive;
    UINT PatchConstantParameters;
    UINT cGSInstanceCount;
    UINT cControlPoints;
    int HSOutputPrimitive;
    int HSPartitioning;
    int TessellatorDomain;
    UINT cBarrierInstructions;
    UINT cInterlockedInstructions;
    UINT cTextureStoreInstructions;
} ZrD3D12ShaderDesc;

typedef struct ZrD3D12ShaderBufferDesc {
    LPCSTR Name;
    int Type;
    UINT Variables;
    UINT Size;
    UINT uFlags;
} ZrD3D12ShaderBufferDesc;

typedef struct ZrD3D12ShaderInputBindDesc {
    LPCSTR Name;
    int Type;
    UINT BindPoint;
    UINT BindCount;
    UINT uFlags;
    int ReturnType;
    int Dimension;
    UINT NumSamples;
    UINT Space;
    UINT uID;
} ZrD3D12ShaderInputBindDesc;

// Private pure-C COM vtables (exact Windows SDK slot order).
typedef struct ZrD3D12ShaderReflectionConstantBuffer ZrD3D12ShaderReflectionConstantBuffer;
typedef struct ZrD3D12ShaderReflection ZrD3D12ShaderReflection;

// ID3D12ShaderReflectionConstantBuffer does NOT inherit from IUnknown; pointers are borrowed from ID3D12ShaderReflection.
typedef struct ZrD3D12ShaderReflectionConstantBufferVtbl {
    // ID3D12ShaderReflectionConstantBuffer (slots 0..2)
    HRESULT (STDMETHODCALLTYPE *GetDesc)(ZrD3D12ShaderReflectionConstantBuffer *self, ZrD3D12ShaderBufferDesc *desc);
    void * (STDMETHODCALLTYPE *GetVariableByIndex)(ZrD3D12ShaderReflectionConstantBuffer *self, UINT index);
    void * (STDMETHODCALLTYPE *GetVariableByName)(ZrD3D12ShaderReflectionConstantBuffer *self, LPCSTR name);
} ZrD3D12ShaderReflectionConstantBufferVtbl;

struct ZrD3D12ShaderReflectionConstantBuffer {
    const ZrD3D12ShaderReflectionConstantBufferVtbl *lpVtbl;
};

typedef struct ZrD3D12ShaderReflectionVtbl {
    // IUnknown (slots 0..2)
    HRESULT (STDMETHODCALLTYPE *QueryInterface)(ZrD3D12ShaderReflection *self, REFIID riid, void **ppv);
    ULONG (STDMETHODCALLTYPE *AddRef)(ZrD3D12ShaderReflection *self);
    ULONG (STDMETHODCALLTYPE *Release)(ZrD3D12ShaderReflection *self);
    // ID3D12ShaderReflection (slots 3..6)
    HRESULT (STDMETHODCALLTYPE *GetDesc)(ZrD3D12ShaderReflection *self, ZrD3D12ShaderDesc *desc);
    ZrD3D12ShaderReflectionConstantBuffer * (STDMETHODCALLTYPE *GetConstantBufferByIndex)(ZrD3D12ShaderReflection *self, UINT index);
    ZrD3D12ShaderReflectionConstantBuffer * (STDMETHODCALLTYPE *GetConstantBufferByName)(ZrD3D12ShaderReflection *self, LPCSTR name);
    HRESULT (STDMETHODCALLTYPE *GetResourceBindingDesc)(ZrD3D12ShaderReflection *self, UINT index, ZrD3D12ShaderInputBindDesc *desc);
} ZrD3D12ShaderReflectionVtbl;

struct ZrD3D12ShaderReflection {
    const ZrD3D12ShaderReflectionVtbl *lpVtbl;
};

void zr_d3d12_reflect_bindings_impl(
    void *refl_raw,
    zr_d3d12_effect_binding *out,
    uint32_t cap,
    uint32_t *out_count
) {
    if (out_count) *out_count = 0;
    if (!refl_raw) return;
    ZrD3D12ShaderReflection *refl = (ZrD3D12ShaderReflection *)refl_raw;
    ZrD3D12ShaderDesc sd;
    memset(&sd, 0, sizeof(sd));
    if (FAILED(refl->lpVtbl->GetDesc(refl, &sd))) {
        refl->lpVtbl->Release(refl);
        return;
    }
    uint32_t count = sd.BoundResources;
    if (out_count) *out_count = count;
    uint32_t n = count < cap ? count : cap;
    for (uint32_t i = 0; i < n; i++) {
        zr_d3d12_effect_binding *dst = &out[i];
        memset(dst, 0, sizeof(*dst));
        dst->type = ZR_D3D12_BINDING_OTHER;
        ZrD3D12ShaderInputBindDesc bd;
        memset(&bd, 0, sizeof(bd));
        if (FAILED(refl->lpVtbl->GetResourceBindingDesc(refl, i, &bd))) continue;
        dst->index = bd.BindPoint;
        if (bd.Type == ZR_D3D_SIT_CBUFFER) {
            dst->type = ZR_D3D12_BINDING_BUFFER;
            if (bd.Name) {
                ZrD3D12ShaderReflectionConstantBuffer *cb = refl->lpVtbl->GetConstantBufferByName(refl, bd.Name);
                if (cb) {
                    ZrD3D12ShaderBufferDesc cbd;
                    memset(&cbd, 0, sizeof(cbd));
                    if (SUCCEEDED(cb->lpVtbl->GetDesc(cb, &cbd))) {
                        dst->size = cbd.Size;
                    }
                }
            }
        } else if (bd.Type == ZR_D3D_SIT_TEXTURE) {
            dst->type = ZR_D3D12_BINDING_TEXTURE;
        } else if (bd.Type == ZR_D3D_SIT_SAMPLER) {
            dst->type = ZR_D3D12_BINDING_SAMPLER;
        }
        if (bd.Name) {
            size_t nl = strlen(bd.Name);
            if (nl >= sizeof(dst->name)) nl = sizeof(dst->name) - 1;
            memcpy(dst->name, bd.Name, nl);
        }
    }
    refl->lpVtbl->Release(refl);
}

#else

void zr_d3d12_reflect_bindings_impl(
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
