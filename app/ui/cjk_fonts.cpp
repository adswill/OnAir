#include "cjk_fonts.h"
#include "i18n/i18n.h"
#include "dect2/common/inflate.h"
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace cjk {
namespace data {
extern const unsigned char regular[], bold[], hebrew[];
extern const size_t regularSize, boldSize, hebrewSize;
}

std::vector<uint8_t> regularFontData() {
    std::vector<uint8_t> raw;
    if (!dect2::inflateRaw(data::regular, data::regularSize, raw)) raw.clear();
    return raw;
}

void configureBase(ImFontConfig& config) {
    if (std::strcmp(i18n::current(), "zh") != 0) return;
    static const ImWchar exclude[] = {0x2e80, 0x9fff, 0xa960, 0xa97f, 0xac00, 0xd7ff, 0xf900, 0xfaff, 0xff00, 0xffef, 0};
    config.GlyphExcludeRanges = exclude;
}

// Noto Sans Hebrew for U+0590-U+05FF (pager Hebrew text), at the base size; the Latin fonts have no Hebrew glyphs
static void mergeHebrew(ImGuiIO& io, ImFont* font) {
    static std::vector<uint8_t> raw;
    if (raw.empty() && (!dect2::inflateRaw(data::hebrew, data::hebrewSize, raw) || raw.empty())) return;
    static const ImWchar range[] = {0x0590, 0x05FF, 0};
    ImFontConfig config;
    config.MergeMode = true;
    config.DstFont = font;
    config.FontDataOwnedByAtlas = false;
    config.GlyphRanges = range;
    std::snprintf(config.Name, sizeof config.Name, "Noto Sans Hebrew");
    io.Fonts->AddFontFromMemoryTTF(raw.data(), (int)raw.size(), font->Sources[0]->SizePixels, &config);
}

void merge(ImGuiIO& io, ImFont* font, Weight weight) {
    mergeHebrew(io, font);
    if (std::strcmp(i18n::current(), "zh") != 0) return;
    static std::vector<uint8_t> fonts[2];
    auto& raw = fonts[weight];
    if (raw.empty()) {
        const unsigned char* bytes[] = {data::regular, data::bold};
        const size_t sizes[] = {data::regularSize, data::boldSize};
        if (!dect2::inflateRaw(bytes[weight], sizes[weight], raw) || raw.empty()) {
            std::fprintf(stderr, "Could not load the bundled Chinese font\n");
            std::abort();   // a corrupt embedded resource must not silently change the font family
        }
    }
    ImFontConfig config;
    config.MergeMode = true;
    config.DstFont = font;
    config.FontDataOwnedByAtlas = false;   // shared across font roles, sizes and contexts
    const char* names[] = {"Noto Sans CJK SC Regular subset", "Noto Sans CJK SC Bold subset"};
    std::snprintf(config.Name, sizeof config.Name, "%s", names[weight]);
    // Noto 2.004 has a 1000-unit em in a 1448-unit ascender/descender box.
    // stb scales by that larger box; normalize to a 0.9-line em so Chinese remains
    // readable alongside Inter/Menlo without overflowing the base font's line height.
    // Use the base reference size, not a fixed 13px, for identical scaling in every role.
    constexpr float lineBoxToEm = 1448.f / 1000.f;
    const float size = font->Sources[0]->SizePixels * lineBoxToEm * 0.9f;
    io.Fonts->AddFontFromMemoryTTF(raw.data(), (int)raw.size(), size, &config);
}
}
