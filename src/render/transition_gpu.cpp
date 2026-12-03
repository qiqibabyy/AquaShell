#include "transition_gpu.h"
#include "render.h"
#include "../core/log.h"

#include <d3d11.h>
#include <dxgi1_2.h>
#include <dcomp.h>
#include <dwmapi.h>
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#ifndef PW_RENDERFULLCONTENT
#define PW_RENDERFULLCONTENT 0x00000002u
#endif

namespace {

typedef HRESULT (WINAPI *PFN_D3DCompile)(
    LPCVOID pSrcData,
    SIZE_T SrcDataSize,
    LPCSTR pSourceName,
    const D3D_SHADER_MACRO *pDefines,
    ID3DInclude *pInclude,
    LPCSTR pEntrypoint,
    LPCSTR pTarget,
    UINT Flags1,
    UINT Flags2,
    ID3DBlob **ppCode,
    ID3DBlob **ppErrorMsgs);

template <typename T>
static inline void safe_release(T *&ptr)
{
    if (ptr) {
        ptr->Release();
        ptr = nullptr;
    }
}

struct Vertex {
    float x;
    float y;
    float u;
    float v;
    float row_w;
};

struct Constants {
    float viewport_w;
    float viewport_h;
    float mesh_h;
    float opacity;
    float corner_radius;
    float border_alpha;
    float horizontal;
    float pad1;
};

static const char k_hlsl_source[] =
    "cbuffer CB : register(b0) {\n"
    "    float2 viewport_size;\n"
    "    float mesh_h;\n"
    "    float opacity;\n"
    "    float corner_radius;\n"
    "    float border_alpha;\n"
    "    float horizontal;\n"
    "    float pad1;\n"
    "};\n"
    "struct VSIn {\n"
    "    float2 pos : POSITION;\n"
    "    float2 uv : TEXCOORD0;\n"
    "    float row_w : TEXCOORD1;\n"
    "};\n"
    "struct PSIn {\n"
    "    float4 pos : SV_POSITION;\n"
    "    float2 uv : TEXCOORD0;\n"
    "    float row_w : TEXCOORD1;\n"
    "};\n"
    "PSIn vs_main(VSIn i) {\n"
    "    PSIn o;\n"
    "    float2 ndc = (i.pos / viewport_size) * 2.0 - 1.0;\n"
    "    o.pos = float4(ndc.x, -ndc.y, 0.0, 1.0);\n"
    "    o.uv = i.uv;\n"
    "    o.row_w = i.row_w;\n"
    "    return o;\n"
    "}\n"
    "Texture2D tex0 : register(t0);\n"
    "SamplerState samp0 : register(s0);\n"
    "float4 ps_main(PSIn i) : SV_TARGET {\n"
    "    float4 src = tex0.Sample(samp0, i.uv);\n"
    "    float rw = max(i.row_w, 1.0);\n"
    "    float mh = max(mesh_h, 1.0);\n"
    "    float2 sz = horizontal > 0.5 ? float2(mh, rw) : float2(rw, mh);\n"
    "    float2 half_sz = sz * 0.5;\n"
    "    float2 p = (i.uv - 0.5) * sz;\n"
    "    float r = min(corner_radius, min(half_sz.x, half_sz.y));\n"
    "    float2 q = abs(p) - (half_sz - float2(r, r));\n"
    "    float sdf = length(max(q, 0.0)) + min(max(q.x, q.y), 0.0) - r;\n"
    "    float aa = max(0.75, fwidth(sdf));\n"
    "    float mask = saturate(0.5 - sdf / aa);\n"
    "    float rim = smoothstep(-1.45, -0.35, sdf) * mask * border_alpha;\n"
    "    float out_a = saturate((src.a * mask + rim * (1.0 - src.a * mask)) * opacity);\n"
    "    float3 out_rgb = (src.rgb * mask + float3(1.0, 1.0, 1.0) * rim) * opacity;\n"
    "    return float4(out_rgb, out_a);\n"
    "}\n";

static struct {
    BOOL initialized;
    BOOL failed;
    HMODULE compiler_mod;
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11InputLayout *layout;
    ID3D11Buffer *vb;
    ID3D11Buffer *ib;
    ID3D11Buffer *cb;
    ID3D11SamplerState *sampler;
    ID3D11BlendState *blend;
    ID3D11RasterizerState *raster;
} g_pipe;

static void release_pipeline(void)
{
    safe_release(g_pipe.raster);
    safe_release(g_pipe.blend);
    safe_release(g_pipe.sampler);
    safe_release(g_pipe.cb);
    safe_release(g_pipe.ib);
    safe_release(g_pipe.vb);
    safe_release(g_pipe.layout);
    safe_release(g_pipe.ps);
    safe_release(g_pipe.vs);
    if (g_pipe.compiler_mod) {
        FreeLibrary(g_pipe.compiler_mod);
        g_pipe.compiler_mod = nullptr;
    }
    g_pipe.initialized = FALSE;
    g_pipe.failed = FALSE;
}

static BOOL ensure_pipeline(ID3D11Device *dev)
{
    if (g_pipe.initialized) return TRUE;
    if (g_pipe.failed || !dev) return FALSE;

    if (!g_pipe.compiler_mod) {
        g_pipe.compiler_mod = LoadLibraryW(L"d3dcompiler_47.dll");
    }
    PFN_D3DCompile compile_fn = g_pipe.compiler_mod
        ? reinterpret_cast<PFN_D3DCompile>(
              reinterpret_cast<void *>(GetProcAddress(g_pipe.compiler_mod, "D3DCompile")))
        : nullptr;
    if (!compile_fn) {
        as_log_warn("Transition GPU: d3dcompiler_47.dll unavailable");
        g_pipe.failed = TRUE;
        return FALSE;
    }

    ID3DBlob *vs_blob = nullptr;
    ID3DBlob *ps_blob = nullptr;
    ID3DBlob *err_blob = nullptr;
    const SIZE_T src_len = sizeof(k_hlsl_source) - 1;
    HRESULT hr = compile_fn(k_hlsl_source, src_len, "transition", nullptr, nullptr,
        "vs_main", "vs_4_0", 0, 0, &vs_blob, &err_blob);
    if (FAILED(hr) || !vs_blob) {
        as_log_warn("Transition GPU: VS compile failed hr=0x%08lX", (unsigned long)hr);
        safe_release(err_blob);
        safe_release(vs_blob);
        g_pipe.failed = TRUE;
        return FALSE;
    }
    safe_release(err_blob);

    hr = compile_fn(k_hlsl_source, src_len, "transition", nullptr, nullptr,
        "ps_main", "ps_4_0", 0, 0, &ps_blob, &err_blob);
    if (FAILED(hr) || !ps_blob) {
        as_log_warn("Transition GPU: PS compile failed hr=0x%08lX", (unsigned long)hr);
        safe_release(err_blob);
        safe_release(ps_blob);
        safe_release(vs_blob);
        g_pipe.failed = TRUE;
        return FALSE;
    }
    safe_release(err_blob);

    hr = dev->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr, &g_pipe.vs);
    if (SUCCEEDED(hr)) {
        hr = dev->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(), nullptr, &g_pipe.ps);
    }

    static const D3D11_INPUT_ELEMENT_DESC k_elements[] = {
        { "POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 0, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, 8, D3D11_INPUT_PER_VERTEX_DATA, 0 },
        { "TEXCOORD", 1, DXGI_FORMAT_R32_FLOAT,    0, 16, D3D11_INPUT_PER_VERTEX_DATA, 0 },
    };
    if (SUCCEEDED(hr)) {
        hr = dev->CreateInputLayout(k_elements, ARRAYSIZE(k_elements),
            vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), &g_pipe.layout);
    }
    safe_release(vs_blob);
    safe_release(ps_blob);

    if (SUCCEEDED(hr)) {
        D3D11_BUFFER_DESC vbd = {};
        vbd.ByteWidth = (UINT)(sizeof(Vertex) * (AS_TRANSITION_MAX_ROWS + 1) * 2);
        vbd.Usage = D3D11_USAGE_DEFAULT;
        vbd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        hr = dev->CreateBuffer(&vbd, nullptr, &g_pipe.vb);
    }

    if (SUCCEEDED(hr)) {
        uint16_t indices[AS_TRANSITION_MAX_ROWS * 6];
        for (int r = 0; r < AS_TRANSITION_MAX_ROWS; r++) {
            uint16_t v0 = (uint16_t)(r * 2);
            uint16_t v1 = (uint16_t)(v0 + 1);
            uint16_t v2 = (uint16_t)(v0 + 2);
            uint16_t v3 = (uint16_t)(v0 + 3);
            indices[r * 6 + 0] = v0;
            indices[r * 6 + 1] = v1;
            indices[r * 6 + 2] = v2;
            indices[r * 6 + 3] = v2;
            indices[r * 6 + 4] = v1;
            indices[r * 6 + 5] = v3;
        }
        D3D11_BUFFER_DESC ibd = {};
        ibd.ByteWidth = sizeof(indices);
        ibd.Usage = D3D11_USAGE_IMMUTABLE;
        ibd.BindFlags = D3D11_BIND_INDEX_BUFFER;
        D3D11_SUBRESOURCE_DATA init = { indices, 0, 0 };
        hr = dev->CreateBuffer(&ibd, &init, &g_pipe.ib);
    }

    if (SUCCEEDED(hr)) {
        D3D11_BUFFER_DESC cbd = {};
        cbd.ByteWidth = sizeof(Constants);
        cbd.Usage = D3D11_USAGE_DEFAULT;
        cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        hr = dev->CreateBuffer(&cbd, nullptr, &g_pipe.cb);
    }

    if (SUCCEEDED(hr)) {
        D3D11_SAMPLER_DESC sd = {};
        sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
        sd.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
        sd.MaxLOD = D3D11_FLOAT32_MAX;
        hr = dev->CreateSamplerState(&sd, &g_pipe.sampler);
    }

    if (SUCCEEDED(hr)) {
        D3D11_BLEND_DESC bd = {};
        bd.RenderTarget[0].BlendEnable = TRUE;
        bd.RenderTarget[0].SrcBlend = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
        bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
        bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
        bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
        hr = dev->CreateBlendState(&bd, &g_pipe.blend);
    }

    if (SUCCEEDED(hr)) {
        D3D11_RASTERIZER_DESC rd = {};
        rd.FillMode = D3D11_FILL_SOLID;
        rd.CullMode = D3D11_CULL_NONE;
        rd.DepthClipEnable = FALSE;
        hr = dev->CreateRasterizerState(&rd, &g_pipe.raster);
    }

    if (FAILED(hr)) {
        as_log_warn("Transition GPU: pipeline creation failed hr=0x%08lX", (unsigned long)hr);
        release_pipeline();
        g_pipe.failed = TRUE;
        return FALSE;
    }

    g_pipe.initialized = TRUE;
    return TRUE;
}

