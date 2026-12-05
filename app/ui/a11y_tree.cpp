// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Screen reader support (#667): the accessibility tree for VoiceOver, NVDA / Narrator and Orca (a11y_tree.h has the rules).
// The ImGui hooks collect every item of the main window's frame; after ImGui::Render() a11y::treeFrame() turns them into nodes and, when they
// changed, hands them to AccessKit's platform adapter. Requests from the screen reader (focus, press, increment, set value) are queued by
// AccessKit's thread and played into ImGui as navigation focus, activation and key presses at the next frames.
// AccessKit adapters start working only when a screen reader asks for the tree, so with no screen reader running nothing is collected.
// Built without AccessKit (ONAIR_ACCESSKIT off, or no library for this system) the functions do nothing.
#include "a11y_tree.h"

#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>

#include "imgui.h"
#include "imgui_internal.h"
#include "../platform/platform.h"

static_assert(a11y::kStOpenable == ImGuiItemStatusFlags_Openable && a11y::kStOpened == ImGuiItemStatusFlags_Opened, "status flags");
static_assert(a11y::kStCheckable == ImGuiItemStatusFlags_Checkable && a11y::kStChecked == ImGuiItemStatusFlags_Checked, "status flags");
static_assert(a11y::kStInputable == ImGuiItemStatusFlags_Inputable, "status flags");
static_assert((int)a11y::kVkSlider == (int)ImGuiA11yValue_Slider && (int)a11y::kVkMenu == (int)ImGuiA11yValue_Menu && (int)a11y::kVkPassword == (int)ImGuiA11yValue_Password, "value kinds");

#ifdef ONAIR_ACCESSKIT
#include <GLFW/glfw3.h>
#if defined(_WIN32)
#define GLFW_EXPOSE_NATIVE_WIN32
#include <GLFW/glfw3native.h>
#endif
#include "accesskit.h"

#if defined(__APPLE__)
void* a11yCocoaWindow(GLFWwindow* w);   // a11y_tree_cocoa.mm
#endif

