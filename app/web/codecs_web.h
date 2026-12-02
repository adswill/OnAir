// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Browser build: importing the user's codec files into the browser store (see codecs_web.cpp). Desktop builds: not compiled in.
#pragma once
#ifdef __EMSCRIPTEN__
#include <string>
#include <vector>

namespace webcodecs {

// "Import codec files (.wasm or .zip)...", the last import's result and the imported files with Remove. true: a file was removed.
bool importButtons();
std::vector<std::string> installed();   // file names in the browser's codecs folder

}  // namespace webcodecs
#endif
