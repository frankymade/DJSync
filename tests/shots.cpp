// Draws the real screens offscreen, at any size and scaling, and saves pictures and films of them.
//   djsync-shots <folder> [only names containing this]
#include "app/app.hpp"
#include "ui/window.hpp"
#include "backends/imgui_impl_dx11.h"
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <cstdio>
#include <filesystem>
#include <fstream>

using Microsoft::WRL::ComPtr;
using namespace app;

struct Stage {
    int w, h;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11Texture2D> tex, read;
    ComPtr<ID3D11RenderTargetView> rtv;
    LibraryView view;
    std::unique_ptr<SampleSync> sync;
    FILE* film = nullptr;
    int films_every = 1, n = 0;

    Stage(int lw, int lh, float s, int tracks) : w(int(lw * s)), h(int(lh * s)) {
        ui::scale = s;
        if (!ui::create_device(&dev, &ctx)) throw std::runtime_error("no graphics");
        D3D11_TEXTURE2D_DESC d{UINT(w), UINT(h), 1, 1, DXGI_FORMAT_R8G8B8A8_UNORM, {1, 0}, D3D11_USAGE_DEFAULT, D3D11_BIND_RENDER_TARGET, 0, 0};
        dev->CreateTexture2D(&d, nullptr, &tex);
        dev->CreateRenderTargetView(tex.Get(), nullptr, &rtv);
        d.Usage = D3D11_USAGE_STAGING; d.BindFlags = 0; d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        dev->CreateTexture2D(&d, nullptr, &read);
        ui::setup_imgui();
        ImGui_ImplDX11_Init(dev.Get(), ctx.Get());
        ui::reduced_motion = false;
        ui::shell = {};
        fill_sample(view.lib, tracks);
        view.changed();
        sync = std::make_unique<SampleSync>(view);
    }
    ~Stage() { if (film) _pclose(film); ImGui_ImplDX11_Shutdown(); ImGui::DestroyContext(); }

    void frame(float dt = 1 / 60.0f) {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = {float(w), float(h)};
        io.DeltaTime = dt;
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        ui::anim::new_frame(dt);
        sync->step(dt);
        app::frame(view);
        ImGui::Render();
        ImVec4 c = ImGui::ColorConvertU32ToFloat4(ui::color::canvas);
        ctx->OMSetRenderTargets(1, rtv.GetAddressOf(), nullptr);
        ctx->ClearRenderTargetView(rtv.Get(), &c.x);
        ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
        if (film && n++ % films_every == 0) pixels([&](const char* p, size_t len) { fwrite(p, 1, len, film); });
    }
    void run(float seconds) { for (float t = 0; t < seconds; t += 1 / 60.0f) frame(); }
    void mouse(float x, float y) { ImGui::GetIO().AddMousePosEvent(x * ui::scale, y * ui::scale); }
    void click(float x, float y) { mouse(x, y); frame(); frame(); ImGui::GetIO().AddMouseButtonEvent(0, true); frame(); frame(); ImGui::GetIO().AddMouseButtonEvent(0, false); frame(); }
    void press(ImGuiKey k) { ImGui::GetIO().AddKeyEvent(k, true); frame(); ImGui::GetIO().AddKeyEvent(k, false); frame(); frame(); }
    template <class F> void pixels(F out) {
        ctx->CopyResource(read.Get(), tex.Get());
        D3D11_MAPPED_SUBRESOURCE m;
        if (FAILED(ctx->Map(read.Get(), 0, D3D11_MAP_READ, 0, &m))) return;
        for (int y = 0; y < h; y++) out(static_cast<const char*>(m.pData) + size_t(y) * m.RowPitch, size_t(w) * 4);
        ctx->Unmap(read.Get(), 0);
    }
    void record(const std::filesystem::path& file) {
        std::string cmd = "ffmpeg -v error -y -f rawvideo -pix_fmt rgba -s " + std::to_string(w) + "x" + std::to_string(h) + " -r 60 -i - -c:v libx264 -crf 16 -pix_fmt yuv420p \"" + file.string() + "\"";
        film = _popen(cmd.c_str(), "wb");
    }
    void save(const std::filesystem::path& file) {
        std::string cmd = "ffmpeg -v error -y -f rawvideo -pix_fmt rgba -s " + std::to_string(w) + "x" + std::to_string(h) + " -i - -frames:v 1 \"" + file.string() + "\"";
        FILE* p = _popen(cmd.c_str(), "wb");
        pixels([&](const char* q, size_t len) { fwrite(q, 1, len, p); });
        _pclose(p);
    }
};