static BOOL pixels_have_content(const uint32_t *pixels, int stride_px, int w, int h)
{
    if (!pixels || w <= 0 || h <= 0) return FALSE;
    for (int gy = 1; gy <= 5; gy++) {
        int y = (h * gy) / 6;
        if (y >= h) y = h - 1;
        const uint32_t *row = pixels + (size_t)y * (size_t)stride_px;
        for (int gx = 1; gx <= 5; gx++) {
            int x = (w * gx) / 6;
            if (x >= w) x = w - 1;
            if ((row[x] & 0x00FFFFFFu) != 0) return TRUE;
        }
    }
    return FALSE;
}

static AsTransitionTexture *upload_pbgra_texture(const uint32_t *src, int src_stride_px,
    int w, int h, BOOL force_opaque);

} // namespace

struct AsTransitionGpu {
    HWND hwnd;
    ID3D11Device *d3d_device;
    ID3D11DeviceContext *d3d_context;
    IDXGIDevice *dxgi_device;
    IDCompositionDevice *dcomp_device;
    IDCompositionTarget *target;
    IDCompositionVisual *visual;
    IDXGISwapChain1 *swap_chain;
    ID3D11RenderTargetView *rtv;
    int width;
    int height;
    BOOL visual_bound;
};

struct AsTransitionTexture {
    ID3D11Texture2D *texture;
    ID3D11ShaderResourceView *srv;
    int width;
    int height;
};

