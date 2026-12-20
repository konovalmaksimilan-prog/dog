#include "dx11_backend.hpp"

#include "../core/log.hpp"

#include <d3dcompiler.h>
#include <imgui.h>

#include <cstddef>
#include <cstring>

namespace dx11 {
namespace {

struct Data {
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    ID3D11Buffer* vb = nullptr;
    ID3D11Buffer* ib = nullptr;
    int vb_size = 0;
    int ib_size = 0;
    ID3D11VertexShader* vs = nullptr;
    ID3D11InputLayout* layout = nullptr;
    ID3D11Buffer* cb = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11ShaderResourceView* font_srv = nullptr;
    ID3D11RasterizerState* raster = nullptr;
    ID3D11BlendState* blend = nullptr;
    ID3D11DepthStencilState* depth = nullptr;
};
Data g;

struct VertexConstants {
    float mvp[4][4];
};

template <class T>
void safe_release(T*& p) {
    if (p) {
        p->Release();
        p = nullptr;
    }
}

const char* kVertexShader = R"(
cbuffer vertexBuffer : register(b0) { float4x4 ProjectionMatrix; };
struct VS_INPUT { float2 pos : POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };
struct PS_INPUT { float4 pos : SV_POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };
PS_INPUT main(VS_INPUT input) {
    PS_INPUT output;
    output.pos = mul(ProjectionMatrix, float4(input.pos.xy, 0.f, 1.f));
    output.col = input.col;
    output.uv = input.uv;
    return output;
})";

const char* kPixelShader = R"(
struct PS_INPUT { float4 pos : SV_POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };
sampler sampler0;
Texture2D texture0;
float4 main(PS_INPUT input) : SV_Target {
    return input.col * texture0.Sample(sampler0, input.uv);
})";

using D3DCompileFn = HRESULT(WINAPI*)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR, UINT, UINT, ID3DBlob**, ID3DBlob**);

D3DCompileFn load_compiler() {
    static D3DCompileFn fn = nullptr;
    if (fn)
        return fn;
    for (const char* dll : {"d3dcompiler_47.dll", "d3dcompiler_46.dll", "d3dcompiler_43.dll"}) {
        if (HMODULE m = LoadLibraryA(dll)) {
            fn = reinterpret_cast<D3DCompileFn>(GetProcAddress(m, "D3DCompile"));
            if (fn)
                return fn;
        }
    }
    return nullptr;
}

bool compile(const char* src, const char* target, ID3DBlob** out) {
    const D3DCompileFn d3d_compile = load_compiler();
    if (!d3d_compile)
        return false;
    ID3DBlob* err = nullptr;
    const HRESULT hr = d3d_compile(src, strlen(src), nullptr, nullptr, nullptr, "main", target, 0, 0, out, &err);
    if (FAILED(hr)) {
        LOGE("shader compile failed: %s", err ? static_cast<const char*>(err->GetBufferPointer()) : "?");
        safe_release(err);
        return false;
    }
    safe_release(err);
    return true;
}

bool create_font_texture() {
    ImGuiIO& io = ImGui::GetIO();
    unsigned char* pixels = nullptr;
    int width = 0, height = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &width, &height);

    D3D11_TEXTURE2D_DESC td{};
    td.Width = static_cast<UINT>(width);
    td.Height = static_cast<UINT>(height);
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_SHADER_RESOURCE;

    D3D11_SUBRESOURCE_DATA sub{};
    sub.pSysMem = pixels;
    sub.SysMemPitch = td.Width * 4;

    ID3D11Texture2D* tex = nullptr;
    if (FAILED(g.device->CreateTexture2D(&td, &sub, &tex)) || !tex)
        return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
    sd.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sd.Texture2D.MipLevels = 1;
    const HRESULT hr = g.device->CreateShaderResourceView(tex, &sd, &g.font_srv);
    tex->Release();
    if (FAILED(hr))
        return false;

    io.Fonts->SetTexID(reinterpret_cast<ImTextureID>(g.font_srv));
    return true;
}

