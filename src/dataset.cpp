// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#include "dataset.h"

#include <netcdf.h>

#include <algorithm>
#include <cmath>
#include <mutex>
#include <stdexcept>

#include "util.h"

namespace {

std::mutex nc_mutex;

void check(int status, const std::string& what)
{
    if (status != NC_NOERR) throw std::runtime_error(what + ": " + nc_strerror(status));
}

std::string text_att(int gid, int varid, const char* name)
{
    nc_type type;
    size_t len;
    if (nc_inq_att(gid, varid, name, &type, &len) != NC_NOERR) return {};
    if (type == NC_CHAR) {
        std::string s(len, '\0');
        if (nc_get_att_text(gid, varid, name, s.data()) != NC_NOERR) return {};
        while (!s.empty() && s.back() == '\0') s.pop_back();
        return s;
    }
    if (type == NC_STRING && len == 1) {
        char* p = nullptr;
        if (nc_get_att_string(gid, varid, name, &p) != NC_NOERR) return {};
        std::string s = p ? p : "";
        nc_free_string(1, &p);
        return s;
    }
    return {};
}

bool double_att(int gid, int varid, const char* name, double& out)
{
    nc_type type;
    size_t len;
    if (nc_inq_att(gid, varid, name, &type, &len) != NC_NOERR || len < 1) return false;
    if (type == NC_CHAR || type == NC_STRING) return false;
    std::vector<double> v(len);
    if (nc_get_att_double(gid, varid, name, v.data()) != NC_NOERR) return false;
    out = v[0];
    return true;
}

bool is_numeric(nc_type t) { return t != NC_CHAR && t != NC_STRING && t < NC_VLEN; }

}  // namespace

Dataset::Dataset(const std::string& path) : path_(path)
{
    std::lock_guard<std::mutex> lock(nc_mutex);
    // Larger chunk cache: helps compressed/chunked netCDF-4 data.
    nc_set_chunk_cache(64 * 1024 * 1024, 1009, 0.75f);
    check(nc_open(path.c_str(), NC_NOWRITE, &ncid_), "Can't open " + path);
    try {
        scan_group(ncid_, {});
    }
    catch (...) {
        nc_close(ncid_);
        throw;
    }
    std::sort(groups_.begin(), groups_.end(),
              [](const Group& a, const Group& b) { return a.path < b.path; });
}

Dataset::~Dataset()
{
    std::lock_guard<std::mutex> lock(nc_mutex);
    if (ncid_ >= 0) nc_close(ncid_);
}

void Dataset::scan_group(int gid, const std::map<std::string, Coord>& inherited)
{
    Group g;
    g.gid = gid;
    size_t len;
    check(nc_inq_grpname_full(gid, &len, nullptr), "nc_inq_grpname_full");
    g.path.resize(len);
    check(nc_inq_grpname_full(gid, &len, g.path.data()), "nc_inq_grpname_full");
    g.coords = inherited;

    int nvars;
    check(nc_inq_varids(gid, &nvars, nullptr), "nc_inq_varids");
    std::vector<int> varids(nvars);
    check(nc_inq_varids(gid, &nvars, varids.data()), "nc_inq_varids");

    for (int varid : varids) {
        char name[NC_MAX_NAME + 1];
        nc_type type;
        int ndims;
        int dimids[NC_MAX_VAR_DIMS];
        check(nc_inq_var(gid, varid, name, &type, &ndims, dimids, nullptr), "nc_inq_var");
        if (ndims < 1 || !is_numeric(type)) continue;

        Var v;
        v.name = name;
        v.group = g.path;
        v.gid = gid;
        v.varid = varid;
        for (int i = 0; i < ndims; ++i) {
            char dname[NC_MAX_NAME + 1];
            size_t dlen;
            check(nc_inq_dim(gid, dimids[i], dname, &dlen), "nc_inq_dim");
            v.dims.push_back(dname);
            v.shape.push_back(dlen);
        }
        v.units = text_att(gid, varid, "units");
        v.long_name = text_att(gid, varid, "long_name");

        double d;
        if (double_att(gid, varid, "_FillValue", d)) {
            v.has_fill = true;
            v.fill = float(d);
        }
        else if (type == NC_FLOAT || type == NC_DOUBLE) {
            v.has_fill = true;
            v.fill = type == NC_FLOAT ? NC_FILL_FLOAT : float(NC_FILL_DOUBLE);
        }
        if (double_att(gid, varid, "missing_value", d)) {
            v.has_missing = true;
            v.missing = float(d);
        }
        double_att(gid, varid, "scale_factor", v.scale);
        double_att(gid, varid, "add_offset", v.offset);

        // Coordinate variable: 1-D, named after its dimension.
        if (ndims == 1 && v.dims[0] == v.name) {
            Coord c;
            c.units = v.units;
            c.values.resize(v.shape[0]);
            if (v.shape[0] > 0)
                check(nc_get_var_double(gid, varid, c.values.data()), "Reading coordinate " + v.name);
            double scale, epoch;
            if (parse_time_units(c.units, scale, epoch)) {
                for (auto& x : c.values) x = epoch + x * scale;
                c.is_datetime = true;
            }
            g.coords[v.name] = std::move(c);
            continue;
        }
        g.vars.push_back(std::move(v));
    }
    std::sort(g.vars.begin(), g.vars.end(), [](const Var& a, const Var& b) { return a.name < b.name; });

    const auto coords = g.coords;
    groups_.push_back(std::move(g));

    int ngrps;
    check(nc_inq_grps(gid, &ngrps, nullptr), "nc_inq_grps");
    std::vector<int> gids(ngrps);
    check(nc_inq_grps(gid, &ngrps, gids.data()), "nc_inq_grps");
    for (int child : gids) scan_group(child, coords);
}

const Group* Dataset::group(const std::string& path) const
{
    for (const auto& g : groups_)
        if (g.path == path) return &g;
    return nullptr;
}

const Var* Dataset::var(const std::string& group, const std::string& name) const
{
    const Group* g = this->group(group);
    if (!g) return nullptr;
    for (const auto& v : g->vars)
        if (v.name == name) return &v;
    return nullptr;
}

const Coord* Dataset::coord(const std::string& group, const std::string& dim) const
{
    const Group* g = this->group(group);
    if (!g) return nullptr;
    auto it = g->coords.find(dim);
    return it == g->coords.end() ? nullptr : &it->second;
}

std::vector<float> Dataset::read(const Var& v, const std::vector<size_t>& start,
                                 const std::vector<size_t>& count) const
{
    size_t n = 1;
    for (size_t c : count) n *= c;
    std::vector<float> out(n);
    if (n == 0) return out;
    {
        std::lock_guard<std::mutex> lock(nc_mutex);
        check(nc_get_vara_float(v.gid, v.varid, start.data(), count.data(), out.data()),
              "Reading " + v.name);
    }
    const bool scaled = v.scale != 1 || v.offset != 0;
    for (auto& x : out) {
        if ((v.has_fill && x == v.fill) || (v.has_missing && x == v.missing))
            x = NAN;
        else if (scaled)
            x = float(x * v.scale + v.offset);
    }
    return out;
}