namespace {

static BOOL rebuild_rtv(AsTransitionGpu *gpu)
{
    safe_release(gpu->rtv);
    if (!gpu->swap_chain) return FALSE;
    ID3D11Texture2D *back = nullptr;
    HRESULT hr = gpu->swap_chain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void **)&back);
    if (FAILED(hr) || !back) return FALSE;
    hr = gpu->d3d_device->CreateRenderTargetView(back, nullptr, &gpu->rtv);
    back->Release();
    return SUCCEEDED(hr);
}

static AsTransitionTexture *upload_pbgra_texture(const uint32_t *src, int src_stride_px,
    int w, int h, BOOL force_opaque)
{
    if (!src || w <= 0 || h <= 0) return nullptr;
    void *d3d_dev_v = nullptr, *d3d_ctx_v = nullptr;
    if (!as_render_get_gpu_handles(&d3d_dev_v, &d3d_ctx_v, nullptr, nullptr)) return nullptr;
    ID3D11Device *dev = (ID3D11Device *)d3d_dev_v;
    ID3D11DeviceContext *ctx = (ID3D11DeviceContext *)d3d_ctx_v;

    /* Downsample very large (>1920px) captures 2x2 on CPU to keep VRAM lean and upload < 1.5 ms. */
    int dst_w = w;
    int dst_h = h;
    BOOL halve = (w > 1920 || h > 1200) && w >= 4 && h >= 4;
    if (halve) {
        dst_w = w / 2;
        dst_h = h / 2;
    }

    size_t count = (size_t)dst_w * (size_t)dst_h;
    uint32_t *packed = (uint32_t *)malloc(count * sizeof(uint32_t));
    if (!packed) return nullptr;

    if (halve) {
        for (int y = 0; y < dst_h; y++) {
            const uint32_t *r0 = src + (size_t)(y * 2) * (size_t)src_stride_px;
            const uint32_t *r1 = src + (size_t)(y * 2 + 1) * (size_t)src_stride_px;
            uint32_t *out = packed + (size_t)y * (size_t)dst_w;
            for (int x = 0; x < dst_w; x++) {
                uint32_t p00 = r0[x * 2];
                uint32_t p01 = r0[x * 2 + 1];
                uint32_t p10 = r1[x * 2];
                uint32_t p11 = r1[x * 2 + 1];
                uint32_t b = ((p00 & 0xFFu) + (p01 & 0xFFu) + (p10 & 0xFFu) + (p11 & 0xFFu) + 2u) >> 2;
                uint32_t g = (((p00 >> 8) & 0xFFu) + ((p01 >> 8) & 0xFFu) +
                              ((p10 >> 8) & 0xFFu) + ((p11 >> 8) & 0xFFu) + 2u) >> 2;
                uint32_t r = (((p00 >> 16) & 0xFFu) + ((p01 >> 16) & 0xFFu) +
                              ((p10 >> 16) & 0xFFu) + ((p11 >> 16) & 0xFFu) + 2u) >> 2;
                uint32_t a = force_opaque ? 0xFFu
                    : ((((p00 >> 24) & 0xFFu) + ((p01 >> 24) & 0xFFu) +
                        ((p10 >> 24) & 0xFFu) + ((p11 >> 24) & 0xFFu) + 2u) >> 2);
                out[x] = b | (g << 8) | (r << 16) | (a << 24);
            }
        }
    } else if (force_opaque) {
        for (int y = 0; y < dst_h; y++) {
            const uint32_t *in = src + (size_t)y * (size_t)src_stride_px;
            uint32_t *out = packed + (size_t)y * (size_t)dst_w;
            for (int x = 0; x < dst_w; x++) {
                out[x] = in[x] | 0xFF000000u;
            }
        }
    } else {
        for (int y = 0; y < dst_h; y++) {
            memcpy(packed + (size_t)y * (size_t)dst_w,
                src + (size_t)y * (size_t)src_stride_px, (size_t)dst_w * sizeof(uint32_t));
        }
    }

    D3D11_TEXTURE2D_DESC td = {};
    td.Width = (UINT)dst_w;
    td.Height = (UINT)dst_h;
    td.MipLevels = 0;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    td.MiscFlags = D3D11_RESOURCE_MISC_GENERATE_MIPS;

    ID3D11Texture2D *tex = nullptr;
    HRESULT hr = dev->CreateTexture2D(&td, nullptr, &tex);
    if (FAILED(hr) || !tex) {
        free(packed);
        return nullptr;
    }

    ctx->UpdateSubresource(tex, 0, nullptr, packed, (UINT)(dst_w * 4), 0);
    free(packed);

    D3D11_SHADER_RESOURCE_VIEW_DESC srvd = {};
    srvd.Format = td.Format;
    srvd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvd.Texture2D.MostDetailedMip = 0;
    srvd.Texture2D.MipLevels = (UINT)-1;

    ID3D11ShaderResourceView *srv = nullptr;
    hr = dev->CreateShaderResourceView(tex, &srvd, &srv);
    if (FAILED(hr) || !srv) {
        tex->Release();
        return nullptr;
    }

    ctx->GenerateMips(srv);

    AsTransitionTexture *result = (AsTransitionTexture *)calloc(1, sizeof(AsTransitionTexture));
    if (!result) {
        srv->Release();
        tex->Release();
        return nullptr;
    }
    result->texture = tex;
    result->srv = srv;
    result->width = dst_w;
    result->height = dst_h;
    return result;
}

