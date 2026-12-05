// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// The screen reader tree (#667): ImGui items -> nodes (role, name, value, states), node ids, the change hash and the focus (app/ui/a11y_tree.h).
#include "ui/a11y_tree.h"
#include <cstdio>
using namespace a11y;
static int failures = 0;
#define CHECK(c, ...) do { if (!(c)) { failures++; std::printf("FAIL line %d: ", __LINE__); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)
#define EQ(got, want) do { const std::string g_ = (got); if (g_ != (want)) { failures++; std::printf("FAIL line %d: got \"%s\" want \"%s\"\n", __LINE__, g_.c_str(), std::string(want).c_str()); } } while (0)

static RawItem widget(uint32_t id, const char* label, int status = 0, int kind = kVkNone, const char* value = "") {
    RawItem it; it.id = id; it.label = label; it.status = status; it.hasInfo = true; it.valueKind = kind; it.value = value;
    it.x0 = 10; it.y0 = 20; it.x1 = 110; it.y1 = 40;
    return it;
}
static RawItem text(const char* t) { RawItem it; it.isText = true; it.label = t; return it; }
static Node mapped(const RawItem& it) { Node n; CHECK(mapItem(it, n), "item %u is shown", it.id); return n; }

int main() {
    // roles from the value kind, and from the status flags when there is none
    CHECK(mapped(widget(1, "Start")).role == Role::Button, "plain widget is a button");
    CHECK(mapped(widget(1, "Auto", kStCheckable)).role == Role::CheckBox, "checkable");
    CHECK(mapped(widget(1, "Options", kStOpenable)).role == Role::Disclosure, "openable");
    CHECK(mapped(widget(1, "Name", kStInputable)).role == Role::TextInput, "inputable");
    CHECK(mapped(widget(1, "Gain", 0, kVkSlider, "30 dB")).role == Role::Slider, "slider");
    CHECK(mapped(widget(1, "Rate", 0, kVkDrag, "2.4")).role == Role::SpinButton, "drag");
    CHECK(mapped(widget(1, "Freq", kStInputable, kVkInputScalar, "100.0")).role == Role::SpinButton, "input scalar");
    CHECK(mapped(widget(1, "Host", kStInputable, kVkInputText, "x")).role == Role::TextInput, "input text");
    CHECK(mapped(widget(1, "Key", kStInputable, kVkPassword, "x")).role == Role::PasswordInput, "password");
    CHECK(mapped(widget(1, "Mode", kStOpenable, kVkCombo, "FM")).role == Role::ComboBox, "combo");
    CHECK(mapped(widget(1, "USB", 0, kVkRadio, "1")).role == Role::RadioButton, "radio");
    CHECK(mapped(widget(1, "Row", 0, kVkSelectable, "0")).role == Role::Button, "selectable");
    CHECK(mapped(widget(1, "Map", 0, kVkTab, "1")).role == Role::Tab, "tab");
    CHECK(mapped(widget(1, "Docs", 0, kVkLink)).role == Role::Link, "link");
    CHECK(mapped(widget(1, "Mute", kStCheckable, kVkMenuItem, "1")).role == Role::MenuItem, "menu item");
    CHECK(mapped(widget(1, "File", kStOpenable, kVkMenu)).role == Role::Menu, "menu");
    { RawItem it = widget(1, "Plot"); it.hasInfo = false; Node n; CHECK(!mapItem(it, n), "an item without widget info is not shown"); }

    // values; a password's text is never in the tree
    EQ(mapped(widget(1, "Gain", 0, kVkSlider, "30 dB")).value, "30 dB");
    EQ(mapped(widget(1, "Mode", kStOpenable, kVkCombo, "FM")).value, "FM");
    EQ(mapped(widget(1, "Key", kStInputable, kVkPassword, "hunter2")).value, "");

    // states: checked, expanded, selected
    CHECK(mapped(widget(1, "Auto", kStCheckable | kStChecked)).toggled == 1, "checked");
    CHECK(mapped(widget(1, "Auto", kStCheckable)).toggled == 0, "not checked");
    CHECK(mapped(widget(1, "Start")).toggled == -1, "a button is no toggle");
    CHECK(mapped(widget(1, "Options", kStOpenable | kStOpened)).expanded == 1, "expanded");
    CHECK(mapped(widget(1, "Options", kStOpenable)).expanded == 0, "collapsed");
    CHECK(mapped(widget(1, "Mode", kStOpenable | kStOpened, kVkCombo, "FM")).expanded == 1, "open combo");
    CHECK(mapped(widget(1, "Mode", kStOpenable, kVkCombo, "FM")).expanded == 0, "closed combo");
    CHECK(mapped(widget(1, "Start")).expanded == -1, "a button cannot open");
    CHECK(mapped(widget(1, "Map", 0, kVkTab, "1")).selected == 1, "the shown tab");
    CHECK(mapped(widget(1, "Map", 0, kVkTab, "0")).selected == 0, "another tab");
    { const Node r = mapped(widget(1, "USB", 0, kVkRadio, "1")); CHECK(r.selected == 1 && r.toggled == 1, "radio on"); }
    { const Node r = mapped(widget(1, "LSB", 0, kVkRadio, "0")); CHECK(r.selected == 0 && r.toggled == 0, "radio off"); }
    CHECK(mapped(widget(1, "Row", 0, kVkSelectable, "1")).selected == 1, "selected row");
    CHECK(mapped(widget(1, "Row", 0, kVkSelectable, "0")).selected == -1, "unselected row");
    CHECK(mapped(widget(1, "Mute", kStCheckable, kVkMenuItem, "1")).toggled == 1, "ticked menu item");
    { RawItem it = widget(1, "Start"); it.disabled = true; const Node n = mapped(it); CHECK(n.disabled && !n.focusable, "disabled is not focusable"); }
    CHECK(mapped(widget(1, "Start")).focusable, "enabled is focusable");

    // names: "##" ids and icon glyphs go; an icon-only button says its hidden name
    EQ(mapped(widget(1, "Start##go")).name, "Start");
    EQ(mapped(widget(1, "Gain:##g")).name, "Gain");
    EQ(mapped(widget(1, "\xEF\x81\x8B Play##p")).name, "Play");            // U+F04B (icon font) + text
    EQ(mapped(widget(1, "\xEF\x81\x8B##Play")).name, "Play");               // icon only: the hidden name
    EQ(mapped(widget(1, "##Stop")).name, "Stop");
    EQ(mapped(widget(1, "\xF3\xB0\x80\x80 Rec")).name, "Rec");               // U+F0000 (supplementary private use)
    EQ(mapped(widget(1, "Caf\xC3\xA9 \xE2\x86\x92 A")).name, "Caf\xC3\xA9 \xE2\x86\x92 A");   // ordinary non-ASCII stays
    EQ(spokenName("Name###id"), "Name");
    EQ(spokenName(std::string(500, 'a')), std::string(400, 'a'));
    { Node n; CHECK(mapItem(text("50 Hz ## 3"), n) && n.name == "50 Hz ## 3" && n.role == Role::Label, "a text keeps its ##"); }
    { Node n; CHECK(mapItem(text("\xEF\x80\x80 Locked"), n) && n.name == "Locked", "a text loses its icon"); }
    { Node n; CHECK(!mapItem(text("\xEF\x80\x80"), n), "an icon-only text is not shown"); }

    // the tree: root, windows with something to say, their items in order, duplicate ids once, the live region last
    RawWindow w1; w1.id = 7; w1.title = "Radio##w"; w1.x1 = 300; w1.y1 = 200;
    w1.items = {widget(11, "Start"), text("Locked"), widget(12, "Gain", 0, kVkSlider, "30 dB"), widget(11, "Start again"), text("SNR")};
    RawWindow w2; w2.id = 8; w2.title = "Empty"; { RawItem p = widget(21, "Plot"); p.hasInfo = false; w2.items = {p}; }
    RawWindow w3; w3.id = 9; w3.title = "Log"; w3.items = {widget(11, "Start elsewhere"), widget(31, "Clear")};
    std::vector<Node> t = buildTree({w1, w2, w3}, "OnAir", "FM: hello", 800, 600);
    CHECK(t.size() == 1 + 1 + 4 + 1 + 1 + 1, "node count %zu", t.size());
    CHECK(t[0].id == kRootId && t[0].role == Role::Window && t[0].name == "OnAir" && t[0].x1 == 800 && t[0].y1 == 600, "root");
    CHECK(t[0].children.size() == 3 && t[0].children[0] == windowNodeId(7) && t[0].children[1] == windowNodeId(9) && t[0].children[2] == kLiveId, "root children: windows with items, the live region");
    CHECK(t[1].id == windowNodeId(7) && t[1].name == "Radio" && t[1].role == Role::Group, "window node");
    CHECK(t[1].children.size() == 4, "window 7 children %zu", t[1].children.size());
    CHECK(t[1].children[0] == itemNodeId(11) && t[1].children[2] == itemNodeId(12), "items in drawing order");
    CHECK(t[2].name == "Start", "the first of a duplicate id wins");
    CHECK(t[1].children[1] != t[1].children[3] && !isItemNode(t[1].children[1]), "texts get their own ids");
    { size_t n11 = 0; for (const Node& n : t) if (n.id == itemNodeId(11)) n11++; CHECK(n11 == 1, "id 11 once in the tree, across windows too"); }
    { std::unordered_set<uint64_t> ids; for (const Node& n : t) CHECK(ids.insert(n.id).second, "unique node id %llu", (unsigned long long)n.id); }
    CHECK(t.back().id == kLiveId && t.back().live && t.back().name == "FM: hello", "live region");
    CHECK(buildTree({w1}, "OnAir", "", 800, 600).back().id != kLiveId, "no live region without a message");
    CHECK(isItemNode(itemNodeId(0xffffffffu)) && imguiIdOf(itemNodeId(0xffffffffu)) == 0xffffffffu, "item ids round-trip");
    CHECK(!isItemNode(windowNodeId(5)) && !isItemNode(textNodeId(5, 1)) && !isItemNode(kRootId), "only items are item nodes");

    // the change hash: same tree same hash; a value, a state, the focus or a whole-point move changes it; sub-point jitter does not
    const uint64_t h = treeHash(t, kRootId);
    CHECK(treeHash(buildTree({w1, w2, w3}, "OnAir", "FM: hello", 800, 600), kRootId) == h, "stable");
    { RawWindow v = w1; v.items[2].value = "31 dB"; CHECK(treeHash(buildTree({v, w2, w3}, "OnAir", "FM: hello", 800, 600), kRootId) != h, "value change"); }
    { RawWindow v = w1; v.items[0].status = kStCheckable | kStChecked; CHECK(treeHash(buildTree({v, w2, w3}, "OnAir", "FM: hello", 800, 600), kRootId) != h, "state change"); }
    { RawWindow v = w1; v.items[0].x0 += 3; CHECK(treeHash(buildTree({v, w2, w3}, "OnAir", "FM: hello", 800, 600), kRootId) != h, "moved"); }
    { RawWindow v = w1; v.items[0].x0 += 0.25f; CHECK(treeHash(buildTree({v, w2, w3}, "OnAir", "FM: hello", 800, 600), kRootId) == h, "jitter"); }
    CHECK(treeHash(buildTree({w1, w2, w3}, "OnAir", "FM: bye", 800, 600), kRootId) != h, "new message");
    CHECK(treeHash(t, itemNodeId(12)) != h, "focus change");

    // the focus: the keyboard-focused item when it is in the tree, else the root
    CHECK(focusNode(t, 12) == itemNodeId(12), "focused item");
    CHECK(focusNode(t, 21) == kRootId, "an item that is not in the tree");
    CHECK(focusNode(t, 4242) == kRootId, "an unknown item");
    CHECK(focusNode(t, 0) == kRootId, "no focus");

    if (failures) { std::printf("%d failure(s)\n", failures); return 1; }
    std::printf("a11y_tree: all passed\n");
    return 0;
}