namespace {

// ---- collecting (main thread, during the frame) ----
ImGuiContext* gCtx = nullptr;
std::vector<a11y::RawWindow> gWins;
std::unordered_map<uint32_t, size_t> gWinAt;                         // root window id -> gWins index
std::unordered_map<uint32_t, std::pair<size_t, size_t>> gItemAt;     // item id -> (window, item)
std::unordered_map<uint32_t, uint32_t> gItemWindow;                  // item id -> the (child) window it is in, for focusing it
std::string gTooltip;                                                // the text of this frame's tooltip

a11y::RawWindow* currentWin() {
    ImGuiContext& g = *GImGui;
    ImGuiWindow* w = g.CurrentWindow;
    if (!w) return nullptr;
    ImGuiWindow* r = w->RootWindow ? w->RootWindow : w;
    auto f = gWinAt.find(r->ID);
    if (f != gWinAt.end()) return &gWins[f->second];
    gWinAt[r->ID] = gWins.size();
    gWins.emplace_back();
    a11y::RawWindow& rw = gWins.back();
    rw.id = r->ID;
    rw.title = (r->Flags & ImGuiWindowFlags_NoTitleBar) ? std::string() : a11y::visibleLabel(r->Name);
    rw.x0 = r->Pos.x; rw.y0 = r->Pos.y; rw.x1 = r->Pos.x + r->Size.x; rw.y1 = r->Pos.y + r->Size.y;
    return &rw;
}
bool inTooltip() { ImGuiWindow* w = GImGui->CurrentWindow; return w && (w->RootWindow ? w->RootWindow : w)->Flags & ImGuiWindowFlags_Tooltip; }

a11y::RawItem* itemFor(uint32_t id) {
    auto f = gItemAt.find(id);
    if (f != gItemAt.end()) return &gWins[f->second.first].items[f->second.second];
    a11y::RawWindow* w = currentWin();
    if (!w) return nullptr;
    const size_t wi = (size_t)(w - gWins.data());
    gItemAt[id] = {wi, w->items.size()};
    gItemWindow[id] = GImGui->CurrentWindow->ID;
    w->items.emplace_back();
    w->items.back().id = id;
    return &w->items.back();
}

void hookItem(ImGuiID id, float x0, float y0, float x1, float y1) {
    if (GImGui != gCtx || inTooltip()) return;
    a11y::RawItem* it = itemFor(id);
    if (!it) return;
    it->x0 = x0; it->y0 = y0; it->x1 = x1; it->y1 = y1;
    it->disabled = (GImGui->LastItemData.ItemFlags & ImGuiItemFlags_Disabled) != 0;
}
void hookInfo(ImGuiID id, const char* label, int flags) {
    if (GImGui != gCtx || inTooltip()) return;
    a11y::RawItem* it = itemFor(id);
    if (!it) return;
    it->label = label ? label : "";
    it->status = flags;
    it->hasInfo = true;
}
void hookValue(ImGuiID id, int kind, const char* t, const char* e) {
    if (GImGui != gCtx || inTooltip()) return;
    a11y::RawItem* it = itemFor(id);
    if (!it) return;
    it->valueKind = kind;
    if (t) it->value.assign(t, e ? e : t + std::strlen(t)); else it->value.clear();
}
void hookText(const char* t, const char* e, float x0, float y0, float x1, float y1) {
    if (GImGui != gCtx) return;
    if (inTooltip()) { if (!gTooltip.empty()) gTooltip += ' '; gTooltip.append(t, e); return; }
    a11y::RawWindow* w = currentWin();
    if (!w) return;
    w->items.emplace_back();
    a11y::RawItem& it = w->items.back();
    it.isText = true; it.label.assign(t, e); it.x0 = x0; it.y0 = y0; it.x1 = x1; it.y1 = y1;
}
void hooksOn(bool on) {
    ImGuiA11yItemHook = on ? hookItem : nullptr;
    ImGuiA11yInfoHook = on ? hookInfo : nullptr;
    ImGuiA11yValueHook = on ? hookValue : nullptr;
    ImGuiA11yTextHook = on ? hookText : nullptr;
}
void clearFrame() { gWins.clear(); gWinAt.clear(); gItemAt.clear(); gItemWindow.clear(); gTooltip.clear(); }

// ---- the snapshot AccessKit reads (its thread on Linux, the main thread elsewhere) ----
std::mutex gMu;
std::vector<a11y::Node> gSnap;
uint64_t gSnapFocus = a11y::kRootId;
double gScale = 1.0;
std::atomic<bool> gActive{false};   // a screen reader asked for the tree (set on AccessKit's thread on Linux)

accesskit_role akRole(a11y::Role r, bool live) {
    using R = a11y::Role;
    switch (r) {
        case R::Window: return ACCESSKIT_ROLE_WINDOW;
        case R::Group: return ACCESSKIT_ROLE_GROUP;
        case R::Button: return ACCESSKIT_ROLE_BUTTON;
        case R::CheckBox: return ACCESSKIT_ROLE_CHECK_BOX;
        case R::RadioButton: return ACCESSKIT_ROLE_RADIO_BUTTON;
        case R::Slider: return ACCESSKIT_ROLE_SLIDER;
        case R::SpinButton: return ACCESSKIT_ROLE_SPIN_BUTTON;
        case R::TextInput: return ACCESSKIT_ROLE_TEXT_INPUT;
        case R::PasswordInput: return ACCESSKIT_ROLE_PASSWORD_INPUT;
        case R::ComboBox: return ACCESSKIT_ROLE_COMBO_BOX;
        case R::MenuItem: return ACCESSKIT_ROLE_MENU_ITEM;
        case R::Menu: return ACCESSKIT_ROLE_MENU_ITEM;
        case R::Tab: return ACCESSKIT_ROLE_TAB;
        case R::Disclosure: return ACCESSKIT_ROLE_DISCLOSURE_TRIANGLE;
        case R::Label: return ACCESSKIT_ROLE_LABEL;
        case R::Link: return ACCESSKIT_ROLE_LINK;
        case R::Status: return live ? ACCESSKIT_ROLE_LABEL : ACCESSKIT_ROLE_STATUS;
    }
    return ACCESSKIT_ROLE_GENERIC_CONTAINER;
}

accesskit_node* akNode(const a11y::Node& n, double scale) {
    accesskit_node* k = accesskit_node_new(akRole(n.role, n.live));
    using R = a11y::Role;
    if (n.id == a11y::kRootId) {
        accesskit_node_set_transform(k, accesskit_affine_scale(scale));   // ImGui works in points; AccessKit wants the window's pixels
    } else {
        accesskit_rect r = {n.x0, n.y0, n.x1, n.y1};
        accesskit_node_set_bounds(k, r);
    }
    if (n.role == R::Label || n.live) { if (!n.name.empty()) accesskit_node_set_value(k, n.name.c_str()); }
    else if (!n.name.empty()) accesskit_node_set_label(k, n.name.c_str());
    if (!n.value.empty() && n.role != R::Label && !n.live) accesskit_node_set_value(k, n.value.c_str());
    if (n.live) accesskit_node_set_live(k, ACCESSKIT_LIVE_POLITE);
    if (n.toggled >= 0) accesskit_node_set_toggled(k, n.toggled ? ACCESSKIT_TOGGLED_TRUE : ACCESSKIT_TOGGLED_FALSE);
    if (n.expanded >= 0) accesskit_node_set_expanded(k, n.expanded != 0);
    if (n.selected >= 0) accesskit_node_set_selected(k, n.selected != 0);
    if (n.disabled) accesskit_node_set_disabled(k);
    if (n.focusable) {
        accesskit_node_add_action(k, ACCESSKIT_ACTION_FOCUS);
        if (n.role != R::TextInput && n.role != R::PasswordInput) accesskit_node_add_action(k, ACCESSKIT_ACTION_CLICK);
        if (n.expanded >= 0) { accesskit_node_add_action(k, ACCESSKIT_ACTION_EXPAND); accesskit_node_add_action(k, ACCESSKIT_ACTION_COLLAPSE); }
        if (n.role == R::Slider || n.role == R::SpinButton) { accesskit_node_add_action(k, ACCESSKIT_ACTION_INCREMENT); accesskit_node_add_action(k, ACCESSKIT_ACTION_DECREMENT); }
        if (n.role == R::Slider || n.role == R::SpinButton || n.role == R::TextInput || n.role == R::PasswordInput) accesskit_node_add_action(k, ACCESSKIT_ACTION_SET_VALUE);
    }
    if (!n.description.empty()) accesskit_node_set_description(k, n.description.c_str());
    if (!n.children.empty()) accesskit_node_set_children(k, n.children.size(), n.children.data());
    return k;
}

accesskit_tree_update* fullUpdate(bool withInfo) {
    std::lock_guard<std::mutex> l(gMu);
    if (gSnap.empty()) {   // nothing drawn yet: the bare root
        gSnap.emplace_back();
        gSnap[0].id = a11y::kRootId; gSnap[0].role = a11y::Role::Window; gSnap[0].name = "OnAir SDR";
        gSnapFocus = a11y::kRootId;
    }
    accesskit_tree_update* u = accesskit_tree_update_with_capacity_and_focus(gSnap.size(), gSnapFocus);
    if (withInfo) accesskit_tree_update_set_tree_info(u, accesskit_tree_info_new(a11y::kRootId));
    for (const a11y::Node& n : gSnap) accesskit_tree_update_push_node(u, n.id, akNode(n, gScale));
    return u;
}
accesskit_tree_update* onActivate(void*) { gActive = true; return fullUpdate(true); }
accesskit_tree_update* onUpdate(void*) { return fullUpdate(false); }
[[maybe_unused]] void onDeactivate(void*) { gActive = false; }   // the Linux adapter only

// ---- requests from the screen reader ----
struct Request { accesskit_action action; uint64_t target; bool hasNum = false; double num = 0; std::string text; };
std::deque<Request> gRequests;   // under gMu
void onAction(accesskit_action_request* r, void*) {
    Request q; q.action = r->action; q.target = r->target_node;
    if (r->data.has_value && r->data.value.tag == ACCESSKIT_ACTION_DATA_VALUE && r->data.value.value) q.text = r->data.value.value;
    if (r->data.has_value && r->data.value.tag == ACCESSKIT_ACTION_DATA_NUMERIC_VALUE) { q.hasNum = true; q.num = r->data.value.numeric_value; }
    accesskit_action_request_free(r);
    std::lock_guard<std::mutex> l(gMu);
    if (gRequests.size() < 64) gRequests.push_back(std::move(q));
}

// a request that needs several frames: one step per frame (keys need a frame to be seen)
struct Step { int kind = 0; ImGuiKey key = ImGuiKey_None; bool down = false; std::string text; };   // 1 key, 2 characters
std::deque<Step> gSteps;
std::unordered_map<uint32_t, uint32_t> gFocusWindow;   // item id -> window id, of the last pushed frame
std::unordered_map<uint32_t, int> gValueKind;           // item id -> ImGuiA11yValue_*, of the last pushed frame

void focusItem(uint32_t id) {
    ImGuiContext& g = *GImGui;
    auto f = gFocusWindow.find(id);
    ImGuiWindow* w = f != gFocusWindow.end() ? ImGui::FindWindowByID(f->second) : nullptr;
    if (!w) return;
    ImGui::FocusWindow(w);
    ImGui::SetFocusID(id, w);
    g.NavCursorVisible = true;
    g.NavHighlightItemUnderNav = true;
}
void pressKey(ImGuiKey k) { Step s; s.kind = 1; s.key = k; s.down = true; gSteps.push_back(s); s.down = false; gSteps.push_back(s); }

void playRequests() {
    std::deque<Request> rq;
    { std::lock_guard<std::mutex> l(gMu); rq.swap(gRequests); }
    for (const Request& r : rq) {
        if (!a11y::isItemNode(r.target)) continue;
        const uint32_t id = a11y::imguiIdOf(r.target);
        const int vk = gValueKind.count(id) ? gValueKind[id] : 0;
        switch (r.action) {
            case ACCESSKIT_ACTION_FOCUS: focusItem(id); break;
            case ACCESSKIT_ACTION_CLICK: case ACCESSKIT_ACTION_EXPAND: case ACCESSKIT_ACTION_COLLAPSE:
                focusItem(id); ImGui::ActivateItemByID(id); break;
            case ACCESSKIT_ACTION_INCREMENT: case ACCESSKIT_ACTION_DECREMENT:
                if (vk != a11y::kVkSlider && vk != a11y::kVkDrag) break;   // a slider or drag: activate it, one arrow key, Escape to let go
                focusItem(id); ImGui::ActivateItemByID(id);
                pressKey(r.action == ACCESSKIT_ACTION_INCREMENT ? ImGuiKey_RightArrow : ImGuiKey_LeftArrow);
                pressKey(ImGuiKey_Escape);
                break;
            case ACCESSKIT_ACTION_SET_VALUE: {
                std::string text = r.text;
                if (text.empty() && r.hasNum) { char b[64]; std::snprintf(b, sizeof b, "%g", r.num); text = b; }
                focusItem(id);
                GImGui->NavNextActivateId = id;   // as ActivateItemByID, but asking for the text entry (sliders: the Ctrl+click entry); all text is selected
                GImGui->NavNextActivateFlags = ImGuiActivateFlags_PreferInput;
                Step s; s.kind = 2; s.text = text; gSteps.push_back(s);
                pressKey(ImGuiKey_Enter);
                break;
            }
            default: break;
        }
    }
}
void playStep() {
    if (gSteps.empty()) return;
    const Step s = gSteps.front();
    gSteps.pop_front();
    ImGuiIO& io = ImGui::GetIO();
    if (s.kind == 1) io.AddKeyEvent(s.key, s.down);
    else if (s.kind == 2) io.AddInputCharactersUTF8(s.text.c_str());
}

// ---- the adapter ----
#if defined(__APPLE__)
accesskit_macos_subclassing_adapter* gAdapter = nullptr;
#elif defined(_WIN32)
accesskit_windows_subclassing_adapter* gAdapter = nullptr;
#else
accesskit_unix_adapter* gAdapter = nullptr;
#endif
GLFWwindow* gWindow = nullptr;
int gFocused = -1;
int gBounds[4] = {0, 0, 0, 0};
uint64_t gLastHash = 0;
double gLastPush = -1;

void pushUpdate() {
    if (!gAdapter) return;
#if defined(__APPLE__)
    if (accesskit_macos_queued_events* ev = accesskit_macos_subclassing_adapter_update_if_active(gAdapter, onUpdate, nullptr)) accesskit_macos_queued_events_raise(ev);
#elif defined(_WIN32)
    if (accesskit_windows_queued_events* ev = accesskit_windows_subclassing_adapter_update_if_active(gAdapter, onUpdate, nullptr)) accesskit_windows_queued_events_raise(ev);
#else
    accesskit_unix_adapter_update_if_active(gAdapter, onUpdate, nullptr);
#endif
}

void adapterCreate(GLFWwindow* w) {
    gWindow = w;
#if defined(__APPLE__)
    accesskit_macos_add_focus_forwarder_to_window_class("GLFWWindow");
    if (void* nsw = a11yCocoaWindow(w)) gAdapter = accesskit_macos_subclassing_adapter_for_window(nsw, onActivate, nullptr, onAction, nullptr);
#elif defined(_WIN32)
    if (HWND h = glfwGetWin32Window(w)) gAdapter = accesskit_windows_subclassing_adapter_new(h, onActivate, nullptr, onAction, nullptr);
#else
    gAdapter = accesskit_unix_adapter_new(onActivate, nullptr, onAction, nullptr, onDeactivate, nullptr);
#endif
    gFocused = -1;
    gBounds[2] = gBounds[3] = 0;
}
void adapterFree() {
    if (!gAdapter) return;
#if defined(__APPLE__)
    accesskit_macos_subclassing_adapter_free(gAdapter);
#elif defined(_WIN32)
    accesskit_windows_subclassing_adapter_free(gAdapter);
#else
    accesskit_unix_adapter_free(gAdapter);
#endif
    gAdapter = nullptr;
    gActive = false;
    gLastHash = 0;
}

// the window's focus (and on Linux its place on the screen), which the adapters cannot see themselves
void windowState() {
    const int focused = glfwGetWindowAttrib(gWindow, GLFW_FOCUSED) ? 1 : 0;
    const bool focusChanged = focused != gFocused;
    gFocused = focused;
#if defined(__APPLE__)
    if (focusChanged)
        if (accesskit_macos_queued_events* ev = accesskit_macos_subclassing_adapter_update_view_focus_state(gAdapter, focused != 0)) accesskit_macos_queued_events_raise(ev);
#elif defined(_WIN32)
    (void)focusChanged;   // the subclassing adapter follows the window itself
#else
    if (focusChanged) accesskit_unix_adapter_update_window_focus_state(gAdapter, focused != 0);
    int x, y, ww, wh, l, t, r, b;
    glfwGetWindowPos(gWindow, &x, &y); glfwGetWindowSize(gWindow, &ww, &wh); glfwGetWindowFrameSize(gWindow, &l, &t, &r, &b);
    if (x != gBounds[0] || y != gBounds[1] || ww != gBounds[2] || wh != gBounds[3]) {
        gBounds[0] = x; gBounds[1] = y; gBounds[2] = ww; gBounds[3] = wh;
        const accesskit_rect outer = {(double)(x - l), (double)(y - t), (double)(x + ww + r), (double)(y + wh + b)}, inner = {(double)x, (double)y, (double)(x + ww), (double)(y + wh)};
        accesskit_unix_adapter_set_root_window_bounds(gAdapter, outer, inner);
    }
#endif
}

}  // namespace

