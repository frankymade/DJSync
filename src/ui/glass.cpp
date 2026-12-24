// How letters meet the screen. A pixel is three colored stripes side by side. Windows places the edge of a letter on a
// stripe instead of a whole pixel (ClearType), and so does this, if that is how the user has Windows set up.
#include "ui/fonts.hpp"
#include "backends/imgui_impl_dx11.h"
#include <d3d11.h>
#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstring>

namespace ui {
using Microsoft::WRL::ComPtr;

static const char* const code = R"(
Texture2D atlas : register(t0);
SamplerState how : register(s0);
struct In { float4 pos : SV_POSITION; float4 col : COLOR0; float2 uv : TEXCOORD0; };
struct Out { float4 color : SV_Target0; float4 cover : SV_Target1; };
Out main(In i) {
    Out o;
    float4 t = atlas.Sample(how, i.uv);
    float2 stripe = ddx(i.uv) * STRIPES / 3.0;
    float3 c = t.aaa;
    if (t.r < 0.998) { // a letter; shapes are pure white
        c.r = atlas.SampleLevel(how, i.uv - stripe, 0).a;
        c.b = atlas.SampleLevel(how, i.uv + stripe, 0).a;
        // Colors are mixed by their numbers, not by light, which makes light letters on black too thin. This gives the weight back.
        float light = dot(i.col.rgb, float3(0.299, 0.587, 0.114));
        c = pow(c, lerp(1.0, WEIGHT, light));
    }
    o.color = float4(i.col.rgb, t.a * i.col.a);
    o.cover = float4(c, t.a) * i.col.a;
    return o;
}
)";

static struct { ID3D11Device* device = nullptr; int stripes = 9; ComPtr<ID3D11PixelShader> shader; ComPtr<ID3D11BlendState> blend; } made;

static void set_state(const ImDrawList*, const ImDrawCmd*) {
    auto* r = ImGui_ImplDX11_GetRenderState();
    if (!r) return;
    if (made.device != r->Device || made.stripes != stripes) {
        made = {r->Device, stripes};
        const D3D_SHADER_MACRO set[] = {{"STRIPES", stripes > 0 ? "1.0" : stripes < 0 ? "-1.0" : "0.0"}, {"WEIGHT", "0.76"}, {nullptr, nullptr}};
        ComPtr<ID3DBlob> b;
        if (SUCCEEDED(D3DCompile(code, strlen(code), nullptr, set, nullptr, "main", "ps_4_0", 0, 0, &b, nullptr))) r->Device->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, &made.shader);
        D3D11_BLEND_DESC d{};
        d.RenderTarget[0] = {TRUE, D3D11_BLEND_SRC1_COLOR, D3D11_BLEND_INV_SRC1_COLOR, D3D11_BLEND_OP_ADD, D3D11_BLEND_ONE, D3D11_BLEND_INV_SRC1_ALPHA, D3D11_BLEND_OP_ADD, D3D11_COLOR_WRITE_ENABLE_ALL};
        r->Device->CreateBlendState(&d, &made.blend);
    }
    if (!made.shader || !made.blend) return; // the stock look then: gray smoothing
    const float none[4] = {};
    r->DeviceContext->PSSetShader(made.shader.Get(), nullptr, 0);
    r->DeviceContext->OMSetBlendState(made.blend.Get(), none, 0xffffffff);
}
void release_text() { made = {}; }
void smooth_text() { ImGui::GetBackgroundDrawList()->AddCallback(set_state, nullptr); }

} // namespace ui
