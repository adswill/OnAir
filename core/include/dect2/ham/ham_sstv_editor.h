// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// SSTV picture editor, the part without a screen: a layout (background picture, header bar, image layers with a border, text layers with
// a font, size, colour, shadow, gradient fill, rotation, vertical stacking and slashed zero) is drawn into an RGB picture of the SSTV
// mode's size, and saved to / read from JSON. The transmit panel (app/panels/sstv_editor_ui.cpp) only edits the layout and shows this
// picture; what is sent is exactly the picture rendered here. Text is drawn with stb_truetype (the copy that comes with Dear ImGui).
#pragma once
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

namespace dect2::ham::sstved {

// Colours are 0xRRGGBB.
struct Layer {
    enum Kind { Image = 0, Text = 1 } kind = Text;
    int x = 0, y = 0;                 // top-left of the layer's box in picture pixels (a text box is the unrotated text)
    // Image
    std::string path;                 // PNG, BMP or PPM
    int w = 0, h = 0;                 // the box the picture is scaled into
    int borderW = 0;                  // border inside the box edge, 0 = none
    uint32_t borderColor = 0xFFFFFF;
    // Text
    std::string text;
    std::string fontPath;             // a .ttf / .otf file; empty = the default font
    int sizePx = 24;                  // em height in pixels
    uint32_t color = 0xFFFFFF;
    bool shadow = false;
    uint32_t shadowColor = 0x000000;
    int shadowDx = 2, shadowDy = 2;
    bool gradient = false;            // fill from `color` to `color2` across the text box
    uint32_t color2 = 0xFFFF00;
    bool gradientVertical = true;     // true: top to bottom, false: left to right
    double rotation = 0;              // degrees, clockwise, about the box centre
    bool vertical = false;            // characters stacked top to bottom
    bool slashedZero = false;
};

struct Header {
    bool enabled = true;
    std::string text;
    int height = 24;                  // rows of the bar
    int sizePx = 16;
    uint32_t textColor = 0xFFFFFF;
    uint32_t color1 = 0x1B3A8C, color2 = 0x5B8DEF;   // the bar's gradient, left to right (top to bottom when headerVertical)
    bool vertical = false;
    bool slashedZero = false;
    std::string fontPath;
};

struct Layout {
    std::string background;           // picture file, scaled to fill the canvas; empty = dark grey
    uint32_t backgroundColor = 0x202020;
    Header header;
    std::vector<Layer> layers;        // drawn in order: the last one is on top
};

// "OnAir <version> <callsign>"
std::string headerText(const std::string& version, const std::string& callsign);
Layout defaultLayout(const std::string& version, const std::string& callsign);

std::string toJson(const Layout& l);
bool fromJson(const std::string& json, Layout& out, std::string& err);

struct Box { int x0 = 0, y0 = 0, x1 = 0, y1 = 0; };   // x1, y1 exclusive

class Renderer {
public:
    Renderer();
    ~Renderer();
    // The default font (TrueType bytes). False when it is not one.
    bool setDefaultFont(std::shared_ptr<const std::vector<uint8_t>> ttf);
    bool hasDefaultFont() const;
    // The layout as w * h RGB bytes. Missing files and fonts are skipped (the font falls back to the default one); `warn` says what.
    void render(const Layout& l, int w, int h, std::vector<uint8_t>& rgb, std::string* warn = nullptr);
    // The layer's bounding box in the picture (rotated text: the box around the rotated rectangle), for clicks and selection frames
    Box bounds(const Layer& l);
    Box headerBounds(const Header& h, int w);
    // the text's own box size in pixels (unrotated)
    void measure(const Layer& l, int& w, int& h);
    // drops decoded pictures and fonts (after the files changed)
    void clearCaches();

private:
    struct Impl;
    std::unique_ptr<Impl> p_;
};

// PPM (P6) bytes of an RGB picture, for the transmitter's picture file
std::string ppmBytes(int w, int h, const std::vector<uint8_t>& rgb);

}  // namespace dect2::ham::sstved