static inline uint32_t pack_pbgra(float r, float g, float b, float a)
{
    float ca = a < 0.0f ? 0.0f : (a > 1.0f ? 1.0f : a);
    float cr = (r < 0.0f ? 0.0f : (r > 1.0f ? 1.0f : r)) * ca;
    float cg = (g < 0.0f ? 0.0f : (g > 1.0f ? 1.0f : g)) * ca;
    float cb = (b < 0.0f ? 0.0f : (b > 1.0f ? 1.0f : b)) * ca;
    return (uint32_t)lroundf(cb * 255.0f) |
           ((uint32_t)lroundf(cg * 255.0f) << 8) |
           ((uint32_t)lroundf(cr * 255.0f) << 16) |
           ((uint32_t)lroundf(ca * 255.0f) << 24);
}

} // namespace

extern "C" AsTransitionGpu *as_transition_gpu_create(HWND overlay_hwnd)
{
    if (!overlay_hwnd || !IsWindow(overlay_hwnd)) return nullptr;

    void *d3d_dev_v = nullptr, *d3d_ctx_v = nullptr, *dxgi_dev_v = nullptr, *dcomp_dev_v = nullptr;
    if (!as_render_get_gpu_handles(&d3d_dev_v, &d3d_ctx_v, &dxgi_dev_v, &dcomp_dev_v)) return nullptr;

    ID3D11Device *d3d_dev = (ID3D11Device *)d3d_dev_v;
    if (!ensure_pipeline(d3d_dev)) return nullptr;

    AsTransitionGpu *gpu = (AsTransitionGpu *)calloc(1, sizeof(AsTransitionGpu));
    if (!gpu) return nullptr;
    gpu->hwnd = overlay_hwnd;
    gpu->d3d_device = d3d_dev;
    gpu->d3d_context = (ID3D11DeviceContext *)d3d_ctx_v;
    gpu->dxgi_device = (IDXGIDevice *)dxgi_dev_v;
    gpu->dcomp_device = (IDCompositionDevice *)dcomp_dev_v;

    HRESULT hr = gpu->dcomp_device->CreateTargetForHwnd(overlay_hwnd, TRUE, &gpu->target);
    if (SUCCEEDED(hr)) hr = gpu->dcomp_device->CreateVisual(&gpu->visual);
    if (SUCCEEDED(hr)) hr = gpu->target->SetRoot(gpu->visual);
    if (FAILED(hr)) {
        as_transition_gpu_destroy(gpu);
        return nullptr;
    }
    return gpu;
}

