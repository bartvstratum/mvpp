// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#include "app.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <limits>
#include <set>

#include "implot.h"
#include "util.h"

namespace {

constexpr int PREFETCH_FRAMES = 8;
constexpr size_t RANGE_SLAB_VALUES = size_t(16) << 20;

bool is_uniform(const std::vector<double>& e)
{
    if (e.size() < 3) return true;
    const double d0 = e[1] - e[0];
    for (size_t i = 1; i + 1 < e.size(); ++i)
        if (std::abs((e[i + 1] - e[i]) - d0) > 1e-3 * std::abs(d0)) return false;
    return true;
}

std::string coord_text(const Coord* c, double v)
{
    return c && c->is_datetime ? format_unix_time(v) : format_value(v);
}

int find_dim(const Var& v, const std::string& d)
{
    for (size_t i = 0; i < v.dims.size(); ++i)
        if (v.dims[i] == d) return int(i);
    return -1;
}

// Dashed rectangle in pixel space.
void dashed_rect(ImDrawList* dl, ImVec2 a, ImVec2 b, ImU32 col, float thickness)
{
    const float dash = 6, gap = 4;
    auto line = [&](ImVec2 p, ImVec2 q) {
        const float dx = q.x - p.x, dy = q.y - p.y;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len <= 0) return;
        for (float s = 0; s < len; s += dash + gap) {
            const float e = std::min(len, s + dash);
            dl->AddLine(ImVec2(p.x + dx * s / len, p.y + dy * s / len), ImVec2(p.x + dx * e / len, p.y + dy * e / len),
                        col, thickness);
        }
    };
    line(a, ImVec2(b.x, a.y));
    line(ImVec2(b.x, a.y), b);
    line(b, ImVec2(a.x, b.y));
    line(ImVec2(a.x, b.y), a);
}

// Power-law colour scale as an axis transform (for the colorbar).
struct GammaTf {
    double lo = 0, hi = 1, g = 1;
};
GammaTf gamma_tf;

double gamma_forward(double v, void*)
{
    const double r = gamma_tf.hi - gamma_tf.lo;
    const double u = (v - gamma_tf.lo) / r;
    return gamma_tf.lo + std::copysign(std::pow(std::abs(u), gamma_tf.g), u) * r;
}

double gamma_inverse(double w, void*)
{
    const double r = gamma_tf.hi - gamma_tf.lo;
    const double t = (w - gamma_tf.lo) / r;
    return gamma_tf.lo + std::copysign(std::pow(std::abs(t), 1.0 / gamma_tf.g), t) * r;
}

int unix_time_formatter(double value, char* buf, int size, void*)
{
    return std::snprintf(buf, size_t(size), "%s", format_unix_time(value).c_str());
}

}  // namespace

App::App(SDL_Window* window, SDL_Renderer* renderer, const Config& config, std::function<void()> wake)
    : window_(window), renderer_(renderer), wake_(std::move(wake)), loader_(size_t(1) << 30)
{
    loader_.set_on_loaded(wake_);
    for (const auto& name : config.colormaps) {
        Colormap c;
        if (find_colormap(name, c))
            colormaps_.push_back(c);
        else
            std::fprintf(stderr, "mvpp: unknown colormap '%s' in config, skipping\n", name.c_str());
    }
    if (colormaps_.empty()) {
        Colormap c;
        find_colormap("viridis", c);
        colormaps_.push_back(c);
    }
    for (size_t i = 0; i < colormaps_.size(); ++i)
        if (colormaps_[i].name == config.default_colormap) cmap_ = int(i);
}

App::~App()
{
    stop_global_range();
    clear_layers();
}

// ---------------------------------------------------------------- data selection

const Var* App::base_var() const
{
    return datasets_.empty() ? nullptr : datasets_[0]->var(group_, var_name_);
}

const Coord* App::base_coord(const std::string& dim) const
{
    return datasets_.empty() ? nullptr : datasets_[0]->coord(group_, dim);
}

void App::open_files(const std::vector<std::string>& paths)
{
    std::vector<DatasetPtr> datasets;
    std::vector<std::string> resolved;
    try {
        resolved = resolve_domain_files(paths);
        for (const auto& p : resolved) datasets.push_back(std::make_shared<Dataset>(p));
    }
    catch (const std::exception& e) {
        error_ = e.what();
        return;
    }
    if (datasets.empty()) return;

    stop_global_range();
    playing_ = false;
    points_.clear();
    clear_layers();
    loader_.clear();
    datasets_ = std::move(datasets);
    index_.clear();

    CrossFileInfo info;
    cross_plane_ = parse_cross_filename(resolved[0], info) ? info.plane : "";

    std::string title = "mvpp - " + basename(resolved[0]);
    if (resolved.size() > 1) {
        std::string domains;
        for (const auto& p : resolved) {
            CrossFileInfo i;
            parse_cross_filename(p, i);
            domains += (domains.empty() ? "" : ",") + i.domain_str;
        }
        title = "mvpp - " + info.var + "." + info.plane + ".cross.{" + domains + "}." + info.ext;
    }
    SDL_SetWindowTitle(window_, title.c_str());

    std::string group = "/";
    for (const auto& g : datasets_[0]->groups())
        if (!g.vars.empty()) {
            group = g.path;
            break;
        }
    select_group(group);
}

void App::select_group(const std::string& group)
{
    group_ = group;
    const Group* g = datasets_[0]->group(group);
    if (g && !g->vars.empty())
        select_var(g->vars[0].name);
    else {
        stop_global_range();
        var_name_.clear();
        clear_layers();
        line_mode_ = false;
    }
}

