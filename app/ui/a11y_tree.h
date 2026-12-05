// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Screen reader support (#667): the accessibility tree that VoiceOver, NVDA / Narrator and Orca read. ImGui draws every control itself, so the
// operating system sees one blank window; app/ui/a11y_tree.cpp collects every item ImGui adds in a frame (hooks in third_party/imgui:
// ImGuiA11yItemHook / InfoHook / ValueHook / TextHook) and hands it to AccessKit (accesskit-c), which speaks the platform's accessibility API.
// This header is the pure part: one ImGui item -> one node (role, name, value, states), the node ids, the change hash. No ImGui, no AccessKit,
// so tests/app/test_a11y_tree.cpp checks the very functions the app uses.
#pragma once
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include "a11y_speech.h"

struct GLFWwindow;

namespace a11y {

// ImGuiItemStatusFlags_* that the widgets report (third_party/imgui/imgui_internal.h; a11y_tree.cpp checks they match)
constexpr int kStOpenable = 1 << 20, kStOpened = 1 << 21, kStCheckable = 1 << 22, kStChecked = 1 << 23, kStInputable = 1 << 24;
// ImGuiA11yValue_* (third_party/imgui/imgui.h; a11y_tree.cpp checks they match): what kind of widget sent its value text
enum ValueKind { kVkNone = 0, kVkSlider = 1, kVkDrag = 2, kVkInputScalar = 3, kVkInputText = 4, kVkPassword = 5, kVkCombo = 6, kVkRadio = 7,
                 kVkSelectable = 8, kVkTab = 9, kVkLink = 10, kVkMenuItem = 11, kVkMenu = 12 };

enum class Role : uint8_t { Window, Group, Button, CheckBox, RadioButton, Slider, SpinButton, TextInput, PasswordInput, ComboBox, MenuItem, Menu,
                            Tab, Disclosure, Label, Link, Status };

// One item of a frame as the ImGui hooks saw it. A widget sends ItemAdd (rectangle), then Info (label, status) and maybe Value; a Text() sends Text only.
struct RawItem {
    uint32_t id = 0;          // the ImGui id (0 for text)
    uint32_t window = 0;      // the ImGui root window it was drawn in
    std::string label;        // the ImGui label, with its "##" part
    int status = 0;           // ImGuiItemStatusFlags
    bool hasInfo = false;     // a widget reported itself (items without it, like plots and child windows, are not exposed)
    int valueKind = kVkNone;
    std::string value;
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool isText = false;
    bool disabled = false;
};

// One node of the tree (AccessKit's node, minus AccessKit)
struct Node {
    uint64_t id = 0;
    Role role = Role::Group;
    std::string name, value, description;   // description: the tooltip of the item
    int toggled = -1;    // -1: not a toggle; 0 / 1
    int expanded = -1;   // -1: cannot open; 0 / 1
    int selected = -1;   // -1: not selectable; 0 / 1 (tabs, radio buttons, list rows)
    float x0 = 0, y0 = 0, x1 = 0, y1 = 0;
    bool focusable = false, disabled = false, live = false;
    std::vector<uint64_t> children;
};

// Node ids: the root, the live region, ImGui items, ImGui windows and texts in separate ranges so they never collide
constexpr uint64_t kRootId = 1, kLiveId = 2;
inline uint64_t itemNodeId(uint32_t imguiId) { return (1ull << 32) | imguiId; }
inline uint64_t windowNodeId(uint32_t imguiId) { return (2ull << 32) | imguiId; }
inline uint64_t textNodeId(uint32_t window, uint32_t ordinal) { return (3ull << 32) | (uint64_t)((window * 2654435761u) ^ (ordinal * 40503u + ordinal)); }
inline bool isItemNode(uint64_t node) { return (node >> 32) == 1; }
inline uint32_t imguiIdOf(uint64_t node) { return (uint32_t)(node & 0xffffffffu); }

// Icon glyphs (Unicode private use area, as icon fonts use) dropped, leading spaces and trailing spaces / colons trimmed, at most 400 bytes.
inline std::string withoutIcons(const std::string& s) {
    std::string out;
    for (size_t i = 0; i < s.size();) {
        const unsigned char c = (unsigned char)s[i];
        size_t n = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : (c >> 3) == 30 ? 4 : 1;
        if (i + n > s.size()) n = 1;
        bool icon = false;
        if (n == 3) { const unsigned cp = ((c & 0x0f) << 12) | (((unsigned char)s[i + 1] & 0x3f) << 6) | ((unsigned char)s[i + 2] & 0x3f); icon = cp >= 0xE000 && cp <= 0xF8FF; }
        if (n == 4) { const unsigned cp = ((c & 0x07) << 18) | (((unsigned char)s[i + 1] & 0x3f) << 12); icon = cp >= 0xF0000; }
        if (!icon) out.append(s, i, n);
        i += n;
    }
    size_t b = 0;
    while (b < out.size() && out[b] == ' ') b++;
    out.erase(0, b);
    while (!out.empty() && (out.back() == ' ' || out.back() == ':')) out.pop_back();
    if (out.size() > 400) { out.resize(400); while (!out.empty() && ((unsigned char)out.back() & 0xC0) == 0x80) out.pop_back(); if (!out.empty() && (unsigned char)out.back() >= 0xC0) out.pop_back(); }
    return out;
}

// The name of a widget: its label without the "##" part and without icons; an icon-only widget gets its hidden name ("##Play" -> "Play").
inline std::string spokenName(const std::string& label) {
    std::string out = withoutIcons(visibleLabel(label));
    if (out.empty()) out = withoutIcons(idName(label));
    return out;
}

// One raw item -> one node. false: the item is not shown to the screen reader (no widget info, or nothing to say).
inline bool mapItem(const RawItem& it, Node& n) {
    n = Node();
    n.x0 = it.x0; n.y0 = it.y0; n.x1 = it.x1; n.y1 = it.y1;
    n.disabled = it.disabled;
    if (it.isText) {
        n.role = Role::Label;
        n.name = withoutIcons(it.label);   // a text is not a widget: its "##" is shown as it is, but icons still go
        if (n.name.empty()) return false;
        return true;
    }
    if (!it.hasInfo && it.valueKind == kVkNone) return false;
    n.id = itemNodeId(it.id);
    n.name = spokenName(it.label);
    n.focusable = !it.disabled;
    const bool on = (it.status & kStChecked) != 0;
    switch (it.valueKind) {
        case kVkSlider: n.role = Role::Slider; n.value = it.value; break;
        case kVkDrag: case kVkInputScalar: n.role = Role::SpinButton; n.value = it.value; break;
        case kVkInputText: n.role = Role::TextInput; n.value = it.value; break;
        case kVkPassword: n.role = Role::PasswordInput; break;
        case kVkCombo: n.role = Role::ComboBox; n.value = it.value; n.expanded = (it.status & kStOpened) ? 1 : 0; break;
        case kVkRadio: n.role = Role::RadioButton; n.selected = it.value == "1"; n.toggled = it.value == "1"; break;
        case kVkSelectable: n.role = Role::Button; if (it.value == "1") n.selected = 1; break;
        case kVkTab: n.role = Role::Tab; n.selected = it.value == "1"; break;
        case kVkLink: n.role = Role::Link; break;
        case kVkMenuItem: n.role = Role::MenuItem; if (it.value == "1") n.toggled = 1; break;
        case kVkMenu: n.role = Role::Menu; n.expanded = (it.status & kStOpened) ? 1 : 0; break;
        default:
            if (it.status & kStCheckable) { n.role = Role::CheckBox; n.toggled = on ? 1 : 0; }
            else if (it.status & kStOpenable) { n.role = Role::Disclosure; n.expanded = (it.status & kStOpened) ? 1 : 0; }
            else if (it.status & kStInputable) { n.role = Role::TextInput; n.value = it.value; }
            else n.role = Role::Button;
            break;
    }
    return true;
}

// The change hash of a whole tree (FNV-1a over every field): the platform is told only when it changes.
inline uint64_t treeHash(const std::vector<Node>& nodes, uint64_t focus) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const void* p, size_t n) { const unsigned char* b = (const unsigned char*)p; for (size_t i = 0; i < n; i++) { h ^= b[i]; h *= 1099511628211ull; } };
    auto mixS = [&](const std::string& s) { mix(s.data(), s.size()); const char z = 0; mix(&z, 1); };
    mix(&focus, sizeof focus);
    for (const Node& n : nodes) {
        mix(&n.id, sizeof n.id); mix(&n.role, sizeof n.role); mixS(n.name); mixS(n.value); mixS(n.description);
        const int st[4] = {n.toggled, n.expanded, n.selected, (n.focusable ? 1 : 0) | (n.disabled ? 2 : 0) | (n.live ? 4 : 0)};
        mix(st, sizeof st);
        const int r[4] = {(int)n.x0, (int)n.y0, (int)n.x1, (int)n.y1};   // whole points: sub-pixel jitter is no change
        mix(r, sizeof r);
        for (uint64_t c : n.children) mix(&c, sizeof c);
    }
    return h;
}