struct BackupState {
    UINT scissor_count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    UINT viewport_count = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    D3D11_RECT scissors[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    ID3D11RasterizerState* rs = nullptr;
    ID3D11BlendState* blend = nullptr;
    FLOAT blend_factor[4] = {};
    UINT sample_mask = 0;
    UINT stencil_ref = 0;
    ID3D11DepthStencilState* depth = nullptr;
    ID3D11ShaderResourceView* ps_srv = nullptr;
    ID3D11SamplerState* ps_sampler = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11VertexShader* vs = nullptr;
    ID3D11GeometryShader* gs = nullptr;
    UINT ps_inst_count = 256, vs_inst_count = 256, gs_inst_count = 256;
    ID3D11ClassInstance *ps_inst[256] = {}, *vs_inst[256] = {}, *gs_inst[256] = {};
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11Buffer* ib = nullptr;
    ID3D11Buffer* vb = nullptr;
    ID3D11Buffer* vs_cb = nullptr;
    UINT ib_offset = 0, vb_stride = 0, vb_offset = 0;
    DXGI_FORMAT ib_format = DXGI_FORMAT_UNKNOWN;
    ID3D11InputLayout* layout = nullptr;
    ID3D11RenderTargetView* rtv[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* dsv = nullptr;
};

void backup(ID3D11DeviceContext* c, BackupState& b) {
    c->RSGetScissorRects(&b.scissor_count, b.scissors);
    c->RSGetViewports(&b.viewport_count, b.viewports);
    c->RSGetState(&b.rs);
    c->OMGetBlendState(&b.blend, b.blend_factor, &b.sample_mask);
    c->OMGetDepthStencilState(&b.depth, &b.stencil_ref);
    c->PSGetShaderResources(0, 1, &b.ps_srv);
    c->PSGetSamplers(0, 1, &b.ps_sampler);
    c->PSGetShader(&b.ps, b.ps_inst, &b.ps_inst_count);
    c->VSGetShader(&b.vs, b.vs_inst, &b.vs_inst_count);
    c->VSGetConstantBuffers(0, 1, &b.vs_cb);
    c->GSGetShader(&b.gs, b.gs_inst, &b.gs_inst_count);
    c->IAGetPrimitiveTopology(&b.topology);
    c->IAGetIndexBuffer(&b.ib, &b.ib_format, &b.ib_offset);
    c->IAGetVertexBuffers(0, 1, &b.vb, &b.vb_stride, &b.vb_offset);
    c->IAGetInputLayout(&b.layout);
    c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, b.rtv, &b.dsv);
}

void restore(ID3D11DeviceContext* c, BackupState& b) {
    c->RSSetScissorRects(b.scissor_count, b.scissors);
    c->RSSetViewports(b.viewport_count, b.viewports);
    c->RSSetState(b.rs);
    safe_release(b.rs);
    c->OMSetBlendState(b.blend, b.blend_factor, b.sample_mask);
    safe_release(b.blend);
    c->OMSetDepthStencilState(b.depth, b.stencil_ref);
    safe_release(b.depth);
    c->PSSetShaderResources(0, 1, &b.ps_srv);
    safe_release(b.ps_srv);
    c->PSSetSamplers(0, 1, &b.ps_sampler);
    safe_release(b.ps_sampler);
    c->PSSetShader(b.ps, b.ps_inst, b.ps_inst_count);
    safe_release(b.ps);
    for (UINT i = 0; i < b.ps_inst_count; ++i)
        safe_release(b.ps_inst[i]);
    c->VSSetShader(b.vs, b.vs_inst, b.vs_inst_count);
    safe_release(b.vs);
    for (UINT i = 0; i < b.vs_inst_count; ++i)
        safe_release(b.vs_inst[i]);
    c->VSSetConstantBuffers(0, 1, &b.vs_cb);
    safe_release(b.vs_cb);
    c->GSSetShader(b.gs, b.gs_inst, b.gs_inst_count);
    safe_release(b.gs);
    for (UINT i = 0; i < b.gs_inst_count; ++i)
        safe_release(b.gs_inst[i]);
    c->IASetPrimitiveTopology(b.topology);
    c->IASetIndexBuffer(b.ib, b.ib_format, b.ib_offset);
    safe_release(b.ib);
    c->IASetVertexBuffers(0, 1, &b.vb, &b.vb_stride, &b.vb_offset);
    safe_release(b.vb);
    c->IASetInputLayout(b.layout);
    safe_release(b.layout);
    c->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, b.rtv, b.dsv);
    for (auto& r : b.rtv)
        safe_release(r);
    safe_release(b.dsv);
}