void App::select_var(const std::string& name)
{
    var_name_ = name;
    const Var* v = base_var();
    if (!v) return;
    stop_global_range();
    x_dim_.clear();
    y_dim_.clear();

    if (v->dims.size() >= 2) {
        // Plane from the cross-file name (e.g. "xz": x horizontal, z vertical).
        if (cross_plane_.size() == 2) {
            for (const auto& d : v->dims) {
                if (x_dim_.empty() && spatial_letter(d) == cross_plane_.substr(0, 1)) x_dim_ = d;
                if (y_dim_.empty() && spatial_letter(d) == cross_plane_.substr(1, 1)) y_dim_ = d;
            }
        }
        if (x_dim_.empty() || y_dim_.empty()) {
            // Otherwise the last two non-singleton dims, ordered by the axis conventions.
            std::vector<std::string> cand;
            for (size_t i = 0; i < v->dims.size(); ++i)
                if (v->shape[i] > 1) cand.push_back(v->dims[i]);
            if (cand.size() < 2) cand = v->dims;
            std::tie(y_dim_, x_dim_) = default_xy(cand[cand.size() - 2], cand.back());
        }
    }
    setup_plot();
    if (range_mode_ == RangeMode::Global) start_global_range();
}

std::vector<std::string> App::slice_dims() const
{
    std::vector<std::string> out;
    if (const Var* v = base_var())
        for (const auto& d : v->dims)
            if (d != x_dim_ && d != y_dim_) out.push_back(d);
    return out;
}

void App::clear_layers()
{
    for (auto& l : layers_)
        if (l.tex) SDL_DestroyTexture(l.tex);
    layers_.clear();
    boxes_.clear();
}

void App::setup_plot()
{
    clear_layers();
    hover_text_.clear();
    line_mode_ = false;
    const Var* v = base_var();
    if (!v) return;

    if (v->dims.size() == 1) {
        line_mode_ = true;
        anim_dim_.clear();
        line_y_.clear();
        line_x_.clear();
        try {
            const auto data = datasets_[0]->read(*v, {0}, {v->shape[0]});
            line_y_.assign(data.begin(), data.end());
        }
        catch (const std::exception& e) {
            error_ = e.what();
        }
        const Coord* c = base_coord(v->dims[0]);
        for (size_t i = 0; i < line_y_.size(); ++i)
            line_x_.push_back(c && c->values.size() == line_y_.size() ? c->values[i] : double(i));
        line_fit_ = true;
        return;
    }

    for (const auto& d : slice_dims()) {
        const int n = int(v->shape[find_dim(*v, d)]);
        index_[d] = std::clamp(index_[d], 0, std::max(0, n - 1));
    }
    const auto sd = slice_dims();
    if (std::find(sd.begin(), sd.end(), anim_dim_) == sd.end()) {
        anim_dim_.clear();
        if (std::find(sd.begin(), sd.end(), "time") != sd.end())
            anim_dim_ = "time";
        else
            for (const auto& d : sd)
                if (v->shape[find_dim(*v, d)] > 1) {
                    anim_dim_ = d;
                    break;
                }
    }

    for (const auto& ds : datasets_) {
        const Var* lv = ds->var(group_, var_name_);
        if (!lv) {
            error_ = "'" + var_name_ + "' is missing in " + basename(ds->path());
            continue;
        }
        const int xi = find_dim(*lv, x_dim_), yi = find_dim(*lv, y_dim_);
        if (xi < 0 || yi < 0) continue;
        Layer L;
        L.ds = ds;
        L.var = lv;
        L.nx = lv->shape[xi];
        L.ny = lv->shape[yi];
        L.transpose = xi < yi;
        if (L.nx == 0 || L.ny == 0) continue;

        const Coord* cx = ds->coord(group_, x_dim_);
        const Coord* cy = ds->coord(group_, y_dim_);
        const bool hx = cx && cx->values.size() == L.nx, hy = cy && cy->values.size() == L.ny;
        L.xc = hx ? cx->values : std::vector<double>();
        L.yc = hy ? cy->values : std::vector<double>();
        for (size_t i = L.xc.size(); i < L.nx; ++i) L.xc.push_back(double(i));
        for (size_t i = L.yc.size(); i < L.ny; ++i) L.yc.push_back(double(i));
        L.has_coords = hx && hy;
        L.xe = cell_edges(L.xc);
        L.ye = cell_edges(L.yc);
        L.x_uniform = is_uniform(L.xe);
        L.y_uniform = is_uniform(L.ye);

        L.tex = SDL_CreateTexture(renderer_, SDL_PIXELFORMAT_RGBA32, SDL_TEXTUREACCESS_STREAMING, int(L.nx),
                                  int(L.ny));
        if (!L.tex) {
            error_ = std::string("Can't create a ") + std::to_string(L.nx) + "x" + std::to_string(L.ny) +
                     " texture: " + SDL_GetError();
            continue;
        }
        SDL_SetTextureBlendMode(L.tex, SDL_BLENDMODE_BLEND);
        SDL_SetTextureScaleMode(L.tex, SDL_SCALEMODE_NEAREST);
        L.rgba.assign(L.nx * L.ny, 0);
        SDL_UpdateTexture(L.tex, nullptr, L.rgba.data(), int(L.nx * 4));
        layers_.push_back(std::move(L));
    }

    // Footprints of the nested domains, only when plotting the cross-section plane itself.
    if (layers_.size() > 1 && cross_plane_.size() == 2) {
        const std::set<std::string> plane{cross_plane_.substr(0, 1), cross_plane_.substr(1, 1)};
        const std::set<std::string> axes{spatial_letter(x_dim_), spatial_letter(y_dim_)};
        const bool coords = std::all_of(layers_.begin(), layers_.end(), [](const Layer& l) { return l.has_coords; });
        if (plane == axes && coords)
            for (size_t i = 1; i < layers_.size(); ++i) {
                const auto ex = dim_edges(layers_[i].xc, x_dim_);
                const auto ey = dim_edges(layers_[i].yc, y_dim_);
                boxes_.push_back({ex.first, ex.second, ey.first, ey.second});
            }
    }
    refit_ = true;
    recolor_ = true;
}