int main(int argc, char** argv) {
    if (argc < 2) { puts("djsync-shots <folder> [filter]"); return 1; }
    const std::filesystem::path dir = argv[1];
    const std::string only = argc > 2 ? argv[2] : "";
    std::filesystem::create_directories(dir);
    auto shot = [&](const std::string& name, int w, int h, float s, int tracks, auto&& act) {
        if (name.find(only) == std::string::npos) return;
        Stage st(w, h, s, tracks);
        st.view.phase = Phase::ready;
        st.frame();
        act(st);
        st.save(dir / (name + ".png"));
        printf("%s %dx%d\n", name.c_str(), st.w, st.h);
    };
    auto settle = [](Stage& s) { s.run(0.6f); };
    auto chosen = [&](Stage& s) { s.view.select(0, false); settle(s); };
    for (float k : {1.0f, 1.5f, 2.0f}) {
        const std::string p = std::to_string(int(k * 100)) + "-";
        shot(p + "ready", 1280, 840, k, 1248, settle);
        shot(p + "selected", 1280, 840, k, 1248, chosen);
        shot(p + "syncing", 1280, 840, k, 1248, [&](Stage& s) { settle(s); s.view.on_sync(); s.run(0.72f); });
        shot(p + "done", 1280, 840, k, 1248, [&](Stage& s) { settle(s); s.view.on_sync(); s.run(12); });
        shot(p + "conflict", 1280, 840, k, 1248, [&](Stage& s) { s.view.select(2, false); settle(s); });
        shot(p + "loading", 1280, 840, k, 1248, [&](Stage& s) { s.view.phase = Phase::loading; s.view.done = 512; s.view.total = 1248; settle(s); });
        shot(p + "empty", 1280, 840, k, 0, settle);
        shot(p + "unavailable", 1280, 840, k, 1248, [&](Stage& s) { s.view.phase = Phase::unavailable; settle(s); });
        shot(p + "rekordbox-open", 1280, 840, k, 1248, [&](Stage& s) { s.view.rekordbox_open = true; for (auto& t : s.view.lib.tracks) if (t.state == State::pending && !t.to_serato) t.state = State::waiting; s.view.changed(); settle(s); });
        shot(p + "no-results", 1280, 840, k, 1248, [&](Stage& s) { settle(s); s.click(1100, 162); ImGui::GetIO().AddInputCharactersUTF8("zzz"); settle(s); });
        shot(p + "smallest", 960, 620, k, 1248, chosen);
    }
    shot("large", 2560, 1400, 1, 5000, chosen);
    shot("maximized-1080", 1920, 1040, 1, 1248, chosen);
    shot("hover-cue", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.mouse(532, 250); s.run(0.3f); });
    shot("hover-button", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.mouse(1180, 92); s.run(0.3f); });
    shot("pressed-button", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.mouse(1180, 92); s.frame(); s.frame(); ImGui::GetIO().AddMouseButtonEvent(0, true); s.run(0.3f); });
    shot("focus-button", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); for (int i = 0; i < 6; i++) s.press(ImGuiKey_Tab); s.run(0.3f); });
    shot("keys-list", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.click(300, 500); for (int i = 0; i < 14; i++) s.press(ImGuiKey_DownArrow); s.run(0.3f); });
    shot("filter-conflicts", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.click(290, 162); s.run(0.6f); });
    shot("scrolled", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.mouse(600, 500); for (int i = 0; i < 8; i++) { ImGui::GetIO().AddMouseWheelEvent(0, -1); s.frame(); } s.run(0.6f); });
    if (std::string("film").find(only) != std::string::npos || only == "film") {
        Stage s(1280, 840, 1, 260);
        s.frame();
        s.run(0.6f);
        s.record(dir / "film.mp4");
        s.mouse(1000, 300); s.run(0.4f);
        s.click(1180, 92);
        s.mouse(1100, 420);
        s.run(4.2f);
        s.click(300, 340); s.run(0.8f);
        s.click(195, 162); s.run(0.7f);
        s.click(100, 162); s.run(0.7f);
        puts("film");
    }
    // The same motion must come out at any refresh rate, also when it is turned around halfway.
    for (float hz : {60.0f, 144.0f, 240.0f}) {
        ui::Spring s;
        s.target = 1;
        for (int i = 0; i < int(hz * 0.1f + 0.5f); i++) s.step(1 / hz, 0.5f, 0.22f);
        s.target = 0;
        for (int i = 0; i < int(hz * 0.1f + 0.5f); i++) s.step(1 / hz, 0.5f, 0.22f);
        printf("%3.0f Hz: %.4f, speed %.3f\n", hz, s.x, s.v);
    }
}
