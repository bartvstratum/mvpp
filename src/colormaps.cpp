// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#include "colormaps.h"

#include <algorithm>
#include <cmath>
#include <thread>

#include "colormap_data.h"

bool find_colormap(const std::string& name, Colormap& out)
{
    std::string base = name;
    const bool reversed = base.size() > 2 && base.compare(base.size() - 2, 2, "_r") == 0;
    if (reversed) base.resize(base.size() - 2);
    for (const auto& c : colormap_data) {
        if (base != c.name) continue;
        out.name = name;
        for (int i = 0; i < 256; ++i) {
            const auto& rgb = c.rgb[reversed ? 255 - i : i];
            out.lut[i] = uint32_t(rgb[0]) | uint32_t(rgb[1]) << 8 | uint32_t(rgb[2]) << 16 | 0xFF000000u;
        }
        return true;
    }
    return false;
}

std::vector<std::string> colormap_names()
{
    std::vector<std::string> names;
    for (const auto& c : colormap_data) names.push_back(c.name);
    return names;
}

void colorize(const float* data, size_t ny, size_t nx, bool transpose, const Colormap& cmap,
              double vmin, double vmax, double gamma, uint32_t* out)
{
    const double range = vmax - vmin;
    const double inv = range != 0 ? 1.0 / range : 0.0;

    // Gamma: build a lookup over the normalised range to avoid pow() per pixel.
    constexpr int NG = 4096;
    std::vector<uint8_t> gamma_lut;
    if (gamma > 0 && gamma != 1) {
        gamma_lut.resize(NG + 1);
        for (int i = 0; i <= NG; ++i)
            gamma_lut[i] = uint8_t(std::min(255.0, std::pow(double(i) / NG, gamma) * 256));
    }

    auto rows = [&](size_t y0, size_t y1) {
        for (size_t iy = y0; iy < y1; ++iy) {
            uint32_t* o = out + iy * nx;
            for (size_t ix = 0; ix < nx; ++ix) {
                const float v = transpose ? data[ix * ny + iy] : data[iy * nx + ix];
                if (std::isnan(v)) {
                    o[ix] = 0;
                    continue;
                }
                double u = (v - vmin) * inv;
                u = u < 0 ? 0 : (u > 1 ? 1 : u);
                const int idx = gamma_lut.empty() ? std::min(255, int(u * 256)) : gamma_lut[int(u * NG)];
                o[ix] = cmap.lut[idx];
            }
        }
    };

    const size_t n = nx * ny;
    const unsigned nthreads = n < (1u << 18) ? 1 : std::min(8u, std::max(1u, std::thread::hardware_concurrency()));
    if (nthreads == 1) {
        rows(0, ny);
        return;
    }
    std::vector<std::thread> pool;
    for (unsigned t = 0; t < nthreads; ++t)
        pool.emplace_back(rows, ny * t / nthreads, ny * (t + 1) / nthreads);
    for (auto& th : pool) th.join();
}