// ---------------------------------------------------------------- frames

std::vector<SliceKey> App::frame_keys(const std::map<std::string, int>& index) const
{
    std::vector<SliceKey> keys;
    for (const auto& l : layers_) {
        SliceKey k;
        k.ds = l.ds;
        k.var = l.var;
        for (size_t i = 0; i < l.var->dims.size(); ++i) {
            const auto& d = l.var->dims[i];
            if (d == x_dim_ || d == y_dim_) {
                k.start.push_back(0);
                k.count.push_back(l.var->shape[i]);
            }
            else {
                auto it = index.find(d);
                const int idx = it == index.end() ? 0 : it->second;
                k.start.push_back(size_t(std::clamp(idx, 0, std::max(0, int(l.var->shape[i]) - 1))));
                k.count.push_back(1);
            }
        }
        keys.push_back(std::move(k));
    }
    return keys;
}

void App::update_frame()
{
    if (line_mode_ || layers_.empty()) return;

    const auto keys = frame_keys(index_);
    std::vector<Slice> slices;
    std::vector<SliceKey> req;
    bool all = true;
    for (const auto& k : keys) {
        slices.push_back(loader_.get(k));
        if (!slices.back()) {
            all = false;
            req.push_back(k);
        }
    }
    // Prefetch ahead along the animation dimension while playing.
    const Var* v = base_var();
    if (playing_ && !anim_dim_.empty() && v) {
        const int n = int(v->shape[find_dim(*v, anim_dim_)]);
        auto next = index_;
        for (int s = 1; s <= std::min(PREFETCH_FRAMES, n - 1); ++s) {
            next[anim_dim_] = (index_[anim_dim_] + s) % n;
            for (auto& k : frame_keys(next))
                if (!loader_.get(k)) req.push_back(std::move(k));
        }
    }
    if (!req.empty()) loader_.request(req);
    waiting_ = !all;

    if (all)
        for (size_t i = 0; i < layers_.size(); ++i)
            if (layers_[i].data != slices[i]) {
                layers_[i].data = slices[i];
                layers_[i].key = keys[i];
                recolor_ = true;
            }

    if (range_.done && !range_.applied) {
        range_.applied = true;
        recolor_ = true;
    }
    if (recolor_) recolor();

    const std::string err = loader_.take_error();
    if (!err.empty()) error_ = err;
}

void App::recolor()
{
    recolor_ = false;
    if (range_mode_ != RangeMode::Manual) {
        bool use_global = range_mode_ == RangeMode::Global && range_.done && range_.valid &&
                          range_.key == group_ + "/" + var_name_;
        if (use_global) {
            vmin_ = range_.vmin;
            vmax_ = range_.vmax;
        }
        else {
            double lo = std::numeric_limits<double>::infinity(), hi = -lo;
            bool any = false;
            for (const auto& l : layers_) {
                if (!l.data) continue;
                for (float x : *l.data)
                    if (!std::isnan(x)) {
                        lo = std::min(lo, double(x));
                        hi = std::max(hi, double(x));
                        any = true;
                    }
            }
            if (!any) return;
            vmin_ = lo;
            vmax_ = hi;
        }
    }
    const Colormap& cm = colormaps_[cmap_];
    for (auto& l : layers_) {
        if (!l.data || !l.tex) continue;
        colorize(l.data->data(), l.ny, l.nx, l.transpose, cm, vmin_, vmax_, gamma_on_ ? gamma_ : 0.0, l.rgba.data());
        SDL_UpdateTexture(l.tex, nullptr, l.rgba.data(), int(l.nx * 4));
    }
    ++generation_;
}

void App::start_global_range()
{
    stop_global_range();
    std::vector<std::pair<DatasetPtr, const Var*>> vars;
    for (const auto& ds : datasets_)
        if (const Var* v = ds->var(group_, var_name_)) vars.push_back({ds, v});
    if (vars.empty()) return;

    range_.cancel = false;
    range_.done = false;
    range_.applied = false;
    range_.valid = false;
    range_.progress = 0;
    range_.key = group_ + "/" + var_name_;
    range_.thread = std::thread([this, vars] {
        double lo = std::numeric_limits<double>::infinity(), hi = -lo;
        // Read in slabs of at most RANGE_SLAB_VALUES, iterating over the leading dims.
        size_t total = 0, done = 0;
        Uint64 last_wake = SDL_GetTicksNS();
        std::vector<size_t> nlead;
        for (const auto& [ds, v] : vars) {
            size_t k = 0, rest = 1;
            for (size_t s : v->shape) rest *= s;
            while (k < v->shape.size() - 1 && rest > RANGE_SLAB_VALUES) rest /= std::max<size_t>(1, v->shape[k++]);
            size_t n = 1;
            for (size_t i = 0; i < k; ++i) n *= v->shape[i];
            nlead.push_back(k);
            total += n;
        }
        for (size_t vi = 0; vi < vars.size(); ++vi) {
            const auto& [ds, v] = vars[vi];
            const size_t k = nlead[vi], nd = v->shape.size();
            std::vector<size_t> start(nd, 0), count(v->shape);
            for (size_t i = 0; i < k; ++i) count[i] = 1;
            bool more = true;
            for (size_t s : v->shape)
                if (s == 0) more = false;
            while (more) {
                if (range_.cancel) return;
                try {
                    for (float x : ds->read(*v, start, count))
                        if (!std::isnan(x)) {
                            lo = std::min(lo, double(x));
                            hi = std::max(hi, double(x));
                        }
                }
                catch (const std::exception&) {
                    break;
                }
                range_.progress = float(++done) / float(std::max<size_t>(1, total));
                if (SDL_GetTicksNS() - last_wake > 200'000'000 && wake_) {
                    last_wake = SDL_GetTicksNS();
                    wake_();  // redraw the progress bar
                }
                // Odometer over the leading k dims.
                more = false;
                for (size_t i = k; i-- > 0;) {
                    if (++start[i] < v->shape[i]) {
                        more = true;
                        break;
                    }
                    start[i] = 0;
                }
            }
        }
        range_.vmin = lo;
        range_.vmax = hi;
        range_.valid = lo <= hi;
        range_.done = true;
        if (wake_) wake_();
    });
}

