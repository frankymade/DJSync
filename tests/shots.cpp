// Draws the real screens offscreen, at any size and scaling, and saves pictures and films of them.
//   djsync-shots <folder> [only names containing this] [cleartype]
#include "sample.hpp"
#include "app/format.hpp"
#include "ui/fonts.hpp"
#include "ui/window.hpp"
#include "backends/imgui_impl_dx11.h"
#include <Windows.h>
#include <d3d11.h>
#include <wrl/client.h>
#include <algorithm>
#include <cstdio>
#include <functional>
#include <filesystem>
#include <memory>
#include <vector>

using Microsoft::WRL::ComPtr;
using namespace app;

struct Stage {
    int w, h;
    ComPtr<ID3D11Device> dev;
    ComPtr<ID3D11DeviceContext> ctx;
    ComPtr<ID3D11Texture2D> tex, read;
    ComPtr<ID3D11RenderTargetView> rtv;
    App app;
    SampleBackend backend{app};
    LibraryView& view;
    FILE* film = nullptr;
    int films_every = 1, n = 0;
    std::function<void()> draw = [this] { app.frame(); }; // or one of the small windows of the tray icon
    ImU32 back = ui::color::canvas;

    Stage(int lw, int lh, float s, int tracks) : w(int(lw * s)), h(int(lh * s)), view(backend.add("House", "D:\\Music\\House", tracks)) {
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
        app.open(1, false);
    }
    ~Stage() { if (film) _pclose(film); ImGui_ImplDX11_Shutdown(); ImGui::DestroyContext(); }

