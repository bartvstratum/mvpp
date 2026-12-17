// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <string>
#include <vector>

struct Config {
    std::vector<std::string> colormaps{"WhiteBlueGreenYellowRed", "viridis", "RdBu_r", "gray", "turbo"};
    std::string default_colormap = "WhiteBlueGreenYellowRed";
};

// $XDG_CONFIG_HOME/mvpp/config.ini (default ~/.config/mvpp/config.ini).
std::string config_path();

// Load the config, writing one with defaults on first run.
Config load_config();