void setup_state(ImDrawData* dd, ID3D11RenderTargetView* target) {
    ID3D11DeviceContext* c = g.ctx;
    D3D11_VIEWPORT vp{};
    vp.Width = dd->DisplaySize.x;
    vp.Height = dd->DisplaySize.y;
    vp.MaxDepth = 1.f;
    c->RSSetViewports(1, &vp);

    const UINT stride = sizeof(ImDrawVert);
    const UINT offset = 0;
    c->IASetInputLayout(g.layout);
    c->IASetVertexBuffers(0, 1, &g.vb, &stride, &offset);
    c->IASetIndexBuffer(g.ib, sizeof(ImDrawIdx) == 2 ? DXGI_FORMAT_R16_UINT : DXGI_FORMAT_R32_UINT, 0);
    c->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    c->VSSetShader(g.vs, nullptr, 0);
    c->VSSetConstantBuffers(0, 1, &g.cb);
    c->PSSetShader(g.ps, nullptr, 0);
    c->PSSetSamplers(0, 1, &g.sampler);
    c->GSSetShader(nullptr, nullptr, 0);
    c->HSSetShader(nullptr, nullptr, 0);
    c->DSSetShader(nullptr, nullptr, 0);
    c->CSSetShader(nullptr, nullptr, 0);

    const float blend_factor[4] = {0.f, 0.f, 0.f, 0.f};
    c->OMSetBlendState(g.blend, blend_factor, 0xFFFFFFFF);
    c->OMSetDepthStencilState(g.depth, 0);
    c->RSSetState(g.raster);
    c->OMSetRenderTargets(1, &target, nullptr);
}

} // namespace