namespace a11y {

bool treeActive() { return gAdapter && gActive; }

void treeFrame(GLFWwindow* window) {
    const bool on = plat::prefs().getB("screenReaderTree", true);
    if (!on || !window) { hooksOn(false); clearFrame(); adapterFree(); return; }
    if (!gAdapter) adapterCreate(window);
    if (!gAdapter || !gActive) { hooksOn(false); clearFrame(); return; }
    gCtx = ImGui::GetCurrentContext();
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard;   // the screen reader moves with Tab and the arrow keys
    windowState();
    // this frame's items -> nodes
    std::vector<Node> nodes = buildTree(gWins, "OnAir SDR", messageQueue().last, io.DisplaySize.x, io.DisplaySize.y);
    const uint32_t nav = GImGui->NavId;
    const uint64_t focus = focusNode(nodes, nav);
    if (!gTooltip.empty()) {   // the tooltip shown: the description of the item it belongs to
        const uint64_t to = focus != kRootId ? focus : (GImGui->HoveredIdPreviousFrame ? itemNodeId(GImGui->HoveredIdPreviousFrame) : 0);
        for (Node& n : nodes) if (n.id == to) { n.description = withoutIcons(gTooltip); break; }
    }
    const uint64_t h = treeHash(nodes, focus);
    const double now = ImGui::GetTime();
    // at most 10 updates a second for changing values (meters, clocks); a moved focus goes out at once
    if (h != gLastHash && (focus != gSnapFocus || now - gLastPush > 0.1)) {
        gFocusWindow = gItemWindow;
        gValueKind.clear();
        for (const RawWindow& w : gWins) for (const RawItem& it : w.items) if (!it.isText) gValueKind[it.id] = it.valueKind;
        {
            std::lock_guard<std::mutex> l(gMu);
            gSnap = std::move(nodes);
            gSnapFocus = focus;
            gScale = io.DisplayFramebufferScale.x > 0 ? io.DisplayFramebufferScale.x : 1.0;
        }
        gLastHash = h;
        gLastPush = now;
        pushUpdate();
    }
    clearFrame();
    playRequests();
    playStep();
    hooksOn(true);
}

void treeShutdown() { hooksOn(false); clearFrame(); adapterFree(); }

}  // namespace a11y

#else  // no AccessKit in this build

namespace a11y {
bool treeActive() { return false; }
void treeFrame(GLFWwindow*) {}
void treeShutdown() {}
}  // namespace a11y

#endif
