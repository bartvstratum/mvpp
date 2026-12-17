// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#include "file_dialog.h"

#include <algorithm>
#include <filesystem>

#include "imgui.h"

namespace fs = std::filesystem;

static bool is_data_file(const std::string& name)
{
    static const char* exts[] = {".nc", ".nc4", ".cdf", ".h5", ".hdf5", ".he5"};
    for (const char* e : exts) {
        const size_t n = std::char_traits<char>::length(e);
        if (name.size() > n && name.compare(name.size() - n, n, e) == 0) return true;
    }
    return false;
}

void FileDialog::open(const std::string& start_dir)
{
    visible_ = true;
    pending_open_ = true;
    set_dir(dir_.empty() ? start_dir : dir_);
}

void FileDialog::set_dir(const std::string& dir)
{
    std::error_code ec;
    fs::path p = fs::weakly_canonical(fs::path(dir), ec);
    if (ec) p = dir;
    std::vector<Entry> entries;
    for (fs::directory_iterator it(p, fs::directory_options::skip_permission_denied, ec), end; !ec && it != end;
         it.increment(ec)) {
        const std::string name = it->path().filename().string();
        if (name.empty() || name[0] == '.') continue;
        const bool is_dir = it->is_directory(ec);
        if (!is_dir && !show_all_ && !is_data_file(name)) continue;
        entries.push_back({name, is_dir});
    }
    if (ec) {
        error_ = "Can't read " + p.string() + ": " + ec.message();
        return;
    }
    error_.clear();
    std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) {
        if (a.is_dir != b.is_dir) return a.is_dir;
        return a.name < b.name;
    });
    dir_ = p.string();
    entries_ = std::move(entries);
    selected_.clear();
    last_clicked_ = -1;
}

bool FileDialog::draw(std::vector<std::string>& out)
{
    if (!visible_) return false;
    if (pending_open_) {
        ImGui::OpenPopup("Open files");
        pending_open_ = false;
    }
    bool done = false;
    const ImVec2 vp = ImGui::GetMainViewport()->Size;
    ImGui::SetNextWindowSize(ImVec2(vp.x * 0.6f, vp.y * 0.7f), ImGuiCond_Appearing);
    if (!ImGui::BeginPopupModal("Open files", &visible_)) return false;

    if (ImGui::Button("Up")) set_dir((fs::path(dir_) / "..").string());
    ImGui::SameLine();
    ImGui::TextUnformatted(dir_.c_str());
    if (ImGui::Checkbox("Show all files", &show_all_)) set_dir(dir_);
    if (!error_.empty()) ImGui::TextColored(ImVec4(0.8f, 0.1f, 0.1f, 1), "%s", error_.c_str());

    const float footer = ImGui::GetFrameHeightWithSpacing() * 1.2f;
    std::string enter_dir;
    if (ImGui::BeginChild("entries", ImVec2(0, -footer), ImGuiChildFlags_Borders)) {
        for (int i = 0; i < int(entries_.size()); ++i) {
            const Entry& e = entries_[i];
            const std::string label = e.is_dir ? "[" + e.name + "]" : e.name;
            const bool sel = selected_.count(e.name) > 0;
            if (ImGui::Selectable(label.c_str(), sel, ImGuiSelectableFlags_AllowDoubleClick)) {
                if (e.is_dir)
                    enter_dir = e.name;
                else {
                    const ImGuiIO& io = ImGui::GetIO();
                    if (io.KeyShift && last_clicked_ >= 0) {
                        const int a = std::min(last_clicked_, i), b = std::max(last_clicked_, i);
                        for (int j = a; j <= b; ++j)
                            if (!entries_[j].is_dir) selected_.insert(entries_[j].name);
                    }
                    else if (io.KeyCtrl) {
                        if (sel) selected_.erase(e.name);
                        else selected_.insert(e.name);
                    }
                    else {
                        selected_ = {e.name};
                        if (ImGui::IsMouseDoubleClicked(ImGuiMouseButton_Left)) done = true;
                    }
                    last_clicked_ = i;
                }
            }
        }
    }
    ImGui::EndChild();
    if (!enter_dir.empty()) set_dir((fs::path(dir_) / enter_dir).string());

    ImGui::BeginDisabled(selected_.empty());
    if (ImGui::Button("Open")) done = true;
    ImGui::EndDisabled();
    ImGui::SameLine();
    if (ImGui::Button("Cancel")) visible_ = false;
    ImGui::SameLine();
    ImGui::TextDisabled("ctrl/shift-click to select several nested-domain crosses");

    if (done && !selected_.empty()) {
        out.clear();
        for (const auto& n : selected_) out.push_back((fs::path(dir_) / n).string());
        visible_ = false;
    }
    else
        done = false;
    if (!visible_) ImGui::CloseCurrentPopup();
    ImGui::EndPopup();
    return done;
}
