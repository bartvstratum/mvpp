// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#include "config.h"

#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

static std::string trim(const std::string& s)
{
    const auto b = s.find_first_not_of(" \t\r\n");
    if (b == std::string::npos) return {};
    const auto e = s.find_last_not_of(" \t\r\n");
    return s.substr(b, e - b + 1);
}

std::string config_path()
{
    std::string base;
    if (const char* x = std::getenv("XDG_CONFIG_HOME"); x && *x)
        base = x;
    else if (const char* h = std::getenv("HOME"))
        base = std::string(h) + "/.config";
    else
        base = ".";
    return base + "/mvpp/config.ini";
}

static void write_config(const std::string& path, const Config& c)
{
    std::error_code ec;
    fs::create_directories(fs::path(path).parent_path(), ec);
    std::ofstream f(path);
    if (!f) return;
    f << "# mvpp settings\n";
    f << "# Available colormaps: any built-in name, add _r to reverse.\n";
    f << "colormaps = ";
    for (size_t i = 0; i < c.colormaps.size(); ++i) f << (i ? ", " : "") << c.colormaps[i];
    f << "\ndefault_colormap = " << c.default_colormap << "\n";
}

Config load_config()
{
    Config c;
    const std::string path = config_path();
    std::ifstream f(path);
    if (!f) {
        std::fprintf(stderr, "mvpp: writing default config to %s\n", path.c_str());
        write_config(path, c);
        return c;
    }
    std::fprintf(stderr, "mvpp: reading config from %s\n", path.c_str());
    std::string line;
    while (std::getline(f, line)) {
        line = trim(line);
        if (line.empty() || line[0] == '#') continue;
        const auto eq = line.find('=');
        if (eq == std::string::npos) continue;
        const std::string key = trim(line.substr(0, eq));
        const std::string value = trim(line.substr(eq + 1));
        if (key == "colormaps") {
            c.colormaps.clear();
            std::stringstream ss(value);
            std::string item;
            while (std::getline(ss, item, ','))
                if (!trim(item).empty()) c.colormaps.push_back(trim(item));
        }
        else if (key == "default_colormap")
            c.default_colormap = value;
    }
    return c;
}
