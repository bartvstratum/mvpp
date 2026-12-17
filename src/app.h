// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <SDL3/SDL.h>

#include <array>
#include <atomic>
#include <functional>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "imgui.h"

#include "colormaps.h"
#include "config.h"
#include "dataset.h"
#include "file_dialog.h"
#include "loader.h"

// One file's contribution to the 2-D plot (several for nested domains).
struct Layer {
    DatasetPtr ds;
    const Var* var = nullptr;
    size_t nx = 0, ny = 0;
    bool transpose = false;      // x dim comes before y dim in the variable
    std::vector<double> xc, yc;  // coordinates (indices if the file has none)
    std::vector<double> xe, ye;  // cell edges
    bool x_uniform = true, y_uniform = true;
    bool has_coords = false;
    SDL_Texture* tex = nullptr;
    std::vector<uint32_t> rgba;
    Slice data;
    SliceKey key;
};

// Line plot through a clicked point.
struct PointWindow {
    int id = 0;
    bool open = true;
    DatasetPtr ds;
    const Var* var = nullptr;
    std::string label;
    std::map<std::string, int> index;
    std::string sweep;
    std::vector<double> xs, ys;
    bool dirty = true;
    std::string error;
};

// Background min/max over all frames of a variable.
struct RangeJob {
    std::thread thread;
    std::atomic<bool> cancel{false};
    std::atomic<bool> done{false};
    std::atomic<float> progress{0};
    double vmin = 0, vmax = 0;
    bool valid = false;
    std::string key;  // group/var it was computed for
    bool applied = false;
};

class App {
public:
    App(SDL_Window* window, SDL_Renderer* renderer, const Config& config, std::function<void()> wake);
    ~App();

    void open_files(const std::vector<std::string>& paths);
    void draw();

    bool quit_requested() const { return quit_; }
    bool playing() const { return playing_; }
    // Nanoseconds until the next playback step is due.
    Uint64 ns_until_next_step() const;
    // Bumped whenever texture contents change (the draw lists may not).
    uint64_t generation() const { return generation_; }

private:
    enum class RangeMode { Global, Frame, Manual };

    void select_group(const std::string& group);
    void select_var(const std::string& name);
    void setup_plot();
    void clear_layers();
    std::vector<std::string> slice_dims() const;
    std::vector<SliceKey> frame_keys(const std::map<std::string, int>& index) const;
    void update_frame();
    void recolor();
    void start_global_range();
    void stop_global_range();
    void step_anim(int delta);
    void open_point(double x, double y);

    void draw_sidebar();
    void draw_plot_area();
    void draw_line_plot(const char* id, const std::vector<double>& xs, const std::vector<double>& ys,
                        const std::string& xlabel, const std::string& ylabel, bool x_datetime,
                        bool vertical, bool fit, ImVec2 size);
    void draw_colorbar(ImVec2 pos, float width, float height);
    void draw_point_window(PointWindow& pw);
    bool dim_slider(const std::string& dim, int& idx, int n, const Coord* c);

    const Var* base_var() const;
    const Coord* base_coord(const std::string& dim) const;

    SDL_Window* window_;
    SDL_Renderer* renderer_;
    std::function<void()> wake_;
    Loader loader_;
    FileDialog file_dialog_;

    std::vector<DatasetPtr> datasets_;  // coarsest domain first
    std::string cross_plane_;           // "xy"/"xz"/"yz" from the file name, if any
    std::string group_, var_name_;
    std::string x_dim_, y_dim_;
    std::map<std::string, int> index_;  // slider positions by dim name
    std::string anim_dim_;

    // 2-D plot.
    std::vector<Layer> layers_;
    std::vector<std::array<double, 4>> boxes_;  // nested-domain footprints
    bool refit_ = true;
    bool recolor_ = false;
    bool waiting_ = false;
    bool play_waiting_ = false;
    std::string hover_text_;
    // 1-D plot.
    bool line_mode_ = false;
    std::vector<double> line_x_, line_y_;
    bool line_fit_ = false;

    // Colours.
    std::vector<Colormap> colormaps_;
    int cmap_ = 0;
    RangeMode range_mode_ = RangeMode::Global;
    double vmin_ = 0, vmax_ = 1;
    bool gamma_on_ = false;
    float gamma_ = 0.5f;
    RangeJob range_;

    // Playback.
    bool playing_ = false;
    int fps_ = 10;
    Uint64 next_step_ns_ = 0;

    bool inspect_ = true;
    std::vector<PointWindow> points_;
    int next_point_id_ = 1;

    std::string error_;
    bool quit_ = false;
    uint64_t generation_ = 0;
};
