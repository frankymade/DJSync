#include "ui/fonts.hpp"
#include "misc/freetype/imgui_freetype.h"
#include <Windows.h>
#include <string>

namespace ui {

static ImFont* embedded(int id, float line_height, bool fallback) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    void* data = g ? LockResource(g) : nullptr;
    IM_ASSERT(data && "font missing from the exe");
    ImFontConfig c;
    c.FontDataOwnedByAtlas = false;
    c.ExtraSizeScale = line_height; // so a size means the same as in a design tool, not the height of a whole line
    c.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
    auto& atlas = *ImGui::GetIO().Fonts;
    ImFont* f = atlas.AddFontFromMemoryTTF(data, int(SizeofResource(nullptr, r)), 16, &c);
    if (!fallback) return f;
    // Track names in other scripts use the fonts Windows already has. Mapped, so only the glyphs used are read from disk.
    struct Mapped { void* data; int size; };
    static const std::vector<Mapped> system = [] {
        std::vector<Mapped> out;
        wchar_t dir[MAX_PATH];
        if (!GetWindowsDirectoryW(dir, MAX_PATH)) return out;
        for (const wchar_t* name : {L"segoeui.ttf", L"YuGothM.ttc", L"malgun.ttf", L"msyh.ttc", L"seguisym.ttf"}) {
            HANDLE h = CreateFileW((std::wstring(dir) + L"\\Fonts\\" + name).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr);
            if (h == INVALID_HANDLE_VALUE) continue;
            LARGE_INTEGER n{};
            GetFileSizeEx(h, &n);
            HANDLE m = CreateFileMappingW(h, nullptr, PAGE_READONLY, 0, 0, nullptr);
            void* p = m ? MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0) : nullptr;
            if (m) CloseHandle(m);
            CloseHandle(h);
            if (p) out.push_back({p, int(n.QuadPart)});
        }
        return out;
    }();
    c.MergeMode = true;
    for (auto& s : system) atlas.AddFontFromMemoryTTF(s.data, s.size, 16, &c);
    return f;
}

void load_fonts() {
    constexpr float inter = 1.21f, sora = 1.26f;
    fonts.regular = embedded(font_regular, inter, true);
    fonts.medium = embedded(font_medium, inter, true);
    fonts.semibold = embedded(font_semibold, inter, true);
    fonts.display = embedded(font_display, sora, true);
    fonts.icons = embedded(font_icons, 1, false);
}

} // namespace ui