bool create_device_objects() {
    if (!g.device)
        return false;
    if (g.vs)
        invalidate_device_objects();

    ID3DBlob* vs_blob = nullptr;
    if (!compile(kVertexShader, "vs_4_0", &vs_blob))
        return false;
    if (FAILED(g.device->CreateVertexShader(vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), nullptr, &g.vs))) {
        vs_blob->Release();
        return false;
    }
    const D3D11_INPUT_ELEMENT_DESC layout[] = {
        {"POSITION", 0, DXGI_FORMAT_R32G32_FLOAT, 0, static_cast<UINT>(offsetof(ImDrawVert, pos)), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, static_cast<UINT>(offsetof(ImDrawVert, uv)), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"COLOR", 0, DXGI_FORMAT_R8G8B8A8_UNORM, 0, static_cast<UINT>(offsetof(ImDrawVert, col)), D3D11_INPUT_PER_VERTEX_DATA, 0},
    };
    const HRESULT lhr = g.device->CreateInputLayout(layout, 3, vs_blob->GetBufferPointer(), vs_blob->GetBufferSize(), &g.layout);
    vs_blob->Release();
    if (FAILED(lhr))
        return false;

    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = sizeof(VertexConstants);
    cbd.Usage = D3D11_USAGE_DYNAMIC;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cbd.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    if (FAILED(g.device->CreateBuffer(&cbd, nullptr, &g.cb)))
        return false;

    ID3DBlob* ps_blob = nullptr;
    if (!compile(kPixelShader, "ps_4_0", &ps_blob))
        return false;
    const HRESULT phr = g.device->CreatePixelShader(ps_blob->GetBufferPointer(), ps_blob->GetBufferSize(), nullptr, &g.ps);
    ps_blob->Release();
    if (FAILED(phr))
        return false;

    D3D11_BLEND_DESC bd{};
    bd.RenderTarget[0].BlendEnable = TRUE;
    bd.RenderTarget[0].SrcBlend = D3D11_BLEND_SRC_ALPHA;
    bd.RenderTarget[0].DestBlend = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOp = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    if (FAILED(g.device->CreateBlendState(&bd, &g.blend)))
        return false;

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.ScissorEnable = TRUE;
    rd.DepthClipEnable = TRUE;
    if (FAILED(g.device->CreateRasterizerState(&rd, &g.raster)))
        return false;

    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = FALSE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    dd.StencilEnable = FALSE;
    dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = dd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
    dd.FrontFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
    dd.BackFace = dd.FrontFace;
    if (FAILED(g.device->CreateDepthStencilState(&dd, &g.depth)))
        return false;

    D3D11_SAMPLER_DESC sd{};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_WRAP;
    sd.ComparisonFunc = D3D11_COMPARISON_ALWAYS;
    if (FAILED(g.device->CreateSamplerState(&sd, &g.sampler)))
        return false;

    return create_font_texture();
}

bool recreate_font_texture() {
    if (!g.device)
        return false;
    safe_release(g.font_srv);
    return create_font_texture();
}

void invalidate_device_objects() {
    safe_release(g.sampler);
    safe_release(g.font_srv);
    if (ImGui::GetCurrentContext())
        ImGui::GetIO().Fonts->SetTexID(nullptr);
    safe_release(g.ib);
    safe_release(g.vb);
    g.vb_size = g.ib_size = 0;
    safe_release(g.blend);
    safe_release(g.depth);
    safe_release(g.raster);
    safe_release(g.ps);
    safe_release(g.cb);
    safe_release(g.layout);
    safe_release(g.vs);
}

bool init(ID3D11Device* device, ID3D11DeviceContext* context) {
    g.device = device;
    g.ctx = context;
    g.device->AddRef();
    g.ctx->AddRef();

    ImGuiIO& io = ImGui::GetIO();
    io.BackendRendererName = "doliprane_dx11";
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;
    return create_device_objects();
}

void shutdown() {
    invalidate_device_objects();
    safe_release(g.ctx);
    safe_release(g.device);
}

