// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Kristijonas Adomaitis and OnAir contributors

// Import of MMSSTV template files (.mtm, one template per file) into the SSTV editor's layout. The file is a raw dump of MMSSTV's draw group
// (little endian, 32 bit ints, no magic number): a group header, then a list of items (text, title bar, picture, box, line, ...). The
// format was read from the MMSSTV source (LGPL, Draw.cpp / Draw.h); this is our own reader. Everything is bounds checked: bad or cut-off
// input never crashes, it gives what was read so far (ok is false when not even the group header was valid).
#pragma once
#include "dect2/ham/ham_sstv_editor.h"
#include <cstdint>
#include <string>
#include <vector>

namespace dect2::ham::sstved {

// What the MMSSTV macros in a text become. A macro whose value is empty is left in the text as typed (so it stays visible).
//   %m my call   %c to call   %C to call, lower case   %n name   %q QTH   %r RST sent to him   %s my RST   %R first 3 of RST   %N rest of RST
//   %v version   %% a percent sign.   Time and date macros (%D %L %T %t %U %u %X) and the others are left as they are.
struct MmsstvMacros {
    std::string myCall, toCall, name, qth, rstSent, rstMine, version;
};

// A picture that sat inside the template (a Windows BMP file's bytes). The imported layer has an empty path: the caller saves the bytes to a
// file and puts that path in layout.layers[layerIndex].path.
struct MmsstvPicture { int layerIndex = -1; std::vector<uint8_t> bmp; };

struct MmsstvImport {
    bool ok = false;                       // the group header was valid
    Layout layout;                         // coordinates scaled to the target size
    int srcW = 320, srcH = 256;            // the template's own picture size
    std::vector<MmsstvPicture> pictures;
    std::vector<std::string> notes;        // what was skipped or approximated, one line each
};

// Template file bytes -> layout for a w x h picture (the SSTV mode's size). Rotation, gradients, shadows, stacking and slashed zero are
// kept; font names are not (the editor picks its own font); a top title bar becomes the header.
MmsstvImport importMmsstvTemplate(const uint8_t* data, size_t size, int w, int h, const MmsstvMacros& macros = {});

// Saves the template's pictures as dir/<prefix><n>.bmp and sets the layers' paths. Returns how many were written.
int writeMmsstvPictures(MmsstvImport& imp, const std::string& dir, const std::string& prefix);

// File extension MMSSTV uses for templates
inline const char* mmsstvTemplateExt() { return ".mtm"; }

}  // namespace dect2::ham::sstved