void App::stop_global_range()
{
    range_.cancel = true;
    if (range_.thread.joinable()) range_.thread.join();
    range_.done = false;
    range_.valid = false;
}

void App::step_anim(int delta)
{
    const Var* v = base_var();
    if (!v || anim_dim_.empty() || line_mode_) return;
    const int n = int(v->shape[find_dim(*v, anim_dim_)]);
    if (n <= 0) return;
    index_[anim_dim_] = ((index_[anim_dim_] + delta) % n + n) % n;
}

Uint64 App::ns_until_next_step() const
{
    if (!playing_) return UINT64_MAX;
    if (play_waiting_) return 200'000'000;  // the loader wakes us when data arrives
    const Uint64 now = SDL_GetTicksNS();
    return next_step_ns_ > now ? next_step_ns_ - now : 0;
}

void App::open_point(double x, double y)
{
    const Layer* chosen = &layers_[0];
    for (auto it = layers_.rbegin(); it != layers_.rend(); ++it) {
        const auto [x0, x1] = std::minmax(it->xe.front(), it->xe.back());
        const auto [y0, y1] = std::minmax(it->ye.front(), it->ye.back());
        if (x >= x0 && x <= x1 && y >= y0 && y <= y1) {
            chosen = &*it;
            break;
        }
    }
    PointWindow pw;
    pw.id = next_point_id_++;
    pw.ds = chosen->ds;
    pw.var = chosen->var;
    for (const auto& d : pw.var->dims) pw.index[d] = index_.count(d) ? index_[d] : 0;
    const size_t ix = nearest_index(chosen->xc, x), iy = nearest_index(chosen->yc, y);
    pw.index[x_dim_] = int(ix);
    pw.index[y_dim_] = int(iy);
    pw.sweep = default_sweep_dim(pw.var->dims);
    pw.label = var_name_ + " at " + x_dim_ + "=" + format_value(chosen->xc[ix]) + ", " + y_dim_ + "=" +
               format_value(chosen->yc[iy]);
    if (datasets_.size() > 1) pw.label += " (" + basename(pw.ds->path()) + ")";
    points_.push_back(std::move(pw));
}

// ---------------------------------------------------------------- UI

void App::draw()
{
    const ImGuiIO& io = ImGui::GetIO();

    // Keyboard shortcuts.
    if (!io.WantTextInput) {
        if (ImGui::IsKeyPressed(ImGuiKey_RightArrow)) step_anim(+1);
        if (ImGui::IsKeyPressed(ImGuiKey_LeftArrow)) step_anim(-1);
        if (ImGui::IsKeyPressed(ImGuiKey_Space, false) && !anim_dim_.empty()) playing_ = !playing_;
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_O, false)) file_dialog_.open(std::filesystem::current_path().string());
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_Q, false)) quit_ = true;
    }

    // Playback: step only once the next frame is loaded, so no frame is skipped.
    play_waiting_ = false;
    if (playing_ && !anim_dim_.empty() && !layers_.empty()) {
        const Uint64 now = SDL_GetTicksNS();
        if (now >= next_step_ns_) {
            const Var* v = base_var();
            const int n = int(v->shape[find_dim(*v, anim_dim_)]);
            auto next = index_;
            next[anim_dim_] = (index_[anim_dim_] + 1) % std::max(1, n);
            bool ready = true;
            for (const auto& k : frame_keys(next))
                if (!loader_.get(k)) ready = false;
            if (ready) {
                index_ = next;
                next_step_ns_ = now + Uint64(1e9 / fps_);
            }
            else
                play_waiting_ = true;
        }
    }
    else
        playing_ = false;

    update_frame();

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->WorkPos);
    ImGui::SetNextWindowSize(vp->WorkSize);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 0);
    ImGui::Begin("main", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_MenuBar |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | ImGuiWindowFlags_NoSavedSettings);
    ImGui::PopStyleVar();

    if (ImGui::BeginMenuBar()) {
        if (ImGui::BeginMenu("File")) {
            if (ImGui::MenuItem("Open...", "Ctrl+O")) file_dialog_.open(std::filesystem::current_path().string());
            ImGui::Separator();
            if (ImGui::MenuItem("Quit", "Ctrl+Q")) quit_ = true;
            ImGui::EndMenu();
        }
        ImGui::EndMenuBar();
    }

    const float sidebar_w = ImGui::GetFontSize() * 19;
    if (ImGui::BeginChild("sidebar", ImVec2(sidebar_w, 0), ImGuiChildFlags_ResizeX)) draw_sidebar();
    ImGui::EndChild();
    ImGui::SameLine();
    if (ImGui::BeginChild("plotarea", ImVec2(0, 0))) draw_plot_area();
    ImGui::EndChild();

    std::vector<std::string> picked;
    if (file_dialog_.draw(picked)) open_files(picked);

    if (!error_.empty() && !ImGui::IsPopupOpen("Error")) ImGui::OpenPopup("Error");
    if (ImGui::BeginPopupModal("Error", nullptr, ImGuiWindowFlags_AlwaysAutoResize)) {
        ImGui::PushTextWrapPos(ImGui::GetFontSize() * 35);
        ImGui::TextUnformatted(error_.c_str());
        ImGui::PopTextWrapPos();
        if (ImGui::Button("OK") || ImGui::IsKeyPressed(ImGuiKey_Escape) || ImGui::IsKeyPressed(ImGuiKey_Enter)) {
            error_.clear();
            ImGui::CloseCurrentPopup();
        }
        ImGui::EndPopup();
    }
    ImGui::End();

    for (auto& pw : points_) draw_point_window(pw);
    points_.erase(std::remove_if(points_.begin(), points_.end(), [](const PointWindow& p) { return !p.open; }),
                  points_.end());
}