// A window of the frame: its id, title and rectangle, and its items in the order they were drawn
struct RawWindow { uint32_t id = 0; std::string title; float x0 = 0, y0 = 0, x1 = 0, y1 = 0; std::vector<RawItem> items; };

// The whole frame -> nodes. nodes[0] is the root (all windows with something to say, then the live region if `liveText` is not empty).
// An item id seen twice in a frame keeps its first node (ImGui allows the clash; the platform does not).
inline std::vector<Node> buildTree(const std::vector<RawWindow>& windows, const std::string& appName, const std::string& liveText, float width, float height) {
    std::vector<Node> out;
    out.emplace_back();
    out[0].id = kRootId; out[0].role = Role::Window; out[0].name = appName; out[0].x1 = width; out[0].y1 = height;
    std::unordered_set<uint64_t> seen;
    for (const RawWindow& w : windows) {
        Node wn;
        wn.id = windowNodeId(w.id); wn.role = Role::Group; wn.name = spokenName(w.title);
        wn.x0 = w.x0; wn.y0 = w.y0; wn.x1 = w.x1; wn.y1 = w.y1;
        std::vector<Node> kids;
        uint32_t ordinal = 0;
        for (const RawItem& it : w.items) {
            Node n;
            if (!mapItem(it, n)) continue;
            if (it.isText) n.id = textNodeId(w.id, ordinal++);
            if (!seen.insert(n.id).second) continue;
            wn.children.push_back(n.id);
            kids.push_back(std::move(n));
        }
        if (kids.empty()) continue;
        out[0].children.push_back(wn.id);
        out.push_back(std::move(wn));
        for (Node& k : kids) out.push_back(std::move(k));
    }
    if (!liveText.empty()) {
        Node l;
        l.id = kLiveId; l.role = Role::Status; l.name = liveText; l.value = liveText; l.live = true;
        out[0].children.push_back(kLiveId);
        out.push_back(std::move(l));
    }
    return out;
}

// The focus for the platform: the keyboard-focused ImGui item when it is in the tree, else the root.
inline uint64_t focusNode(const std::vector<Node>& nodes, uint32_t navId) {
    if (navId) { const uint64_t f = itemNodeId(navId); for (const Node& n : nodes) if (n.id == f) return f; }
    return kRootId;
}

// The app side (a11y_tree.cpp): call treeFrame() after ImGui::Render() of the main window, treeShutdown() before the window goes.
// treeActive(): a screen reader is reading the tree (keyboard navigation and the decoded-message live region are on then).
bool treeActive();
void treeFrame(GLFWwindow* window);
void treeShutdown();

}  // namespace a11y
