// OnAir: the browser (WebAssembly) side of the window: canvas size and HiDPI, clipboard, keys the
// browser would take for itself, mouse cursor shapes, the page title and the leave-page warning.
// On every other platform these are empty inline functions, so the caller needs no #ifdef.
#pragma once

struct GLFWwindow;

#ifdef __EMSCRIPTEN__
// Call once after ImGui_ImplGlfw_InitForOther(); installs the canvas resize callbacks.
void webUiInit(GLFWwindow* window);
// Call at the top of each frame, before ImGui_ImplGlfw_NewFrame(): sizes the canvas and pushes the
// keyboard and cursor state to the page.
void webUiFrame();
// The app's fullscreen command (toggleFullscreen) calls this on the web instead of glfwSetWindowMonitor.
void webToggleFullscreen();
#else
inline void webUiInit(GLFWwindow*) {}
inline void webUiFrame() {}
inline void webToggleFullscreen() {}
#endif
