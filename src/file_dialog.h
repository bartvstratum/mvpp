// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <set>
#include <string>
#include <vector>

// Minimal ImGui file browser; multi-select with ctrl/shift-click.
class FileDialog {
public:
    void open(const std::string& start_dir);
    // Draw if open; true once the user picked files (returned in `out`).
    bool draw(std::vector<std::string>& out);

private:
    struct Entry {
        std::string name;
        bool is_dir;
    };
    void set_dir(const std::string& dir);

    bool visible_ = false;
    bool pending_open_ = false;
    bool show_all_ = false;
    std::string dir_;
    std::vector<Entry> entries_;
    std::set<std::string> selected_;
    int last_clicked_ = -1;
    std::string error_;
};