    void frame(float dt = 1 / 60.0f) {
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = {float(w), float(h)};
        io.DeltaTime = dt;
        ImGui_ImplDX11_NewFrame();
        ImGui::NewFrame();
        ui::anim::new_frame(dt);
        ui::smooth_text();
        backend.step(dt);
        draw();
        ImGui::Render();
        ImVec4 c = ImGui::ColorConvertU32ToFloat4(back);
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

// Draws one shape on black and returns how far the middle of its ink is from where it should be, in pixels.
static ImVec2 off_center(Stage& st, const std::function<void(ImDrawList*, float, float)>& draw, float cx, float cy) {
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = {float(st.w), float(st.h)};
    ImGui_ImplDX11_NewFrame();
    ImGui::NewFrame();
    draw(ImGui::GetForegroundDrawList(), cx, cy);
    ImGui::Render();
    const float black[4] = {0, 0, 0, 1};
    st.ctx->OMSetRenderTargets(1, st.rtv.GetAddressOf(), nullptr);
    st.ctx->ClearRenderTargetView(st.rtv.Get(), black);
    ImGui_ImplDX11_RenderDrawData(ImGui::GetDrawData());
    // The edges of the ink, counting a half-covered pixel as half.
    std::vector<float> col(size_t(st.w)), row(size_t(st.h));
    int y = 0;
    st.pixels([&](const char* p, size_t len) { for (size_t x = 0; x < len / 4; x++) { const float v = uint8_t(p[x * 4]) / 255.0f; col[x] = ImMax(col[x], v); row[size_t(y)] = ImMax(row[size_t(y)], v); } y++; });
    auto middle = [](const std::vector<float>& v) {
        const float most = *std::max_element(v.begin(), v.end());
        size_t a = 0, b = v.size() - 1;
        while (v[a] < 0.08f * most) a++;
        while (v[b] < 0.08f * most) b--;
        return (float(a) + 1 - v[a] / most + float(b) + v[b] / most) / 2;
    };
    return {middle(col) - cx, middle(row) - cy};
}
static int check_icons() {
    const std::vector<std::pair<const char*, const char*>> all = {{"back", ui::icon::back}, {"search", ui::icon::search}, {"close", ui::icon::close}, {"minimize", ui::icon::minimize}, {"maximize", ui::icon::maximize}, {"restore", ui::icon::restore}, {"check", ui::icon::check}, {"warning", ui::icon::warning}, {"clock", ui::icon::clock}, {"sync", ui::icon::sync}, {"down", ui::icon::down}, {"up", ui::icon::up}, {"folder", ui::icon::folder}, {"undo", ui::icon::undo}, {"unlinked", ui::icon::unlinked}, {"blocked", ui::icon::blocked}, {"lock", ui::icon::lock}, {"plus", ui::icon::plus}, {"more", ui::icon::more},
        {"next", ui::icon::next}, {"trash", ui::icon::trash}, {"export", ui::icon::export_file}, {"right", ui::icon::right}};
    int bad = 0;
    for (float s : {1.0f, 1.25f, 1.5f, 1.75f, 2.0f}) {
        Stage st(100, 100, s, 0);
        st.frame();
        for (float size : {ui::size::icon_small, ui::size::icon, ui::size::icon + 2, ui::size::icon + 8})
            for (auto& [name, glyph] : all) {
                const ImVec2 o = off_center(st, [&](ImDrawList* d, float x, float y) { ui::icon_at(d, glyph, x, y, IM_COL32_WHITE, size); }, float(st.w / 2), float(st.h / 2));
                if (ImFabs(o.x) > 1.0f || ImFabs(o.y) > 1.0f) { bad++; printf("%3.0f%% size %2.0f %-9s off by %+.2f, %+.2f px\n", s * 100, size, name, o.x, o.y); }
            }
    }
    printf("%d icons off center\n", bad);
    return bad != 0;
}

int main(int argc, char** argv) {
    if (argc < 2) { puts("djsync-shots <folder> [filter]\ndjsync-shots --check"); return 1; }
    if (std::string(argv[1]) == "--check") return check_icons();
    const std::filesystem::path dir = argv[1];
    const std::string only = argc > 2 ? argv[2] : "";
    ui::stripes = argc > 3 && std::string(argv[3]) == "cleartype"; // gray otherwise, for pictures that are shown at other sizes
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
    auto pick = [&](State st) { return [&, st](Stage& s) { auto& t = s.view.lib.tracks; s.view.select(int(std::find_if(t.begin(), t.end(), [&](auto& x) { return x.state == st; }) - t.begin()), false); settle(s); }; };
    // Three folders in different states, lists, and any page.
    auto world = [](Stage& s) {
        auto& b = s.backend.add("Techno and other long nights out, the complete collection of everything", "E:\\Archive\\Very long folder names\\That go on and on\\And on\\Until nobody can read them\\Techno", 0);
        auto& c = s.backend.add("Weddings", "D:\\Music\\Weddings", 90);
        for (auto& t : c.lib.tracks) { t.rekordbox = t.serato; t.to_serato = t.to_rekordbox = t.conflict = 0; t.copy_comment = false; t.state = State::synced; }
        c.changed();
        b.phase = Phase::unavailable;
        s.backend.fill_lists();
    };
    auto page = [&](Page p) { return [&, p](Stage& s) { world(s); s.app.go(p, false); settle(s); }; };
    auto setup = [&](auto&& more) { return [&, more](Stage& s) { s.app.go(Page::setup, false); more(s); settle(s); }; };
    for (float k : {1.0f, 1.5f, 2.0f}) {
        const std::string p = std::to_string(int(k * 100)) + "-";
        shot(p + "ready", 1280, 840, k, 1248, settle);
        shot(p + "selected", 1280, 840, k, 1248, chosen);
        shot(p + "syncing", 1280, 840, k, 1248, [&](Stage& s) { settle(s); s.view.on_sync(); s.run(0.72f); });
        shot(p + "done", 1280, 840, k, 1248, [&](Stage& s) { settle(s); s.view.on_sync(); s.run(12); });
        shot(p + "conflict", 1280, 840, k, 1248, pick(State::conflict));
        shot(p + "skipped", 1280, 840, k, 1248, [&](Stage& s) { for (auto& t : s.view.lib.tracks) t.can_start_fresh = true; pick(State::blocked)(s); });
        for (auto [n, i] : {std::pair{"goes", 3}, {"kept", 10}, {"same", 17}}) shot(p + "comment-" + n, 1280, 840, k, 1248, [&, i](Stage& s) { s.view.select(i, false); settle(s); });
        shot(p + "comment-long", 960, 620, k, 1248, [&](Stage& s) { auto& t = s.view.lib.tracks[2]; t.comment = "transition cue into the vocal of the next one, low pass filter broke here, try it with the drums of the one before it and then some"; t.copy_comment = true; t.serato = s.view.lib.tracks[0].serato; s.view.select(2, false); settle(s); });
        shot(p + "comment-long-kept", 960, 620, k, 1248, [&](Stage& s) { auto& t = s.view.lib.tracks[10]; t.comment = t.rekordbox_comment + " " + t.rekordbox_comment + " and a lot more of that"; t.rekordbox_comment = "transition cue into the vocal of the next one, low pass filter broke here, try it with the drums of the one before it"; s.view.select(10, false); settle(s); s.mouse(560, 574); s.run(1); });
        shot(p + "loading", 1280, 840, k, 1248, [&](Stage& s) { s.view.phase = Phase::loading; s.view.stage = "Reading Serato cues"; s.view.done = 512; s.view.total = 1248; s.view.part = 0.41f; settle(s); });
        shot(p + "empty", 1280, 840, k, 0, settle);
        shot(p + "unavailable", 1280, 840, k, 1248, [&](Stage& s) { s.view.phase = Phase::unavailable; settle(s); });
        shot(p + "rekordbox-open", 1280, 840, k, 1248, [&](Stage& s) { s.view.lib.notice = "rekordbox is open. You can sync now. DJSync adds the changes to rekordbox when you close it."; for (auto& t : s.view.lib.tracks) if (t.state == State::pending && !t.to_serato) t.state = State::waiting; s.view.changed(); settle(s); });
        shot(p + "no-results", 1280, 840, k, 1248, [&](Stage& s) { settle(s); s.click(1100, 162); ImGui::GetIO().AddInputCharactersUTF8("gypsy jungle"); settle(s); });
        shot(p + "smallest", 960, 620, k, 1248, chosen);
        shot(p + "small-skipped", 960, 620, k, 1248, [&](Stage& s) { for (auto& t : s.view.lib.tracks) if (t.state == State::blocked) { t.can_start_fresh = true; t.note = explain("only the older Serato cue tag is present"); } pick(State::blocked)(s); s.app.toast("Tried again. The problem is still there."); s.run(0.6f); });
        shot(p + "libraries", 1280, 840, k, 1248, page(Page::libraries));
        shot(p + "libraries-busy", 1280, 840, k, 1248, [&](Stage& s) { world(s); s.app.go(Page::libraries, false); s.app.folders[2]->phase = Phase::loading; s.app.folders[2]->stage = "Reading Serato cues"; s.app.folders[2]->done = 41; s.app.folders[2]->total = 90; s.app.folders[2]->part = 0.45f; s.app.note = "2 items could not be restored:\nSlow Voltage.mp3: the file or its drive is missing.\nUndertow.mp3: another program is using it."; settle(s); s.view.on_sync(); s.run(0.8f); });
        const auto first = [&](auto&& more) { return [&, more](Stage& s) { s.app.go(Page::libraries, false); s.app.folders.clear(); more(s); s.run(1.5f); }; };
        const auto one = [&](auto&& more) { return [&, more](Stage& s) { s.app.folders.clear(); s.app.go(Page::setup, false); more(s); s.run(1); }; };
        shot(p + "first", 1280, 840, k, 0, first([](Stage&) {}));
        shot(p + "first-no-desktop", 1280, 840, k, 0, first([](Stage& s) { s.app.want_desktop = false; }));
        shot(p + "first-on-desktop", 1280, 840, k, 0, first([](Stage& s) { s.app.offer_desktop = false; }));
        shot(p + "first-nothing", 1280, 840, k, 0, first([](Stage& s) { s.app.programs = {}; }));
        shot(p + "first-problems", 1280, 840, k, 0, first([](Stage& s) { s.app.programs.serato = {}; s.app.programs.rekordbox.limit = "this rekordbox version stores cues in a layout DJSync does not know"; }));
        shot(p + "first-unreadable", 1280, 840, k, 0, first([](Stage& s) { s.app.programs.serato.problem = "it could not be read, but you can go on without it: this Serato library is damaged"; s.app.programs.rekordbox.problem = "it could not be read: another program is using it"; }));
        shot(p + "first-small", 960, 620, k, 0, first([](Stage& s) { s.app.programs.rekordbox.file = "C:\\Users\\A person with a very long name\\AppData\\Roaming\\Some other folder that is in the way\\Pioneer\\rekordbox\\master.db"; }));
        shot(p + "setup", 1280, 840, k, 0, one([](Stage&) {}));
        shot(p + "setup-other", 1280, 840, k, 0, one([](Stage& s) { s.app.setup.folder = s.app.setup.own = "E:\\Archive\\Very long folder names\\That go on and on\\And on\\Until nobody can read them\\All of the music I have ever bought and then some more of it"; s.app.setup.chosen = true; }));
        shot(p + "setup-put-off", 1280, 840, k, 0, one([](Stage& s) { s.app.settings.set_up_later = true; s.app.go(Page::libraries, false); }));
        shot(p + "setup-none", 1280, 840, k, 0, one([](Stage& s) { s.app.music.clear(); }));
        shot(p + "setup-looking", 1280, 840, k, 0, one([](Stage& s) { s.app.music.clear(); s.app.music_known = false; }));
        shot(p + "setup-later", 1280, 840, k, 0, setup([](Stage& s) { s.app.music.erase(s.app.music.begin()); }));
        shot(p + "setup-no-rekordbox", 1280, 840, k, 0, setup([](Stage& s) { s.app.programs.rekordbox = {}; }));
        shot(p + "setup-reading", 1280, 840, k, 0, one([](Stage& s) { auto& p = s.app.setup; p.step = Preview::reading; p.folder = "D:\\Music\\House"; p.stage = "Reading Serato cues"; p.done = 512; p.total = 1248; p.part = 0.41f; }));
        shot(p + "setup-preview", 1280, 840, k, 0, one([](Stage& s) { s.backend.fill_preview(s.app); }));
        for (int tab : {1, 2, 3}) shot(p + "setup-tab-" + std::to_string(tab), 1280, 840, k, 0, one([tab](Stage& s) { s.backend.fill_preview(s.app); s.run(0.5f); s.app.show_setup_list(tab); }));
        for (int tab : {0, 2}) shot(p + "setup-none-" + std::to_string(tab), 1280, 840, k, 0, one([tab](Stage& s) { s.backend.fill_preview(s.app); auto& p = s.app.setup; p.lists[tab].clear(); if (!tab) { p.to_serato = p.to_rekordbox = p.comments = 0; p.lists[1].clear(); } s.run(0.5f); s.app.show_setup_list(tab); }));
        shot(p + "small-tab", 960, 620, k, 0, one([](Stage& s) { s.backend.fill_preview(s.app); auto& l = s.app.setup.lists; while (l[2].size() < 10394) l[2].push_back(l[2][0]); while (l[1].size() < 1000) l[1].push_back(l[1][0]); while (l[3].size() < 1000) l[3].push_back(l[3][0]); s.run(0.5f); s.app.show_setup_list(2); }));
        shot(p + "setup-failed", 1280, 840, k, 0, setup([](Stage& s) { s.app.setup.step = Preview::failed; s.app.setup.folder = "D:\\Music\\House"; s.app.setup.problem = "this folder is already part of D:\\Music"; }));
        shot(p + "conflicts", 1280, 840, k, 1248, page(Page::conflicts));
        shot(p + "conflicts-none", 1280, 840, k, 0, [&](Stage& s) { s.app.go(Page::conflicts, false); settle(s); });
        shot(p + "history", 1280, 840, k, 1248, page(Page::history));
        shot(p + "history-none", 1280, 840, k, 0, [&](Stage& s) { s.app.go(Page::history, false); settle(s); });
        shot(p + "settings", 1280, 840, k, 1248, page(Page::settings));
        shot(p + "settings-end", 1280, 840, k, 1248, [&](Stage& s) { page(Page::settings)(s); ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true); s.press(ImGuiKey_Tab); s.run(0.6f); });
        shot(p + "dialog", 1280, 840, k, 1248, [&](Stage& s) { world(s); s.app.ask({"This sync removes cues from 34 tracks", "Cues that you deleted in one program are deleted in the other too. In \xE2\x80\x9CHouse\xE2\x80\x9D that is more than usual, so nothing has been written yet. A backup is made first.", "Remove cues", "Do not sync", {"Slow Voltage (Extended Mix)", "Paper Lanterns", "Undertow", "Everything We Said on the Last Train Home Before the Lights Went Out (Tomas Reyl Extended Afterhours Remix)", "Salt Line", "a", "b", "c"}, {}}); settle(s); });
        const auto logo = [&](auto&& more) { return [&, more](Stage& s) { world(s); s.app.go(Page::libraries, false); settle(s); s.click(60, 24); s.mouse(900, 780); more(s); }; };
        shot(p + "about", 1280, 840, k, 1248, logo([](Stage& s) { s.run(1.2f); }));
        shot(p + "about-small", 960, 620, k, 1248, logo([](Stage& s) { s.run(1.2f); }));
        shot(p + "about-first", 1280, 840, k, 0, first([](Stage& s) { s.run(0.5f); s.click(60, 24); s.mouse(900, 780); }));
        shot(p + "menu", 1280, 840, k, 1248, [&](Stage& s) { page(Page::libraries)(s); s.click(1090, 182); s.mouse(1000, 260); settle(s); });
        shot(p + "toast", 1280, 840, k, 1248, [&](Stage& s) { world(s); s.app.toast("2 tracks could not be written.", "Show"); s.app.settings.frame_times = true; settle(s); });
        shot(p + "fatal", 1280, 840, k, 0, [&](Stage& s) { s.app.fatal = "This data was saved by a newer version of DJSync."; settle(s); });
        using U = app::Update;
        const auto update = [&](U::Step step, auto&& more) { return [&, step, more](Stage& s) { page(Page::libraries)(s); s.app.offer_update("0.2.0"); s.app.fresh.step = step; more(s); s.run(1); }; };
        shot(p + "update", 1280, 840, k, 1248, update(U::offered, [](Stage&) {}));
        shot(p + "update-later", 1280, 840, k, 1248, update(U::offered, [](Stage& s) { s.run(0.5f); s.press(ImGuiKey_Escape); }));
        shot(p + "update-fetching", 1280, 840, k, 1248, update(U::fetching, [](Stage& s) { s.app.fresh.done = 3250000; s.app.fresh.total = 5300736; }));
        shot(p + "update-waiting", 1280, 840, k, 1248, update(U::ready, [](Stage& s) { s.view.on_sync(); }));
        shot(p + "update-restarting", 1280, 840, k, 1248, update(U::swapping, [](Stage&) {}));
        shot(p + "update-failed", 1280, 840, k, 1248, update(U::failed, [](Stage& s) { s.app.fresh.problem = "GitHub could not be reached. Check your internet connection, then try again"; }));
        shot(p + "update-by-hand", 1280, 840, k, 1248, update(U::failed, [](Stage& s) { s.app.fresh.problem = "DJSync could not change the files in its own folder. Download the new version and put it there yourself"; s.app.fresh.by_hand = true; }));
        shot(p + "update-library", 960, 620, k, 1248, [&](Stage& s) { chosen(s); s.app.offer_update("0.2.0"); s.app.toast("Tried again. The problem is still there."); s.run(1); });
        shot(p + "update-first", 1280, 840, k, 0, first([](Stage& s) { s.app.offer_update("0.2.0"); }));
        shot(p + "update-setup", 1280, 840, k, 0, one([](Stage& s) { s.backend.fill_preview(s.app); s.app.offer_update("0.2.0"); }));
        shot(p + "update-setup-small", 960, 620, k, 0, one([](Stage& s) { s.backend.fill_preview(s.app); s.app.offer_update("0.2.0"); }));
        shot(p + "update-settings", 1280, 840, k, 1248, [&](Stage& s) { page(Page::settings)(s); s.app.offer_update("0.2.0"); s.run(0.5f); s.press(ImGuiKey_Escape); ImGui::GetIO().AddKeyEvent(ImGuiMod_Shift, true); s.press(ImGuiKey_Tab); s.run(0.6f); });
        for (auto [n, pg] : {std::pair{"libraries", Page::libraries}, {"conflicts", Page::conflicts}, {"history", Page::history}, {"settings", Page::settings}}) shot(p + "small-" + n, 960, 620, k, 1248, page(pg));
        shot(p + "small-setup", 960, 620, k, 0, one([](Stage&) {}));
        shot(p + "small-preview", 960, 620, k, 0, setup([](Stage& s) { s.backend.fill_preview(s.app); }));
    }
    // The pictures of the download page, at the size they have there and at twice that size: djsync-shots <folder> site-
    auto tidy = [](Stage& s) {
        auto& b = s.backend.add("Techno", "D:\\Music\\Techno", 634);
        auto& c = s.backend.add("Weddings", "D:\\Music\\Weddings", 90);
        for (auto* v : {&b, &c}) { for (auto& t : v->lib.tracks) { t.rekordbox = t.serato; t.to_serato = t.to_rekordbox = t.conflict = 0; t.copy_comment = false; t.state = State::synced; } v->changed(); }
        s.backend.fill_lists();
        for (auto& h : s.app.history) if (h.folder.size() > 12) h.folder = "Techno";
        for (auto& t : s.view.lib.tracks) if (t.title.size() > 80) { t.title = "Last Train Home (Tomas Reyl Remix)"; t.artist = "Nora Falk"; }
        for (auto& r : s.app.conflicts) if (r.title.size() > 80) { r.title = "Last Train Home (Tomas Reyl Remix)"; r.artist = "Nora Falk"; }
        s.view.changed();
    };
    for (float k : {1.0f, 2.0f}) {
        const std::string p = "site-" + std::to_string(int(k)) + "-";
        const auto on = [&](Page pg) { return [&, pg](Stage& s) { tidy(s); s.app.go(pg, false); settle(s); }; };
        const auto start = [&](Page pg, auto&& more) { return [&, pg, more](Stage& s) { s.app.go(pg, false); s.app.folders.clear(); more(s); s.run(1.5f); }; };
        shot(p + "library", 1120, 720, k, 1248, [&](Stage& s) { tidy(s); s.app.conflicts.clear(); chosen(s); });
        shot(p + "syncing", 1120, 640, k, 1248, [&](Stage& s) { tidy(s); s.app.conflicts.clear(); settle(s); s.view.on_sync(); s.run(1.2f); });
        shot(p + "waiting", 1120, 640, k, 1248, [&](Stage& s) { tidy(s); s.app.conflicts.clear(); s.view.lib.notice = "rekordbox is open. You can sync now. DJSync adds the changes to rekordbox when you close it."; for (auto& t : s.view.lib.tracks) if (t.state == State::pending && !t.to_serato) t.state = State::waiting; s.view.changed(); settle(s); });
        shot(p + "libraries", 1120, 640, k, 1248, on(Page::libraries));
        shot(p + "conflicts", 1120, 640, k, 1248, on(Page::conflicts));
        shot(p + "history", 1120, 640, k, 1248, on(Page::history));
        shot(p + "settings", 1120, 640, k, 1248, on(Page::settings));
        shot(p + "update", 1120, 640, k, 1248, [&](Stage& s) { on(Page::libraries)(s); s.app.offer_update("0.2.0"); s.run(1); });
        shot(p + "found", 1120, 720, k, 0, start(Page::libraries, [](Stage&) {}));
        shot(p + "folder", 1120, 720, k, 0, start(Page::setup, [](Stage&) {}));
        shot(p + "review", 1120, 720, k, 0, start(Page::setup, [](Stage& s) {
            s.backend.fill_preview(s.app);
            for (auto& l : s.app.setup.lists) for (auto& r : l) if (r.title.size() > 90) r.title = "Last Train Home (Tomas Reyl Remix)  \xE2\x80\x93  Nora Falk";
        }));
    }
    // The flyout and the menu of the tray icon, over a dark and a light desktop, and over the download page.
    using ui::Popup;
    for (float k : {1.0f, 1.5f, 2.0f}) for (int over : {0, 1, 2}) {
        const std::string p = over == 2 ? "site-" + std::to_string(int(k)) + "-tray-" : "tray-" + std::to_string(int(k * 100)) + (over == 1 ? "-light-" : "-dark-");
        if (over == 2 && k == 1.5f) continue;
        auto tray = [&](const char* name, Popup what, int tracks, auto&& more) {
            const float edge = ui::size::flyout_shadow * 2;
            const int w = int((what == Popup::menu ? ui::size::menu_w : ui::size::flyout_w) + edge), h = int((what == Popup::menu ? ui::size::menu_pad * 2 + ui::size::menu_row * 4 : ui::size::flyout_h) + edge);
            shot(p + name, w, h, k, tracks, [&, what](Stage& s) {
                s.app.started = true;
                s.back = over == 2 ? ui::color::canvas : over == 1 ? IM_COL32(236, 236, 240, 255) : IM_COL32(34, 40, 52, 255);
                s.draw = [&s, what] { s.app.update(false); s.app.popup(what, {0, 0, float(s.w), float(s.h)}, false); };
                more(s);
                settle(s);
            });
        };
        auto quiet = [](Stage& s) { for (auto& t : s.view.lib.tracks) { t.to_serato = t.to_rekordbox = t.conflict = 0; t.copy_comment = false; t.state = State::synced; } s.view.changed(); s.view.phase = Phase::done; };
        tray("menu", Popup::menu, 90, [&](Stage& s) { quiet(s); s.app.starts_with_windows = true; s.mouse(60, 60); });
        tray("synced", Popup::flyout, 90, quiet);
        tray("to-sync", Popup::flyout, 1248, [](Stage&) {});
        tray("syncing", Popup::flyout, 1248, [&](Stage& s) { settle(s); s.view.on_sync(); });
        tray("update", Popup::flyout, 90, [&](Stage& s) { quiet(s); s.app.offer_update("0.2.0"); });
        tray("none", Popup::flyout, 0, [](Stage& s) { s.app.folders.clear(); });
        tray("waiting", Popup::flyout, 90, [&](Stage& s) { quiet(s); s.view.lib.queued = true; s.view.lib.waiting = {6, 0}; });
        tray("fatal", Popup::flyout, 0, [](Stage& s) { s.app.fatal = "This data was saved by a newer version of DJSync."; });
        tray("everything", Popup::flyout, 1248, [&](Stage& s) { world(s); s.view.held = "34 tracks"; s.view.lib.queued = true; s.view.lib.waiting = {12, 3}; s.view.lib.notice = "This rekordbox library has a layout that DJSync does not know. It is only read, never changed."; s.view.lib.notice_warns = true; s.app.toast("2 tracks could not be written.", "Show"); });
    }
    for (int i = 0; i < 5; i++) shot("about-in-" + std::to_string(i), 1280, 840, 1, 1248, [&](Stage& s) { world(s); s.app.go(Page::libraries, false); settle(s); s.click(60, 24); s.run(0.04f + 0.07f * float(i)); });
    for (int n : {1, 2, 3, 4, 5}) shot("about-focus-" + std::to_string(n), 1280, 840, 1, 1248, [&](Stage& s) { page(Page::libraries)(s); s.click(60, 24); s.run(0.6f); for (int i = 0; i < n; i++) s.press(ImGuiKey_Tab); s.run(0.3f); });
    shot("about-link", 1280, 840, 1, 1248, [&](Stage& s) { page(Page::libraries)(s); s.click(60, 24); s.run(0.8f); s.mouse(740, 544); s.run(0.3f); });
    shot("about-escape", 1280, 840, 1, 1248, [&](Stage& s) { page(Page::libraries)(s); s.click(60, 24); s.run(0.8f); s.press(ImGuiKey_Escape); s.run(0.5f); });
    shot("about-beside", 1280, 840, 1, 1248, [&](Stage& s) { page(Page::libraries)(s); s.click(60, 24); s.run(0.8f); s.click(200, 700); s.run(0.5f); });
    shot("about-go", 1280, 840, 1, 1248, [&](Stage& s) { page(Page::libraries)(s); s.click(60, 24); s.run(0.8f); s.click(340, 24); s.run(0.5f); });
    shot("about-update", 1280, 840, 1, 1248, [&](Stage& s) { page(Page::libraries)(s); s.click(60, 24); s.run(0.8f); s.app.offer_update("0.2.0"); s.run(0.6f); });
    shot("about-question", 1280, 840, 1, 1248, [&](Stage& s) { page(Page::libraries)(s); s.click(60, 24); s.run(0.8f); s.app.ask({"Remove this folder?", "Your music and cues stay as they are.", "Remove", "Cancel", {}, {}}); s.run(0.6f); });
    shot("hover-logo", 1280, 840, 1, 1248, [&](Stage& s) { page(Page::libraries)(s); s.mouse(60, 24); s.run(0.3f); });
    shot("libraries-held", 1280, 840, 1, 1248, [&](Stage& s) { world(s); s.view.held = "34 tracks"; s.app.go(Page::libraries, false); settle(s); });
    shot("closing", 1280, 840, 1, 1248, [&](Stage& s) { world(s); s.app.closing(); settle(s); });
    shot("large", 2560, 1400, 1, 5000, chosen);
    shot("large-libraries", 2560, 1400, 1, 1248, page(Page::libraries));
    shot("large-history", 2560, 1400, 1, 1248, page(Page::history));
    shot("maximized-1080", 1920, 1040, 1, 1248, chosen);
    shot("hover-cue", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.mouse(532, 250); s.run(0.3f); });
    shot("hover-button", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.mouse(1180, 92); s.run(0.3f); });
    shot("pressed-button", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.mouse(1180, 92); s.frame(); s.frame(); ImGui::GetIO().AddMouseButtonEvent(0, true); s.run(0.3f); });
    shot("focus-button", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); for (int i = 0; i < 6; i++) s.press(ImGuiKey_Tab); s.run(0.3f); });
    shot("focus-row", 1280, 840, 1, 1248, [&](Stage& s) { page(Page::libraries)(s); for (int i = 0; i < 6; i++) s.press(ImGuiKey_Tab); s.run(0.3f); });
    for (int n : {1, 2, 3, 4}) shot("update-focus-" + std::to_string(n), 1280, 840, 1, 1248, [&](Stage& s) { page(Page::libraries)(s); s.app.offer_update("0.2.0"); s.run(0.5f); for (int i = 0; i < n; i++) s.press(ImGuiKey_Tab); s.run(0.3f); });
    shot("update-focus-first", 1280, 840, 1, 0, [&](Stage& s) { s.app.go(Page::libraries, false); s.app.folders.clear(); s.app.offer_update("0.2.0"); s.run(0.5f); for (int i = 0; i < 3; i++) s.press(ImGuiKey_Tab); s.run(0.3f); });
    shot("focus-toggle", 1280, 840, 1, 1248, [&](Stage& s) { page(Page::settings)(s); for (int i = 0; i < 12; i++) s.press(ImGuiKey_Tab); s.run(0.3f); });
    shot("keys-list", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.click(300, 500); for (int i = 0; i < 14; i++) s.press(ImGuiKey_DownArrow); s.run(0.3f); });
    shot("filter-conflicts", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.click(290, 162); s.run(0.6f); });
    shot("filter-skipped", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.view.set_filter(3); s.run(0.6f); });
    shot("scrolled", 1280, 840, 1, 1248, [&](Stage& s) { settle(s); s.mouse(600, 500); for (int i = 0; i < 8; i++) { ImGui::GetIO().AddMouseWheelEvent(0, -1); s.frame(); } s.run(0.6f); });
    for (int i = 0; i < 3; i++) shot("caption-" + std::to_string(i), 1280, 840, 1, 0, [&](Stage& s) { settle(s); ui::shell.maximized = i == 1; s.mouse(1280 - 46 * float(i) - 23, 24); s.run(0.3f); });
    if (std::string("film").find(only) != std::string::npos || only == "film") {
        Stage s(1280, 840, 1, 260);
        s.frame();
        world(s);
        s.app.go(Page::libraries, false);
        s.run(0.8f);
        s.record(dir / "film.mp4");
        s.mouse(600, 300); s.run(0.4f);
        s.click(400, 182); s.run(0.8f);  // into the folder
        s.click(1180, 92);               // sync
        s.mouse(1100, 420);
        s.run(4.2f);
        s.click(300, 340); s.run(0.8f);
        s.click(195, 162); s.run(0.7f);
        s.click(100, 162); s.run(0.7f);
        s.click(250, 24); s.run(1.0f);   // Conflicts
        s.click(340, 24); s.run(0.8f);   // History
        s.click(1070, 200); s.run(0.9f);
        s.press(ImGuiKey_Escape); s.run(0.6f);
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