bool App::dim_slider(const std::string& dim, int& idx, int n, const Coord* c)
{
    bool changed = false;
    ImGui::PushID(dim.c_str());
    std::string label = dim;
    if (c && idx >= 0 && size_t(idx) < c->values.size()) {
        label += " (" + coord_text(c, c->values[idx]);
        if (!c->is_datetime && !c->units.empty() && dim != "time") label += " " + c->units;
        label += ")";
    }
    ImGui::TextUnformatted(label.c_str());
    const float bw = ImGui::GetFrameHeight();
    const float sp = ImGui::GetStyle().ItemInnerSpacing.x;
    ImGui::BeginDisabled(n <= 1);
    if (ImGui::ArrowButton("##prev", ImGuiDir_Left)) {
        idx = std::max(0, idx - 1);
        changed = true;
    }
    ImGui::SameLine(0, sp);
    ImGui::SetNextItemWidth(ImGui::GetContentRegionAvail().x - bw - sp);
    changed |= ImGui::SliderInt("##idx", &idx, 0, std::max(0, n - 1), "%d", ImGuiSliderFlags_AlwaysClamp);
    ImGui::SameLine(0, sp);
    if (ImGui::ArrowButton("##next", ImGuiDir_Right)) {
        idx = std::min(n - 1, idx + 1);
        changed = true;
    }
    ImGui::EndDisabled();
    ImGui::PopID();
    return changed;
}

