// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// One small "Save ..." button for the per-mode exports (core/include/dect2/export/mode_exports.h): asks where to save, writes the text
// as UTF-8 and leaves a short note. The text is built only when the button is pressed.
#pragma once
#include <functional>
#include <string>

namespace kit {

// Draws a small button. Returns 0 when not pressed or the file dialog was cancelled, 1 when the file was saved, -1 when it could not be written
// (the caller logs that with DIAG). `base` is the file name stem (a time stamp is added), `ext` includes the dot. `note` gets the status line.
int exportButton(const char* label, const char* tip, const char* base, const char* ext, const std::function<std::string()>& build, std::string& note);
// The same without the button: save `text` now (used where a button already exists).
int exportSave(const char* base, const char* ext, const std::string& text, std::string& note);
// The note drawn after the buttons, in the disabled text colour.
void exportNote(const std::string& note);

}  // namespace kit
