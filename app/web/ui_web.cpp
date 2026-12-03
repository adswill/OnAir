// OnAir: the browser side of the window (see ui_web.h). Everything here is compiled only for Emscripten.
#include "web/ui_web.h"

#ifdef __EMSCRIPTEN__
#include <cmath>
#include <vector>
#include <emscripten.h>
#include <emscripten/html5.h>
#include <GLFW/glfw3.h>
#include "imgui.h"
#include "imgui_internal.h"
#include <cstdio>
#include "imgui_impl_glfw.h"
#include "app.h"   // txActive(): the transmitter is keyed

namespace {

// ImGui cursor index -> CSS cursor name, in ImGuiMouseCursor order (Arrow = 0 ... NotAllowed = 10).
const char* const kCssCursor[] = {"default", "text", "move", "ns-resize", "ew-resize", "nesw-resize",
                                  "nwse-resize", "pointer", "wait", "progress", "not-allowed"};
int gCursor = -2;   // last cursor sent to the page; -2 = none sent yet
GLFWwindow* gWin = nullptr;

// Page-side state. window.onairWeb.wantText: ImGui wants typed text (keep Space); busy: recording or
// transmitting (warn before leaving); paste: text from the browser 'paste' event, waiting for the frame.
EM_JS(void, web_install_page, (), {
  window.onairWeb = window.onairWeb || { wantText: false, busy: false, paste: "" };
  var canvas = document.getElementById("canvas");

  // Keys the browser would take for itself. Only while the canvas has focus. The browser keeps the
  // keys the app does not bind: reload (F5, Ctrl+R), close and new tab (Ctrl+W/T/N/Q), address bar
  // (Ctrl+L), tab switching (Ctrl+Tab, Ctrl+PgUp/PgDn), Ctrl+S, Ctrl+O, and the clipboard keys.
  function blockKey(e) {
    var k = e.key, lk = (k || "").toLowerCase(), ctrl = e.ctrlKey || e.metaKey;
    if (ctrl && (["w", "t", "n", "q", "r", "tab", "pageup", "pagedown"].indexOf(lk) >= 0 ||
                 (lk === "l" && !e.shiftKey))) return false;
    if (k === "F5") return false;
    if (k === "F11" || (e.altKey && k === "Enter")) return true;   // fullscreen, the app's own command
    if (k === "Tab" || k === "Home" || k === "End" || k === "PageUp" || k === "PageDown") return true;
    if (k.indexOf("Arrow") === 0) return true;
    if (/^F([1-4]|[6-9]|10)$/.test(k)) return true;
    if (k === " ") return !window.onairWeb.wantText;   // typing a space must still reach text fields
    if (ctrl) {
      if (["0", "=", "+", "-", ",", "k", "m", "f", "l"].indexOf(lk) >= 0) return true;   // "l" here is Ctrl+Shift+L
      if (lk === "d") return e.altKey;
    }
    return false;
  }
  window.addEventListener("keydown", function (e) {
    if (document.activeElement !== canvas) return;
    if (blockKey(e)) e.preventDefault();   // stopPropagation is not called, so the app still gets the key
  }, true);

  // Paste: the browser fires 'paste' with the text (no permission prompt). The text is handed to ImGui
  // on the next frame. ImGui's own Ctrl+V reads an empty clipboard (see webGetClipboard), so no double paste.
  document.addEventListener("paste", function (e) {
    if (document.activeElement !== canvas || !e.clipboardData) return;
    var t = e.clipboardData.getData("text/plain");
    if (!t) return;
    e.preventDefault();
    window.onairWeb.paste += t;
  }, true);

  // Leave-page warning only while recording or transmitting.
  window.addEventListener("beforeunload", function (e) {
    if (window.onairWeb.busy) { e.preventDefault(); e.returnValue = ""; }
  });
});

EM_JS(void, web_state, (int wantText, int busy), {
  window.onairWeb.wantText = !!wantText;
  window.onairWeb.busy = !!busy;
});

EM_JS(int, web_inner_w, (), { return window.innerWidth | 0; });
EM_JS(int, web_inner_h, (), { return window.innerHeight | 0; });
EM_JS(int, web_paste_len, (), {
  var p = window.onairWeb.paste;
  return p ? lengthBytesUTF8(p) : 0;
});

EM_JS(void, web_paste_take, (char* dst, int cap), {
  stringToUTF8(window.onairWeb.paste, dst, cap);
  window.onairWeb.paste = "";
});

EM_JS(void, web_clipboard_write, (const char* s), {
  var t = UTF8ToString(s);
  if (navigator.clipboard && navigator.clipboard.writeText) navigator.clipboard.writeText(t).catch(function () {});
});

EM_JS(void, web_set_cursor, (const char* css), {
  var c = document.getElementById("canvas");
  if (c) c.style.cursor = UTF8ToString(css);
});

EM_JS(void, web_toggle_fullscreen, (), {
  var c = document.getElementById("canvas");
  if (document.fullscreenElement) { document.exitFullscreen(); }
  else if (c && c.requestFullscreen) { c.requestFullscreen().catch(function () {}); }
});

// ImGui copy goes to the system clipboard (async). Paste never reads it here: the browser's 'paste'
// event delivers the text instead, so this must stay empty to avoid pasting twice.
void webSetClipboard(void*, const char* text) { web_clipboard_write(text ? text : ""); }
const char* webGetClipboard(void*) { return ""; }

}  // namespace