extern "C" void as_transition_gpu_destroy(AsTransitionGpu *gpu)
{
    if (!gpu) return;
    if (gpu->visual) gpu->visual->SetContent(nullptr);
    if (gpu->target) gpu->target->SetRoot(nullptr);
    safe_release(gpu->rtv);
    safe_release(gpu->swap_chain);
    safe_release(gpu->visual);
    safe_release(gpu->target);
    if (gpu->dcomp_device) {
        gpu->dcomp_device->Commit();
        gpu->dcomp_device->WaitForCommitCompletion();
    }
    free(gpu);
}

extern "C" void as_transition_gpu_release_pipeline(void)
{
    release_pipeline();
}

extern "C" BOOL as_transition_gpu_resize(AsTransitionGpu *gpu, int width_px, int height_px)
{
    if (!gpu || width_px <= 0 || height_px <= 0) return FALSE;
    if (gpu->swap_chain && gpu->rtv && gpu->width == width_px && gpu->height == height_px) {
        return TRUE;
    }

    if (gpu->swap_chain) {
        safe_release(gpu->rtv);
        HRESULT hr = gpu->swap_chain->ResizeBuffers(0, (UINT)width_px, (UINT)height_px,
            DXGI_FORMAT_B8G8R8A8_UNORM, 0);
        if (SUCCEEDED(hr) && rebuild_rtv(gpu)) {
            gpu->width = width_px;
            gpu->height = height_px;
            return TRUE;
        }
        /* Fall through and recreate swap chain if resize failed. */
        gpu->visual->SetContent(nullptr);
        gpu->visual_bound = FALSE;
        safe_release(gpu->swap_chain);
    }

    IDXGIAdapter *adapter = nullptr;
    IDXGIFactory2 *factory2 = nullptr;
    HRESULT hr = gpu->dxgi_device->GetAdapter(&adapter);
    if (SUCCEEDED(hr) && adapter) {
        hr = adapter->GetParent(__uuidof(IDXGIFactory2), (void **)&factory2);
    }
    safe_release(adapter);
    if (FAILED(hr) || !factory2) return FALSE;

    DXGI_SWAP_CHAIN_DESC1 desc = {};
    desc.Width = (UINT)width_px;
    desc.Height = (UINT)height_px;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    desc.BufferCount = 3;
    desc.Scaling = DXGI_SCALING_STRETCH;
    desc.SwapEffect = DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL;
    desc.AlphaMode = DXGI_ALPHA_MODE_PREMULTIPLIED;

    hr = factory2->CreateSwapChainForComposition(gpu->d3d_device, &desc, nullptr, &gpu->swap_chain);
    factory2->Release();
    if (FAILED(hr) || !gpu->swap_chain) return FALSE;

    if (!rebuild_rtv(gpu)) {
        safe_release(gpu->swap_chain);
        return FALSE;
    }

    hr = gpu->visual->SetContent(gpu->swap_chain);
    if (FAILED(hr)) {
        safe_release(gpu->rtv);
        safe_release(gpu->swap_chain);
        return FALSE;
    }
    gpu->visual_bound = TRUE;
    gpu->width = width_px;
    gpu->height = height_px;
    return TRUE;
}

