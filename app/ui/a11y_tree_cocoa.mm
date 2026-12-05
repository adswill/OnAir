// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Screen reader support (#667): the NSWindow behind the GLFW window, for AccessKit's macOS adapter (a11y_tree.cpp).
#ifdef ONAIR_ACCESSKIT
#define GLFW_EXPOSE_NATIVE_COCOA
#include <GLFW/glfw3.h>
#include <GLFW/glfw3native.h>

void* a11yCocoaWindow(GLFWwindow* w) { return w ? (__bridge void*)glfwGetCocoaWindow(w) : nullptr; }
#endif
