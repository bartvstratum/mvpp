// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// 256 colours packed as RGBA bytes in memory (= ImU32 / SDL_PIXELFORMAT_RGBA32).
struct Colormap {
    std::string name;
    std::array<uint32_t, 256> lut{};
};

// Look up a colormap by name; "<name>_r" gives the reversed map.
bool find_colormap(const std::string& name, Colormap& out);

// Names of all built-in colormaps (without "_r" variants).
std::vector<std::string> colormap_names();

// Map an ny x nx field to RGBA. `transpose` means the data is stored [x][y].
// gamma > 0 applies a power-law normalisation. NaN becomes transparent.
// Output row iy holds data row iy (so row 0 is the first coordinate value).
void colorize(const float* data, size_t ny, size_t nx, bool transpose, const Colormap& cmap,
              double vmin, double vmax, double gamma, uint32_t* out);
