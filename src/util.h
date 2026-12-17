// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <string>
#include <utility>
#include <vector>

// ---------------------------------------------------------------- MicroHH axis conventions
// time/x/xh prefer the x-axis, z/zh the y-axis.
bool is_x_axis_dim(const std::string& d);
bool is_y_axis_dim(const std::string& d);

// Physical direction of a dim: xh/yh/zh collapse onto x/y/z.
std::string spatial_letter(const std::string& d);

// Pick (y_dim, x_dim) for a pair of dims following the conventions above.
std::pair<std::string, std::string> default_xy(const std::string& d0, const std::string& d1);

// Preferred dim to vary along a line plot: time/x/xh first, else the first dim.
std::string default_sweep_dim(const std::vector<std::string>& dims);

// "name (units)", without units for "time".
std::string dim_label(const std::string& name, const std::string& units);

// Domain edges along a dim from its coordinate: staggered (h) dims hold the
// edges already, cell-centre dims are extended by half a cell.
std::pair<double, double> dim_edges(const std::vector<double>& c, const std::string& dim);

// Cell edges (n+1) for plotting cell-centred values at coordinates c.
std::vector<double> cell_edges(const std::vector<double>& c);

// Index of the coordinate value nearest to v (c monotonic).
size_t nearest_index(const std::vector<double>& c, double v);

// ---------------------------------------------------------------- MicroHH cross files
struct CrossFileInfo {
    std::string path, var, plane, domain_str, ext;
    int domain = 0;
};

// Parse "<var>.<xy|xz|yz>.cross.<NN>.<ext>"; false if the name doesn't match.
bool parse_cross_filename(const std::string& path, CrossFileInfo& out);

// Validate several files as nested-domain crosses of one variable and sort
// them coarse to fine. A single file is returned unchanged. Throws on error.
std::vector<std::string> resolve_domain_files(const std::vector<std::string>& paths);

// ---------------------------------------------------------------- CF time
// Parse "<unit> since YYYY-MM-DD[ T]hh:mm:ss"; scale to seconds and the epoch
// as unix seconds. False for non-CF units such as "seconds since start".
bool parse_time_units(const std::string& units, double& scale, double& epoch_unix);

// "YYYY-MM-DD hh:mm:ss" for unix seconds.
std::string format_unix_time(double t);

std::string basename(const std::string& path);
std::string format_value(double v);