extern "C" BOOL as_transition_gpu_render(AsTransitionGpu *gpu, const AsTransitionTexture *tex,
    const AsTransitionMesh *mesh)
{
    if (!gpu || !gpu->swap_chain || !gpu->rtv || !tex || !tex->srv || !mesh || !g_pipe.initialized) {
        return FALSE;
    }
    int rows = mesh->row_count;
    if (rows < 2 || rows > AS_TRANSITION_MAX_ROWS + 1) return FALSE;

    ID3D11DeviceContext *ctx = gpu->d3d_context;

    const float clear_color[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    ctx->OMSetRenderTargets(1, &gpu->rtv, nullptr);
    ctx->ClearRenderTargetView(gpu->rtv, clear_color);

    if (mesh->opacity > 0.002f) {
        Vertex verts[(AS_TRANSITION_MAX_ROWS + 1) * 2];
        float min_axis = mesh->rows[0].y;
        float max_axis = mesh->rows[0].y;
        for (int r = 0; r < rows; r++) {
            float a = mesh->rows[r].left;
            float b = mesh->rows[r].right;
            float axis = mesh->rows[r].y;
            float t = mesh->rows[r].v;
            float span = fabsf(b - a);
            if (axis < min_axis) min_axis = axis;
            if (axis > max_axis) max_axis = axis;
            if (mesh->horizontal) {
                verts[r * 2 + 0] = Vertex{ axis, a, t, 0.0f, span };
                verts[r * 2 + 1] = Vertex{ axis, b, t, 1.0f, span };
            } else {
                verts[r * 2 + 0] = Vertex{ a, axis, 0.0f, t, span };
                verts[r * 2 + 1] = Vertex{ b, axis, 1.0f, t, span };
            }
        }

        D3D11_BOX box = { 0, 0, 0, (UINT)(sizeof(Vertex) * (size_t)rows * 2), 1, 1 };
        ctx->UpdateSubresource(g_pipe.vb, 0, &box, verts, 0, 0);

        Constants cb = {};
        cb.viewport_w = (float)gpu->width;
        cb.viewport_h = (float)gpu->height;
        cb.mesh_h = fmaxf(1.0f, max_axis - min_axis);
        cb.opacity = mesh->opacity;
        cb.corner_radius = mesh->corner_radius;
        cb.border_alpha = mesh->border_alpha;
        cb.horizontal = mesh->horizontal ? 1.0f : 0.0f;
        ctx->UpdateSubresource(g_pipe.cb, 0, nullptr, &cb, 0, 0);

        D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)gpu->width, (float)gpu->height, 0.0f, 1.0f };
        ctx->RSSetViewports(1, &vp);
        ctx->RSSetState(g_pipe.raster);

        const float blend_factor[4] = { 0, 0, 0, 0 };
        ctx->OMSetBlendState(g_pipe.blend, blend_factor, 0xFFFFFFFFu);

        UINT stride = sizeof(Vertex);
        UINT offset = 0;
        ctx->IASetInputLayout(g_pipe.layout);
        ctx->IASetVertexBuffers(0, 1, &g_pipe.vb, &stride, &offset);
        ctx->IASetIndexBuffer(g_pipe.ib, DXGI_FORMAT_R16_UINT, 0);
        ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

        ctx->VSSetShader(g_pipe.vs, nullptr, 0);
        ctx->VSSetConstantBuffers(0, 1, &g_pipe.cb);

        ctx->PSSetShader(g_pipe.ps, nullptr, 0);
        ctx->PSSetConstantBuffers(0, 1, &g_pipe.cb);
        ctx->PSSetSamplers(0, 1, &g_pipe.sampler);
        ID3D11ShaderResourceView *srv = tex->srv;
        ctx->PSSetShaderResources(0, 1, &srv);

        ctx->DrawIndexed((UINT)((rows - 1) * 6), 0, 0);

        ID3D11ShaderResourceView *null_srv = nullptr;
        ctx->PSSetShaderResources(0, 1, &null_srv);
    }

    ID3D11RenderTargetView *null_rtv = nullptr;
    ctx->OMSetRenderTargets(1, &null_rtv, nullptr);

    HRESULT hr = gpu->swap_chain->Present(0, 0);
    if (FAILED(hr)) return FALSE;
    return SUCCEEDED(gpu->dcomp_device->Commit());
}

