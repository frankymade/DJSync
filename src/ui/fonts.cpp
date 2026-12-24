#include "ui/fonts.hpp"
#include "imgui_internal.h"
#include "misc/freetype/imgui_freetype.h"
#include <ft2build.h>
#include FT_FREETYPE_H
#include FT_OUTLINE_H
#include FT_SIZES_H
#include <Windows.h>
#include <algorithm>
#include <map>
#include <string>

namespace ui {

// The stock loader puts every letter on whole pixels, which makes the gaps uneven and some stems gray. This one keeps the exact
// width of each letter and stores it four times as wide as it is shown, so it can stand anywhere between two pixels.
// It shares everything else with the stock loader, whose per-font and per-size data both start with the FreeType object.
constexpr int kFine = 4, kEdge = 3; // empty columns at both sides, for the neighbor stripes

static FT_Face face_of(const ImFontConfig* src) { return *static_cast<FT_Face*>(src->FontLoaderData); }

static bool load_glyph(ImFontAtlas* atlas, ImFontConfig* src, ImFontBaked* baked, void* sized, int index, ImFontGlyph* out, float* advance_only) {
    FT_Face face = face_of(src);
    FT_Activate_Size(*static_cast<FT_Size*>(sized));
    // Light hinting moves outlines only up and down: letters keep sharp tops and feet and their own shape.
    if (FT_Load_Glyph(face, FT_UInt(index), FT_LOAD_NO_BITMAP | FT_LOAD_TARGET_LIGHT)) return false;
    FT_GlyphSlot slot = face->glyph;
    const float advance = float(slot->linearHoriAdvance) / 65536;
    if (advance_only) { *advance_only = advance; return true; }
    out->AdvanceX = advance;
    if (slot->format != FT_GLYPH_FORMAT_OUTLINE) return false;
    const FT_Matrix wide{kFine * 0x10000, 0, 0, 0x10000};
    FT_Outline_Transform(&slot->outline, &wide);
    if (FT_Render_Glyph(slot, FT_RENDER_MODE_NORMAL)) return false;
    const FT_Bitmap& b = slot->bitmap;
    if (!b.width || !b.rows) return true;
    const int w = int(b.width) + kFine - 1 + kEdge * 2, h = int(b.rows);
    const ImFontAtlasRectId id = ImFontAtlasPackAddRect(atlas, w, h);
    if (id == ImFontAtlasRectId_Invalid) return false;
    atlas->Builder->TempBuffer.resize(w * h * 4);
    auto* to = reinterpret_cast<ImU32*>(atlas->Builder->TempBuffer.Data);
    for (int y = 0; y < h; y++) {
        const unsigned char* row = b.buffer + y * b.pitch;
        for (int x = 0; x < w; x++) {
            int sum = 0; // each column is the average over one whole pixel around it
            for (int k = 0; k < kFine; k++) if (const int i = x - kEdge - k; i >= 0 && i < int(b.width)) sum += row[i];
            to[y * w + x] = IM_COL32(254, 254, 254, (sum + kFine / 2) / kFine); // not quite white, which tells the shader that this is a letter
        }
    }
    out->X0 = (float(slot->bitmap_left - kEdge) - (kFine - 1) / 2.0f) / kFine;
    out->X1 = out->X0 + float(w) / kFine;
    out->Y0 = float(-slot->bitmap_top) + baked->Ascent;
    out->Y1 = out->Y0 + float(h);
    out->Visible = true;
    out->PackId = id;
    ImFontAtlasBakedSetFontGlyphBitmap(atlas, baked, src, out, ImFontAtlasPackGetRect(atlas, id), reinterpret_cast<const unsigned char*>(to), ImTextureFormat_RGBA32, w * 4);
    return true;
}
static const ImFontLoader* text_loader() {
    static const ImFontLoader l = [] { ImFontLoader v = *ImGuiFreeType::GetFontLoader(); v.FontBakedLoadGlyph = load_glyph; return v; }();
    return &l;
}

static std::map<ImFont*, std::vector<short>> pairs; // in font units, looked up once
float kerning(ImFont* f, float size, unsigned a, unsigned b) {
    if (a <= ' ' || b <= ' ') return 0;
    const ImFontConfig* src = f->Sources[0];
    FT_Face face = face_of(src);
    auto look_up = [&]() -> short {
        const FT_UInt i = FT_Get_Char_Index(face, a), j = FT_Get_Char_Index(face, b);
        FT_Vector v{};
        return !i || !j || FT_Get_Kerning(face, i, j, FT_KERNING_UNSCALED, &v) ? short(0) : short(v.x);
    };
    short k;
    if (a < 128 && b < 128) {
        auto& t = pairs[f];
        if (t.empty()) t.assign(128 * 128, SHRT_MIN);
        short& s = t[a * 128 + b];
        if (s == SHRT_MIN) s = look_up();
        k = s;
    } else k = look_up();
    return k * size * src->ExtraSizeScale / float(face->ascender - face->descender);
}

static ImFont* embedded(int id, float line_height, bool fallback) {
    HRSRC r = FindResourceW(nullptr, MAKEINTRESOURCEW(id), RT_RCDATA);
    HGLOBAL g = r ? LoadResource(nullptr, r) : nullptr;
    void* data = g ? LockResource(g) : nullptr;
    IM_ASSERT(data && "font missing from the exe");
    ImFontConfig c;
    c.FontDataOwnedByAtlas = false;
    c.ExtraSizeScale = line_height; // so a size means the same as in a design tool, not the height of a whole line
    c.FontLoaderFlags = ImGuiFreeTypeLoaderFlags_LightHinting;
    if (fallback) c.FontLoader = text_loader(); // icons stay as they are, on whole pixels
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
    for (ImFont* f : ImGui::GetIO().Fonts->Fonts) pairs.erase(f); // left from a font that lived at the same address
}

} // namespace ui