void render(ImDrawData* dd, ID3D11RenderTargetView* target) {
    if (!g.ctx || !target || dd->DisplaySize.x <= 0.f || dd->DisplaySize.y <= 0.f)
        return;
    if (!g.vs && !create_device_objects())
        return;
    ID3D11DeviceContext* c = g.ctx;

    if (!g.vb || g.vb_size < dd->TotalVtxCount) {
        safe_release(g.vb);
        g.vb_size = dd->TotalVtxCount + 5000;
        D3D11_BUFFER_DESC d{};
        d.Usage = D3D11_USAGE_DYNAMIC;
        d.ByteWidth = static_cast<UINT>(g.vb_size * sizeof(ImDrawVert));
        d.BindFlags = D3D11_BIND_VERTEX_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(g.device->CreateBuffer(&d, nullptr, &g.vb)))
            return;
    }
    if (!g.ib || g.ib_size < dd->TotalIdxCount) {
        safe_release(g.ib);
        g.ib_size = dd->TotalIdxCount + 10000;
        D3D11_BUFFER_DESC d{};
        d.Usage = D3D11_USAGE_DYNAMIC;
        d.ByteWidth = static_cast<UINT>(g.ib_size * sizeof(ImDrawIdx));
        d.BindFlags = D3D11_BIND_INDEX_BUFFER;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(g.device->CreateBuffer(&d, nullptr, &g.ib)))
            return;
    }

    D3D11_MAPPED_SUBRESOURCE vtx{}, idx{};
    if (FAILED(c->Map(g.vb, 0, D3D11_MAP_WRITE_DISCARD, 0, &vtx)))
        return;
    if (FAILED(c->Map(g.ib, 0, D3D11_MAP_WRITE_DISCARD, 0, &idx))) {
        c->Unmap(g.vb, 0);
        return;
    }
    auto* vtx_dst = static_cast<ImDrawVert*>(vtx.pData);
    auto* idx_dst = static_cast<ImDrawIdx*>(idx.pData);
    for (int n = 0; n < dd->CmdListsCount; ++n) {
        const ImDrawList* cl = dd->CmdLists[n];
        memcpy(vtx_dst, cl->VtxBuffer.Data, cl->VtxBuffer.Size * sizeof(ImDrawVert));
        memcpy(idx_dst, cl->IdxBuffer.Data, cl->IdxBuffer.Size * sizeof(ImDrawIdx));
        vtx_dst += cl->VtxBuffer.Size;
        idx_dst += cl->IdxBuffer.Size;
    }
    c->Unmap(g.vb, 0);
    c->Unmap(g.ib, 0);

    {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (FAILED(c->Map(g.cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m)))
            return;
        auto* cb = static_cast<VertexConstants*>(m.pData);
        const float L = dd->DisplayPos.x, R = dd->DisplayPos.x + dd->DisplaySize.x;
        const float T = dd->DisplayPos.y, B = dd->DisplayPos.y + dd->DisplaySize.y;
        const float mvp[4][4] = {
            {2.f / (R - L), 0.f, 0.f, 0.f},
            {0.f, 2.f / (T - B), 0.f, 0.f},
            {0.f, 0.f, 0.5f, 0.f},
            {(R + L) / (L - R), (T + B) / (B - T), 0.5f, 1.f},
        };
        memcpy(&cb->mvp, mvp, sizeof(mvp));
        c->Unmap(g.cb, 0);
    }

    BackupState bk;
    backup(c, bk);
    setup_state(dd, target);

    int global_idx = 0, global_vtx = 0;
    const ImVec2 clip_off = dd->DisplayPos;
    for (int n = 0; n < dd->CmdListsCount; ++n) {
        const ImDrawList* cl = dd->CmdLists[n];
        for (int i = 0; i < cl->CmdBuffer.Size; ++i) {
            const ImDrawCmd* cmd = &cl->CmdBuffer[i];
            if (cmd->UserCallback) {
                if (cmd->UserCallback == ImDrawCallback_ResetRenderState)
                    setup_state(dd, target);
                else
                    cmd->UserCallback(cl, cmd);
                continue;
            }
            const ImVec2 clip_min(cmd->ClipRect.x - clip_off.x, cmd->ClipRect.y - clip_off.y);
            const ImVec2 clip_max(cmd->ClipRect.z - clip_off.x, cmd->ClipRect.w - clip_off.y);
            if (clip_max.x <= clip_min.x || clip_max.y <= clip_min.y)
                continue;
            const D3D11_RECT r = {static_cast<LONG>(clip_min.x), static_cast<LONG>(clip_min.y), static_cast<LONG>(clip_max.x), static_cast<LONG>(clip_max.y)};
            c->RSSetScissorRects(1, &r);
            auto* srv = reinterpret_cast<ID3D11ShaderResourceView*>(cmd->GetTexID());
            c->PSSetShaderResources(0, 1, &srv);
            c->DrawIndexed(cmd->ElemCount, cmd->IdxOffset + global_idx, cmd->VtxOffset + global_vtx);
        }
        global_idx += cl->IdxBuffer.Size;
        global_vtx += cl->VtxBuffer.Size;
    }

    restore(c, bk);
}

} // namespace dx11