void App::draw_sidebar()
{
    if (datasets_.empty()) {
        ImGui::TextWrapped("No file open. Use File > Open (Ctrl+O).");
        return;
    }
    const auto& groups = datasets_[0]->groups();

    ImGui::SeparatorText("Data");
    if (groups.size() > 1) {
        ImGui::TextUnformatted("Group");
        ImGui::SetNextItemWidth(-1);
        const std::string glabel = group_ == "/" ? "(root)" : group_.substr(1);
        if (ImGui::BeginCombo("##group", glabel.c_str())) {
            for (const auto& g : groups) {
                const std::string l = g.path == "/" ? "(root)" : g.path.substr(1);
                if (ImGui::Selectable(l.c_str(), g.path == group_)) {
                    const std::string p = g.path;
                    select_group(p);
                    break;
                }
            }
            ImGui::EndCombo();
        }
    }

    ImGui::TextUnformatted("Variable");
    ImGui::SetNextItemWidth(-1);
    if (ImGui::BeginCombo("##var", var_name_.c_str(), ImGuiComboFlags_HeightLarge)) {
        static char filter[64] = "";
        if (ImGui::IsWindowAppearing()) {
            filter[0] = 0;
            ImGui::SetKeyboardFocusHere();
        }
        ImGui::SetNextItemWidth(-1);
        ImGui::InputTextWithHint("##filter", "filter", filter, sizeof(filter));
        std::string f = filter;
        std::transform(f.begin(), f.end(), f.begin(), ::tolower);
        if (const Group* g = datasets_[0]->group(group_)) {
            std::string pick;
            for (const auto& v : g->vars) {
                std::string lower = v.name;
                std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
                if (!f.empty() && lower.find(f) == std::string::npos) continue;
                if (ImGui::Selectable(v.name.c_str(), v.name == var_name_)) pick = v.name;
                if (ImGui::IsItemHovered() && (!v.long_name.empty() || !v.units.empty())) {
                    std::string dims;
                    for (const auto& d : v.dims) dims += (dims.empty() ? "" : ", ") + d;
                    ImGui::SetTooltip("%s [%s]\n(%s)", v.long_name.c_str(), v.units.c_str(), dims.c_str());
                }
            }
            if (!pick.empty()) select_var(pick);
        }
        ImGui::EndCombo();
    }

    const Var* v = base_var();
    if (!v) return;

    if (v->dims.size() >= 2) {
        ImGui::SeparatorText("Axes");
        auto axis_combo = [&](const char* label, std::string& dim, std::string& other) {
            ImGui::TextUnformatted(label);
            ImGui::SameLine(ImGui::GetFontSize() * 4);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo((std::string("##") + label).c_str(), dim.c_str())) {
                for (const auto& d : v->dims)
                    if (ImGui::Selectable(d.c_str(), d == dim) && d != dim) {
                        if (d == other) other = dim;
                        dim = d;
                        setup_plot();
                    }
                ImGui::EndCombo();
            }
        };
        axis_combo("X axis", x_dim_, y_dim_);
        axis_combo("Y axis", y_dim_, x_dim_);

        const auto sd = slice_dims();
        if (!sd.empty()) {
            ImGui::SeparatorText("Dimensions");
            for (const auto& d : sd) {
                const int n = int(v->shape[find_dim(*v, d)]);
                dim_slider(d, index_[d], n, base_coord(d));
            }
        }

        if (!sd.empty() && ImGui::CollapsingHeader("Animate", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::TextUnformatted("Dim");
            ImGui::SameLine(ImGui::GetFontSize() * 4);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##anim", anim_dim_.c_str())) {
                for (const auto& d : sd)
                    if (ImGui::Selectable(d.c_str(), d == anim_dim_)) anim_dim_ = d;
                ImGui::EndCombo();
            }
            ImGui::BeginDisabled(anim_dim_.empty());
            if (ImGui::Button("Restart")) index_[anim_dim_] = 0;
            ImGui::SameLine();
            if (ImGui::Button(playing_ ? "Pause" : "Play", ImVec2(ImGui::GetFontSize() * 4, 0))) {
                playing_ = !playing_;
                next_step_ns_ = 0;
            }
            ImGui::SameLine();
            if (ImGui::ArrowButton("##back", ImGuiDir_Left)) step_anim(-1);
            ImGui::SameLine();
            if (ImGui::ArrowButton("##fwd", ImGuiDir_Right)) step_anim(+1);
            ImGui::SetNextItemWidth(-1);
            ImGui::SliderInt("##fps", &fps_, 1, 60, "%d fps");
            ImGui::EndDisabled();
        }

        if (ImGui::CollapsingHeader("Colors", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::TextUnformatted("Map");
            ImGui::SameLine(ImGui::GetFontSize() * 4);
            ImGui::SetNextItemWidth(-1);
            if (ImGui::BeginCombo("##cmap", colormaps_[cmap_].name.c_str())) {
                for (int i = 0; i < int(colormaps_.size()); ++i)
                    if (ImGui::Selectable(colormaps_[i].name.c_str(), i == cmap_)) {
                        cmap_ = i;
                        recolor_ = true;
                    }
                ImGui::EndCombo();
            }

            int mode = int(range_mode_);
            ImGui::TextUnformatted("Range");
            ImGui::SameLine(ImGui::GetFontSize() * 4);
            bool mode_changed = ImGui::RadioButton("Global", &mode, int(RangeMode::Global));
            ImGui::SameLine();
            mode_changed |= ImGui::RadioButton("Frame", &mode, int(RangeMode::Frame));
            ImGui::SameLine();
            mode_changed |= ImGui::RadioButton("Fixed", &mode, int(RangeMode::Manual));
            if (mode_changed) {
                range_mode_ = RangeMode(mode);
                // Reuse a scan that is running or done for this variable.
                if (range_mode_ == RangeMode::Global &&
                    !(range_.key == group_ + "/" + var_name_ && range_.thread.joinable()))
                    start_global_range();
                recolor_ = true;
            }
            if (range_mode_ == RangeMode::Global && !range_.done && range_.thread.joinable())
                ImGui::ProgressBar(range_.progress, ImVec2(-1, 0), "scanning all frames...");
            const float half = (ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2;
            ImGui::SetNextItemWidth(half);
            bool edited = ImGui::InputDouble("##vmin", &vmin_, 0, 0, "%.5g", ImGuiInputTextFlags_EnterReturnsTrue);
            edited |= ImGui::IsItemDeactivatedAfterEdit();
            ImGui::SameLine();
            ImGui::SetNextItemWidth(half);
            edited |= ImGui::InputDouble("##vmax", &vmax_, 0, 0, "%.5g", ImGuiInputTextFlags_EnterReturnsTrue);
            edited |= ImGui::IsItemDeactivatedAfterEdit();
            if (edited) {
                range_mode_ = RangeMode::Manual;
                recolor_ = true;
            }
            if (ImGui::Checkbox("Power law", &gamma_on_)) recolor_ = true;
            ImGui::SameLine();
            ImGui::SetNextItemWidth(-1);
            ImGui::BeginDisabled(!gamma_on_);
            if (ImGui::SliderFloat("##gamma", &gamma_, 0.1f, 3.0f, "gamma %.2f", ImGuiSliderFlags_Logarithmic))
                recolor_ = true;
            ImGui::EndDisabled();
        }

        if (ImGui::CollapsingHeader("View", ImGuiTreeNodeFlags_DefaultOpen)) {
            ImGui::Checkbox("Click to inspect point", &inspect_);
            if (ImGui::Button("Reset zoom")) refit_ = true;
        }
    }

    ImGui::Spacing();
    ImGui::PushStyleColor(ImGuiCol_Text, ImGui::GetStyleColorVec4(ImGuiCol_TextDisabled));
    ImGui::TextWrapped(
        "Drag: pan, wheel: zoom, right-drag: zoom box, right double-click: fit, "
        "click: inspect, left/right: step, space: play/pause.");
    ImGui::PopStyleColor();
}

void App::draw_line_plot(const char* id, const std::vector<double>& xs, const std::vector<double>& ys,
                         const std::string& xlabel, const std::string& ylabel, bool x_datetime, bool vertical,
                         bool fit, ImVec2 size)
{
    // xs = coordinate, ys = values. Vertical: coordinate on the y-axis (profiles).
    if (fit) ImPlot::SetNextAxesToFit();
    if (!ImPlot::BeginPlot(id, size, ImPlotFlags_NoLegend)) return;
    ImPlot::SetupAxes(vertical ? ylabel.c_str() : xlabel.c_str(), vertical ? xlabel.c_str() : ylabel.c_str());
    if (x_datetime) ImPlot::SetupAxisFormat(vertical ? ImAxis_Y1 : ImAxis_X1, unix_time_formatter);
    ImPlotSpec spec;
    spec.Flags = ImPlotLineFlags_SkipNaN;
    spec.LineWeight = 1.5f;
    const int n = int(std::min(xs.size(), ys.size()));
    if (vertical)
        ImPlot::PlotLine("##line", ys.data(), xs.data(), n, spec);
    else
        ImPlot::PlotLine("##line", xs.data(), ys.data(), n, spec);
    ImPlot::EndPlot();
}

void App::draw_colorbar(ImVec2 pos, float width, float height)
{
    ImGui::SetCursorScreenPos(pos);
    double lo = vmin_, hi = vmax_;
    if (!(hi > lo)) hi = lo + (lo == 0 ? 1 : std::abs(lo) * 1e-6);
    const Var* v = base_var();
    const bool gamma = gamma_on_ && gamma_ != 1.0f;
    if (!ImPlot::BeginPlot("##cbar", ImVec2(width, height),
                           ImPlotFlags_NoTitle | ImPlotFlags_NoLegend | ImPlotFlags_NoMouseText | ImPlotFlags_NoMenus |
                               ImPlotFlags_NoInputs | ImPlotFlags_NoFrame))
        return;
    ImPlot::SetupAxis(ImAxis_X1, nullptr, ImPlotAxisFlags_NoDecorations);
    ImPlot::SetupAxis(ImAxis_Y1, v && !v->units.empty() ? v->units.c_str() : nullptr,
                      ImPlotAxisFlags_Opposite | ImPlotAxisFlags_NoGridLines);
    if (gamma) {
        gamma_tf = {lo, hi, double(gamma_)};
        ImPlot::SetupAxisScale(ImAxis_Y1, gamma_forward, gamma_inverse);
    }
    ImPlot::SetupAxesLimits(0, 1, lo, hi, ImPlotCond_Always);
    ImPlot::SetupFinish();
    ImDrawList* dl = ImPlot::GetPlotDrawList();
    const auto& lut = colormaps_[cmap_].lut;
    for (int i = 0; i < 256; ++i) {
        auto value = [&](double t) { return lo + (gamma ? std::pow(t, 1.0 / gamma_) : t) * (hi - lo); };
        const ImVec2 a = ImPlot::PlotToPixels(0, value(i / 256.0));
        const ImVec2 b = ImPlot::PlotToPixels(1, value((i + 1) / 256.0));
        dl->AddRectFilled(ImVec2(a.x, std::min(a.y, b.y) - 0.5f), ImVec2(b.x, std::max(a.y, b.y) + 0.5f), lut[i]);
    }
    ImPlot::EndPlot();
}

void App::draw_plot_area()
{
    if (datasets_.empty()) return;
    const Var* v = base_var();
    if (!v) {
        ImGui::TextDisabled("No variables in this group.");
        return;
    }

    if (line_mode_) {
        const Coord* c = base_coord(v->dims[0]);
        const std::string xl = dim_label(v->dims[0], c ? c->units : "");
        const std::string yl = dim_label(v->name, v->units);
        draw_line_plot((v->name + "##line").c_str(), line_x_, line_y_, xl, yl, c && c->is_datetime,
                       is_y_axis_dim(v->dims[0]), line_fit_, ImVec2(-1, -1));
        line_fit_ = false;
        return;
    }
    if (layers_.empty()) return;

    const ImGuiStyle& style = ImGui::GetStyle();
    const ImPlotStyle& pstyle = ImPlot::GetStyle();
    const ImVec2 avail = ImGui::GetContentRegionAvail();
    const float status_h = ImGui::GetTextLineHeightWithSpacing();
    const float cb_w = ImGui::GetFontSize() * 7;
    const ImVec2 plot_size(std::max(50.0f, avail.x - cb_w - style.ItemSpacing.x), std::max(50.0f, avail.y - status_h));
    const ImVec2 frame_pos = ImGui::GetCursorScreenPos();

    const Coord* cx = base_coord(x_dim_);
    const Coord* cy = base_coord(y_dim_);
    const bool x_dt = cx && cx->is_datetime, y_dt = cy && cy->is_datetime;
    ImVec2 area_pos(0, 0), area_size(0, 0);

    std::string title = var_name_;
    if (!v->long_name.empty()) title += ": " + v->long_name;
    title += "##main";
    if (ImPlot::BeginPlot(title.c_str(), plot_size, ImPlotFlags_NoLegend | ImPlotFlags_NoMouseText | ImPlotFlags_NoMenus)) {
        ImPlot::SetupAxes(dim_label(x_dim_, cx ? cx->units : "").c_str(), dim_label(y_dim_, cy ? cy->units : "").c_str());
        if (x_dt) ImPlot::SetupAxisFormat(ImAxis_X1, unix_time_formatter);
        if (y_dt) ImPlot::SetupAxisFormat(ImAxis_Y1, unix_time_formatter);
        if (refit_) {
            double x0 = INFINITY, x1 = -INFINITY, y0 = INFINITY, y1 = -INFINITY;
            for (const auto& l : layers_) {
                x0 = std::min({x0, l.xe.front(), l.xe.back()});
                x1 = std::max({x1, l.xe.front(), l.xe.back()});
                y0 = std::min({y0, l.ye.front(), l.ye.back()});
                y1 = std::max({y1, l.ye.front(), l.ye.back()});
            }
            ImPlot::SetupAxesLimits(x0, x1, y0, y1, ImPlotCond_Always);
            refit_ = false;
        }
        ImPlot::SetupFinish();

        area_pos = ImPlot::GetPlotPos();
        area_size = ImPlot::GetPlotSize();
        ImDrawList* dl = ImPlot::GetPlotDrawList();
        ImPlot::PushPlotClipRect();
        dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_SetSamplerNearest, nullptr);
        for (const auto& l : layers_) {
            if (!l.tex || !l.data) continue;
            const ImTextureRef tex((ImTextureID)(intptr_t)l.tex);
            // One quad if the grid is uniform, else one strip per row/column, so that
            // stretched grids (e.g. z) are drawn exactly.
            std::vector<size_t> xs{0, l.nx}, ys{0, l.ny};
            if (!l.x_uniform) {
                xs.resize(l.nx + 1);
                for (size_t i = 0; i <= l.nx; ++i) xs[i] = i;
            }
            if (!l.y_uniform) {
                ys.resize(l.ny + 1);
                for (size_t j = 0; j <= l.ny; ++j) ys[j] = j;
            }
            for (size_t b = 0; b + 1 < ys.size(); ++b) {
                const size_t j0 = ys[b], j1 = ys[b + 1];
                for (size_t a = 0; a + 1 < xs.size(); ++a) {
                    const size_t i0 = xs[a], i1 = xs[a + 1];
                    const ImVec2 p0 = ImPlot::PlotToPixels(l.xe[i0], l.ye[j0]);
                    const ImVec2 p1 = ImPlot::PlotToPixels(l.xe[i1], l.ye[j1]);
                    if (std::max(p0.x, p1.x) < area_pos.x || std::min(p0.x, p1.x) > area_pos.x + area_size.x ||
                        std::max(p0.y, p1.y) < area_pos.y || std::min(p0.y, p1.y) > area_pos.y + area_size.y)
                        continue;
                    dl->AddImage(tex, p0, p1, ImVec2(float(i0) / l.nx, float(j0) / l.ny),
                                 ImVec2(float(i1) / l.nx, float(j1) / l.ny));
                }
            }
        }
        dl->AddCallback(ImGui::GetPlatformIO().DrawCallback_SetSamplerLinear, nullptr);
        for (const auto& b : boxes_)
            dashed_rect(dl, ImPlot::PlotToPixels(b[0], b[2]), ImPlot::PlotToPixels(b[1], b[3]), IM_COL32(0, 0, 0, 255),
                        1.5f);
        ImPlot::PopPlotClipRect();

        if (ImPlot::IsPlotHovered()) {
            const ImPlotPoint mp = ImPlot::GetPlotMousePos();
            hover_text_ = x_dim_ + " = " + coord_text(cx, mp.x) + ",  " + y_dim_ + " = " + coord_text(cy, mp.y);
            for (auto it = layers_.rbegin(); it != layers_.rend(); ++it) {
                const auto [x0, x1] = std::minmax(it->xe.front(), it->xe.back());
                const auto [y0, y1] = std::minmax(it->ye.front(), it->ye.back());
                if (!it->data || mp.x < x0 || mp.x > x1 || mp.y < y0 || mp.y > y1) continue;
                const size_t ix = nearest_index(it->xc, mp.x), iy = nearest_index(it->yc, mp.y);
                const float val = it->transpose ? (*it->data)[ix * it->ny + iy] : (*it->data)[iy * it->nx + ix];
                hover_text_ += ",  " + var_name_ + " = " + format_value(val) + "  [" + std::to_string(ix) + ", " +
                               std::to_string(iy) + "]";
                break;
            }
            const ImGuiIO& io = ImGui::GetIO();
            if (inspect_ && ImGui::IsMouseReleased(ImGuiMouseButton_Left) &&
                io.MouseDragMaxDistanceSqr[0] < io.MouseDragThreshold * io.MouseDragThreshold &&
                io.MouseClickedLastCount[0] < 2)
                open_point(mp.x, mp.y);
        }
        ImPlot::EndPlot();
    }

    if (area_size.x > 0)
        draw_colorbar(ImVec2(frame_pos.x + plot_size.x + style.ItemSpacing.x, area_pos.y - pstyle.PlotPadding.y), cb_w,
                      area_size.y + 2 * pstyle.PlotPadding.y);

    ImGui::SetCursorScreenPos(ImVec2(frame_pos.x, frame_pos.y + plot_size.y + style.ItemSpacing.y));
    if (waiting_)
        ImGui::TextDisabled("loading...");
    else
        ImGui::TextUnformatted(hover_text_.c_str());
}