void webUiInit(GLFWwindow* window) {
    ImGuiIO& io = ImGui::GetIO();
    io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;   // webUiFrame sets the CSS cursor instead
    io.SetClipboardTextFn = webSetClipboard;
    io.GetClipboardTextFn = webGetClipboard;
    // Resizes the GLFW window to the canvas CSS size on window and fullscreen changes.
    ImGui_ImplGlfw_InstallEmscriptenCallbacks(window, "#canvas");
    web_install_page();
    gWin = window;
}

void webUiFrame() {
    ImGuiIO& io = ImGui::GetIO();
    // Canvas size: CSS size is the logical size (the window size); GLFW makes the drawing buffer CSS size x devicePixelRatio.
    // the size comes from the browser window, not from the canvas: GLFW writes the canvas size itself (inline, !important), so reading
    // it back kept the desktop default of 1500 x 900 on any window
    const int lw = web_inner_w(), lh = web_inner_h();
    if (lw > 0 && lh > 0) {
        int gw = 0, gh = 0;
        glfwGetWindowSize(gWin, &gw, &gh);
        // GLFW sizes the drawing buffer (CSS size x devicePixelRatio, GLFW_SCALE_TO_MONITOR in main_window.cpp) and reports it as the
        // framebuffer size, so the viewport and ImGui's framebuffer scale follow; setting the buffer here as well drew into a quarter
        if (gw != lw || gh != lh) glfwSetWindowSize(gWin, lw, lh);
    }

    // Typed text from the browser paste event.
    const int n = web_paste_len();
    if (n > 0) {
        std::vector<char> buf((size_t)n + 1);
        web_paste_take(buf.data(), n + 1);
        io.AddInputCharactersUTF8(buf.data());
    }

    web_state(io.WantTextInput ? 1 : 0, txActive() ? 1 : 0);

    // Mouse cursor: ImGui's wanted shape, as CSS.
    const int c = (int)ImGui::GetMouseCursor();
    if (c != gCursor) {
        gCursor = c;
        if (c < 0) web_set_cursor("none");
        else if (c < (int)(sizeof(kCssCursor) / sizeof(kCssCursor[0]))) web_set_cursor(kCssCursor[c]);
    }
}

void webToggleFullscreen() { web_toggle_fullscreen(); }

// Debug (browser console): Module.ccall("onair_dbg", "string") reports what ImGui sees of the mouse, which window is under it
// and which popup is open, to find input that reaches GLFW but not the interface.
extern "C" EMSCRIPTEN_KEEPALIVE const char* onair_dbg() {
    static char b[640];
    ImGuiContext* g = ImGui::GetCurrentContext();
    if (!g) return "no imgui context";
    const ImGuiIO& io = g->IO;
    snprintf(b, sizeof b, "mouse %.0f,%.0f down %d%d clicked %d | display %.0fx%.0f fbscale %.1f | hovered %s | active id %u | nav %s | "
             "popups %d (%s) | wantmouse %d | noMouse %d | frame %d",
             io.MousePos.x, io.MousePos.y, io.MouseDown[0], io.MouseDown[1], io.MouseClickedCount[0], io.DisplaySize.x, io.DisplaySize.y,
             io.DisplayFramebufferScale.x, g->HoveredWindow ? g->HoveredWindow->Name : "-", g->ActiveId, g->NavWindow ? g->NavWindow->Name : "-",
             g->OpenPopupStack.Size, g->OpenPopupStack.Size ? (g->OpenPopupStack.back().Window ? g->OpenPopupStack.back().Window->Name : "?") : "-",
             (int)io.WantCaptureMouse, (int)((io.ConfigFlags & ImGuiConfigFlags_NoMouse) != 0), g->FrameCount);
    return b;
}

#endif  // __EMSCRIPTEN__
