// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#include "util.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <regex>
#include <set>
#include <stdexcept>

bool is_x_axis_dim(const std::string& d) { return d == "time" || d == "x" || d == "xh"; }
bool is_y_axis_dim(const std::string& d) { return d == "z" || d == "zh"; }

std::string spatial_letter(const std::string& d)
{
    if (d == "xh") return "x";
    if (d == "yh") return "y";
    if (d == "zh") return "z";
    return d;
}

std::pair<std::string, std::string> default_xy(const std::string& d0, const std::string& d1)
{
    if (is_x_axis_dim(d0)) return {d1, d0};
    if (is_x_axis_dim(d1)) return {d0, d1};
    if (is_y_axis_dim(d0)) return {d0, d1};
    if (is_y_axis_dim(d1)) return {d1, d0};
    return {d0, d1};
}

std::string default_sweep_dim(const std::vector<std::string>& dims)
{
    for (const auto& d : dims)
        if (is_x_axis_dim(d)) return d;
    return dims.empty() ? std::string() : dims[0];
}

std::string dim_label(const std::string& name, const std::string& units)
{
    if (!units.empty() && name != "time") return name + " (" + units + ")";
    return name;
}

std::pair<double, double> dim_edges(const std::vector<double>& c, const std::string& dim)
{
    if (c.empty()) return {0, 0};
    const size_t n = c.size();
    if (!dim.empty() && dim.back() == 'h') return {c[0], c[n - 1]};
    if (n < 2) return {c[0], c[0]};
    return {c[0] - (c[1] - c[0]) / 2, c[n - 1] + (c[n - 1] - c[n - 2]) / 2};
}

std::vector<double> cell_edges(const std::vector<double>& c)
{
    const size_t n = c.size();
    std::vector<double> e(n + 1);
    if (n == 0) return e;
    if (n == 1) {
        e[0] = c[0] - 0.5;
        e[1] = c[0] + 0.5;
        return e;
    }
    for (size_t i = 1; i < n; ++i) e[i] = 0.5 * (c[i - 1] + c[i]);
    e[0] = c[0] - (e[1] - c[0]);
    e[n] = c[n - 1] + (c[n - 1] - e[n - 1]);
    return e;
}

size_t nearest_index(const std::vector<double>& c, double v)
{
    if (c.size() < 2) return 0;
    const bool inc = c.back() >= c.front();
    auto it = inc ? std::lower_bound(c.begin(), c.end(), v)
                  : std::lower_bound(c.begin(), c.end(), v, [](double a, double b) { return a > b; });
    size_t i = size_t(it - c.begin());
    if (i == 0) return 0;
    if (i >= c.size()) return c.size() - 1;
    return std::abs(c[i] - v) < std::abs(c[i - 1] - v) ? i : i - 1;
}

std::string basename(const std::string& path)
{
    std::string p = path;
    while (p.size() > 1 && p.back() == '/') p.pop_back();
    const auto pos = p.find_last_of('/');
    return pos == std::string::npos ? p : p.substr(pos + 1);
}

std::string format_value(double v)
{
    char buf[32];
    std::snprintf(buf, sizeof(buf), "%.6g", v);
    return buf;
}

bool parse_cross_filename(const std::string& path, CrossFileInfo& out)
{
    static const std::regex re(R"(^(.+)\.(xy|xz|yz)\.cross\.(\d+)\.([^.]+)$)");
    std::smatch m;
    const std::string name = basename(path);
    if (!std::regex_match(name, m, re)) return false;
    out.path = path;
    out.var = m[1];
    out.plane = m[2];
    out.domain_str = m[3];
    out.domain = std::stoi(m[3]);
    out.ext = m[4];
    return true;
}

std::vector<std::string> resolve_domain_files(const std::vector<std::string>& paths)
{
    if (paths.size() <= 1) return paths;

    std::vector<CrossFileInfo> infos;
    for (const auto& p : paths) {
        CrossFileInfo info;
        if (!parse_cross_filename(p, info))
            throw std::runtime_error(
                "'" + basename(p) + "' doesn't look like a MicroHH cross-section file "
                "(<var>.<xy|xz|yz>.cross.<NN>.<ext>); multiple files can only be overlaid "
                "as nested-domain crosses of one variable.");
        infos.push_back(info);
    }
    std::set<int> domains;
    for (const auto& i : infos) {
        if (i.var != infos[0].var || i.plane != infos[0].plane || i.ext != infos[0].ext)
            throw std::runtime_error("Can't overlay '" + basename(infos[0].path) + "' and '" +
                                     basename(i.path) + "': only the domain index may differ.");
        if (!domains.insert(i.domain).second)
            throw std::runtime_error("Duplicate domain index among the files.");
    }
    std::sort(infos.begin(), infos.end(),
              [](const CrossFileInfo& a, const CrossFileInfo& b) { return a.domain < b.domain; });
    std::vector<std::string> out;
    for (const auto& i : infos) out.push_back(i.path);
    return out;
}

// Days since 1970-01-01 in the proleptic Gregorian calendar.
static long long days_from_civil(long long y, unsigned m, unsigned d)
{
    y -= m <= 2;
    const long long era = (y >= 0 ? y : y - 399) / 400;
    const unsigned yoe = unsigned(y - era * 400);
    const unsigned doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    const unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
    return era * 146097 + (long long)doe - 719468;
}

static void civil_from_days(long long z, long long& y, unsigned& m, unsigned& d)
{
    z += 719468;
    const long long era = (z >= 0 ? z : z - 146096) / 146097;
    const unsigned doe = unsigned(z - era * 146097);
    const unsigned yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    const unsigned doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    const unsigned mp = (5 * doy + 2) / 153;
    d = doy - (153 * mp + 2) / 5 + 1;
    m = mp < 10 ? mp + 3 : mp - 9;
    y = (long long)yoe + era * 400 + (m <= 2);
}

bool parse_time_units(const std::string& units, double& scale, double& epoch_unix)
{
    static const std::regex re(
        R"(^\s*(\w+)\s+since\s+(-?\d+)-(\d+)-(\d+)(?:[ T](\d+):(\d+)(?::(\d+(?:\.\d*)?))?)?.*$)");
    std::smatch m;
    if (!std::regex_match(units, m, re)) return false;
    const std::string u = m[1];
    if (u == "seconds" || u == "second" || u == "s" || u == "secs") scale = 1;
    else if (u == "minutes" || u == "minute" || u == "min" || u == "mins") scale = 60;
    else if (u == "hours" || u == "hour" || u == "h" || u == "hrs") scale = 3600;
    else if (u == "days" || u == "day" || u == "d") scale = 86400;
    else return false;
    const long long days = days_from_civil(std::stoll(m[2]), unsigned(std::stoi(m[3])), unsigned(std::stoi(m[4])));
    double secs = 0;
    if (m[5].matched) secs += std::stod(m[5]) * 3600 + std::stod(m[6]) * 60;
    if (m[7].matched) secs += std::stod(m[7]);
    epoch_unix = double(days) * 86400 + secs;
    return true;
}

std::string format_unix_time(double t)
{
    const long long s = (long long)std::floor(t);
    long long days = s / 86400, rem = s % 86400;
    if (rem < 0) {
        rem += 86400;
        --days;
    }
    long long y;
    unsigned mo, d;
    civil_from_days(days, y, mo, d);
    char buf[48];
    std::snprintf(buf, sizeof(buf), "%04lld-%02u-%02u %02lld:%02lld:%02lld", y, mo, d, rem / 3600,
                  (rem / 60) % 60, rem % 60);
    return buf;
}