void App::draw_point_window(PointWindow& pw)
{
    const Var& v = *pw.var;
    const float fs = ImGui::GetFontSize();
    ImGui::SetNextWindowSize(ImVec2(fs * 36, fs * 30), ImGuiCond_FirstUseEver);
    const std::string title = pw.label + "###point" + std::to_string(pw.id);
    if (!ImGui::Begin(title.c_str(), &pw.open)) {
        ImGui::End();
        return;
    }

    ImGui::TextUnformatted("Vary");
    ImGui::SameLine();
    ImGui::SetNextItemWidth(fs * 8);
    if (ImGui::BeginCombo("##sweep", pw.sweep.c_str())) {
        for (const auto& d : v.dims)
            if (ImGui::Selectable(d.c_str(), d == pw.sweep)) {
                pw.sweep = d;
                pw.dirty = true;
            }
        ImGui::EndCombo();
    }
    for (size_t i = 0; i < v.dims.size(); ++i) {
        const auto& d = v.dims[i];
        if (d == pw.sweep) continue;
        pw.dirty |= dim_slider(d, pw.index[d], int(v.shape[i]), pw.ds->coord(v.group, d));
    }

    const bool fit = pw.dirty;
    if (pw.dirty) {
        pw.dirty = false;
        pw.error.clear();
        std::vector<size_t> start, count;
        for (size_t i = 0; i < v.dims.size(); ++i) {
            if (v.dims[i] == pw.sweep) {
                start.push_back(0);
                count.push_back(v.shape[i]);
            }
            else {
                start.push_back(size_t(std::clamp(pw.index[v.dims[i]], 0, std::max(0, int(v.shape[i]) - 1))));
                count.push_back(1);
            }
        }
        try {
            const auto data = pw.ds->read(v, start, count);
            pw.ys.assign(data.begin(), data.end());
        }
        catch (const std::exception& e) {
            pw.error = e.what();
            pw.ys.clear();
        }
        const Coord* c = pw.ds->coord(v.group, pw.sweep);
        pw.xs.clear();
        for (size_t i = 0; i < pw.ys.size(); ++i)
            pw.xs.push_back(c && c->values.size() == pw.ys.size() ? c->values[i] : double(i));
    }
    if (!pw.error.empty()) ImGui::TextColored(ImVec4(0.8f, 0.1f, 0.1f, 1), "%s", pw.error.c_str());

    const Coord* c = pw.ds->coord(v.group, pw.sweep);
    draw_line_plot("##pointplot", pw.xs, pw.ys, dim_label(pw.sweep, c ? c->units : ""), dim_label(v.name, v.units),
                   c && c->is_datetime, is_y_axis_dim(pw.sweep), fit, ImVec2(-1, -1));
    ImGui::End();
}