extern "C" void as_transition_gpu_clear(AsTransitionGpu *gpu)
{
    if (!gpu || !gpu->swap_chain || !gpu->rtv) return;
    const float clear_color[4] = { 0.0f, 0.0f, 0.0f, 0.0f };
    gpu->d3d_context->OMSetRenderTargets(1, &gpu->rtv, nullptr);
    gpu->d3d_context->ClearRenderTargetView(gpu->rtv, clear_color);
    ID3D11RenderTargetView *null_rtv = nullptr;
    gpu->d3d_context->OMSetRenderTargets(1, &null_rtv, nullptr);
    gpu->swap_chain->Present(0, 0);
    gpu->dcomp_device->Commit();
}

extern "C" AsTransitionTexture *as_transition_tex_capture(HWND target, RECT visual_bounds,
    BOOL allow_screen_fallback)
{
    if (!target || !IsWindow(target) || IsIconic(target)) return nullptr;

    int vis_w = visual_bounds.right - visual_bounds.left;
    int vis_h = visual_bounds.bottom - visual_bounds.top;
    if (vis_w <= 0 || vis_h <= 0 || vis_w > 8192 || vis_h > 8192) return nullptr;

    RECT win_rc = {};
    if (!GetWindowRect(target, &win_rc)) win_rc = visual_bounds;
    int win_w = win_rc.right - win_rc.left;
    int win_h = win_rc.bottom - win_rc.top;
    if (win_w <= 0 || win_h <= 0) return nullptr;

    /* Probe responsiveness so PrintWindow never stalls the UI thread on a hung app. */
    BOOL responsive = !IsHungAppWindow(target);
    if (responsive) {
        DWORD_PTR probe_res = 0;
        if (!SendMessageTimeoutW(target, WM_NULL, 0, 0,
                SMTO_ABORTIFHUNG | SMTO_BLOCK, 15, &probe_res)) {
            responsive = FALSE;
        }
    }

    AsTransitionTexture *result = nullptr;
    HDC screen_dc = GetDC(nullptr);
    if (!screen_dc) return nullptr;
    HDC mem_dc = CreateCompatibleDC(screen_dc);
    if (!mem_dc) {
        ReleaseDC(nullptr, screen_dc);
        return nullptr;
    }

    if (responsive) {
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
        bmi.bmiHeader.biWidth = win_w;
        bmi.bmiHeader.biHeight = -win_h; /* top-down */
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void *bits = nullptr;
        HBITMAP dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (dib && bits) {
            memset(bits, 0, (size_t)win_w * (size_t)win_h * 4);
            HGDIOBJ old = SelectObject(mem_dc, dib);
            BOOL ok = PrintWindow(target, mem_dc, PW_RENDERFULLCONTENT);
            GdiFlush();
            SelectObject(mem_dc, old);

            if (ok) {
                /* Crop PrintWindow output to DWMWA_EXTENDED_FRAME_BOUNDS for pixel-exact alignment. */
                int crop_x = visual_bounds.left - win_rc.left;
                int crop_y = visual_bounds.top - win_rc.top;
                int crop_w = vis_w;
                int crop_h = vis_h;
                if (crop_x < 0) { crop_w += crop_x; crop_x = 0; }
                if (crop_y < 0) { crop_h += crop_y; crop_y = 0; }
                if (crop_x + crop_w > win_w) crop_w = win_w - crop_x;
                if (crop_y + crop_h > win_h) crop_h = win_h - crop_y;
                if (crop_w > 0 && crop_h > 0) {
                    const uint32_t *base = (const uint32_t *)bits + (size_t)crop_y * (size_t)win_w + crop_x;
                    if (pixels_have_content(base, win_w, crop_w, crop_h)) {
                        result = upload_pbgra_texture(base, win_w, crop_w, crop_h, TRUE);
                    }
                }
            }
            DeleteObject(dib);
        }
    }

    if (!result && allow_screen_fallback) {
        BITMAPINFO bmi = {};
        bmi.bmiHeader.biSize = sizeof(bmi.bmiHeader);
        bmi.bmiHeader.biWidth = vis_w;
        bmi.bmiHeader.biHeight = -vis_h;
        bmi.bmiHeader.biPlanes = 1;
        bmi.bmiHeader.biBitCount = 32;
        bmi.bmiHeader.biCompression = BI_RGB;

        void *bits = nullptr;
        HBITMAP dib = CreateDIBSection(mem_dc, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
        if (dib && bits) {
            HGDIOBJ old = SelectObject(mem_dc, dib);
            BOOL ok = BitBlt(mem_dc, 0, 0, vis_w, vis_h, screen_dc,
                visual_bounds.left, visual_bounds.top, SRCCOPY);
            GdiFlush();
            SelectObject(mem_dc, old);
            if (ok) {
                result = upload_pbgra_texture((const uint32_t *)bits, vis_w, vis_w, vis_h, TRUE);
            }
            DeleteObject(dib);
        }
    }

    DeleteDC(mem_dc);
    ReleaseDC(nullptr, screen_dc);
    return result;
}

extern "C" AsTransitionTexture *as_transition_tex_placeholder(int width_px, int height_px, BOOL dark)
{
    int w = width_px < 160 ? 320 : (width_px > 480 ? 480 : width_px);
    int h = height_px < 110 ? 220 : (height_px > 320 ? 320 : height_px);
    uint32_t *pixels = (uint32_t *)calloc((size_t)w * (size_t)h, sizeof(uint32_t));
    if (!pixels) return nullptr;

    float top_r = dark ? 0.17f : 0.96f;
    float top_g = dark ? 0.19f : 0.97f;
    float top_b = dark ? 0.23f : 0.99f;
    float bot_r = dark ? 0.11f : 0.89f;
    float bot_g = dark ? 0.13f : 0.91f;
    float bot_b = dark ? 0.16f : 0.95f;
    float alpha = dark ? 0.86f : 0.88f;
    int bar_h = h / 8;
    if (bar_h < 20) bar_h = 20;
    if (bar_h > 34) bar_h = 34;

    for (int y = 0; y < h; y++) {
        float ty = (float)y / (float)(h - 1);
        float r = top_r + (bot_r - top_r) * ty;
        float g = top_g + (bot_g - top_g) * ty;
        float b = top_b + (bot_b - top_b) * ty;
        if (y < bar_h) {
            float lift = dark ? 0.045f : 0.025f;
            r += lift;
            g += lift;
            b += lift;
        } else if (y == bar_h) {
            float sep = dark ? 0.07f : -0.07f;
            r += sep;
            g += sep;
            b += sep;
        }
        uint32_t col = pack_pbgra(r, g, b, alpha);
        uint32_t *row = pixels + (size_t)y * (size_t)w;
        for (int x = 0; x < w; x++) row[x] = col;
    }

    /* Subtle macOS traffic-light dots in top-left of placeholder card. */
    const float dot_r = 4.5f;
    const float dot_y = (float)bar_h * 0.5f;
    const float dot_xs[3] = { 16.0f, 32.0f, 48.0f };
    const float dot_rgb[3][3] = {
        { 1.00f, 0.37f, 0.34f },
        { 1.00f, 0.74f, 0.18f },
        { 0.15f, 0.79f, 0.25f },
    };
    for (int d = 0; d < 3; d++) {
        int x0 = (int)floorf(dot_xs[d] - dot_r - 1.5f);
        int x1 = (int)ceilf(dot_xs[d] + dot_r + 1.5f);
        int y0 = (int)floorf(dot_y - dot_r - 1.5f);
        int y1 = (int)ceilf(dot_y + dot_r + 1.5f);
        if (x0 < 0) x0 = 0;
        if (y0 < 0) y0 = 0;
        if (x1 >= w) x1 = w - 1;
        if (y1 >= h) y1 = h - 1;
        for (int y = y0; y <= y1; y++) {
            for (int x = x0; x <= x1; x++) {
                float dx = (float)x + 0.5f - dot_xs[d];
                float dy = (float)y + 0.5f - dot_y;
                float dist = sqrtf(dx * dx + dy * dy) - dot_r;
                float cov = 0.5f - dist;
                if (cov <= 0.0f) continue;
                if (cov > 1.0f) cov = 1.0f;
                float a = cov * 0.90f;
                uint32_t bg = pixels[(size_t)y * (size_t)w + x];
                float bg_b = (float)(bg & 0xFFu) / 255.0f;
                float bg_g = (float)((bg >> 8) & 0xFFu) / 255.0f;
                float bg_r = (float)((bg >> 16) & 0xFFu) / 255.0f;
                float bg_a = (float)((bg >> 24) & 0xFFu) / 255.0f;
                float out_r = dot_rgb[d][0] * a + bg_r * (1.0f - a);
                float out_g = dot_rgb[d][1] * a + bg_g * (1.0f - a);
                float out_b = dot_rgb[d][2] * a + bg_b * (1.0f - a);
                float out_a = a + bg_a * (1.0f - a);
                float inv = out_a > 0.001f ? (1.0f / out_a) : 0.0f;
                pixels[(size_t)y * (size_t)w + x] = pack_pbgra(out_r * inv, out_g * inv, out_b * inv, out_a);
            }
        }
    }

    AsTransitionTexture *tex = upload_pbgra_texture(pixels, w, w, h, FALSE);
    free(pixels);
    return tex;
}

extern "C" void as_transition_tex_destroy(AsTransitionTexture *tex)
{
    if (!tex) return;
    safe_release(tex->srv);
    safe_release(tex->texture);
    free(tex);
}
