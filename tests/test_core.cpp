// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

// Tests of the non-GUI parts: writes a small MicroHH-like file and reads it back.

#include <netcdf.h>

#include <chrono>
#include <cmath>
#include <cstdio>
#include <stdexcept>
#include <thread>

#include "colormaps.h"
#include "dataset.h"
#include "loader.h"
#include "util.h"

static int failures = 0;
#define CHECK(c)                                                         \
    do {                                                                 \
        if (!(c)) {                                                      \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); \
            ++failures;                                                  \
        }                                                                \
    } while (0)

static void nc(int s)
{
    if (s != NC_NOERR) throw std::runtime_error(nc_strerror(s));
}

// thl(time, z, y, x) in the root group, plus a stats-like group with u(time, z).
static void write_file(const char* path)
{
    int ncid, dt, dz, dy, dx, vt, vz, vy, vx, vthl, gid, vu;
    nc(nc_create(path, NC_NETCDF4 | NC_CLOBBER, &ncid));
    nc(nc_def_dim(ncid, "time", NC_UNLIMITED, &dt));
    nc(nc_def_dim(ncid, "z", 3, &dz));
    nc(nc_def_dim(ncid, "y", 1, &dy));
    nc(nc_def_dim(ncid, "x", 4, &dx));
    nc(nc_def_var(ncid, "time", NC_FLOAT, 1, &dt, &vt));
    nc(nc_put_att_text(ncid, vt, "units", 19, "seconds since start"));
    nc(nc_def_var(ncid, "z", NC_FLOAT, 1, &dz, &vz));
    nc(nc_def_var(ncid, "y", NC_FLOAT, 1, &dy, &vy));
    nc(nc_def_var(ncid, "x", NC_FLOAT, 1, &dx, &vx));
    int dims[4] = {dt, dz, dy, dx};
    nc(nc_def_var(ncid, "thl", NC_FLOAT, 4, dims, &vthl));
    const float fill = -999.f;
    nc(nc_put_att_float(ncid, vthl, "_FillValue", NC_FLOAT, 1, &fill));
    nc(nc_def_grp(ncid, "default", &gid));
    int udims[2] = {dt, dz};
    nc(nc_def_var(gid, "u", NC_DOUBLE, 2, udims, &vu));
    nc(nc_enddef(ncid));

    const float t[2] = {0, 60}, z[3] = {10, 30, 70}, y[1] = {0}, x[4] = {5, 15, 25, 35};
    size_t s0 = 0, c2 = 2;
    nc(nc_put_vara_float(ncid, vt, &s0, &c2, t));
    nc(nc_put_var_float(ncid, vz, z));
    nc(nc_put_var_float(ncid, vy, y));
    nc(nc_put_var_float(ncid, vx, x));
    float thl[2 * 3 * 4];
    for (int i = 0; i < 24; ++i) thl[i] = float(i);
    thl[5] = fill;
    size_t st[4] = {0, 0, 0, 0}, ct[4] = {2, 3, 1, 4};
    nc(nc_put_vara_float(ncid, vthl, st, ct, thl));
    double u[6] = {1, 2, 3, 4, 5, 6};
    size_t su[2] = {0, 0}, cu[2] = {2, 3};
    nc(nc_put_vara_double(gid, vu, su, cu, u));
    nc(nc_close(ncid));
}

int main()
{
    // util
    CHECK(default_xy("z", "x") == std::make_pair(std::string("z"), std::string("x")));
    CHECK(default_xy("x", "time").second == "x");
    CHECK(default_xy("time", "zh") == std::make_pair(std::string("zh"), std::string("time")));
    CHECK(spatial_letter("yh") == "y");
    CHECK(nearest_index({0, 1, 2, 4}, 3.1) == 3);
    CHECK(nearest_index({4, 2, 1, 0}, 1.9) == 1);
    const auto e = cell_edges({0, 1, 3});
    CHECK(e.size() == 4 && e[0] == -0.5 && e[1] == 0.5 && e[2] == 2 && e[3] == 4);
    CrossFileInfo ci;
    CHECK(parse_cross_filename("/a/b/thl.xz.cross.01.nc", ci) && ci.var == "thl" && ci.plane == "xz" && ci.domain == 1);
    CHECK(!parse_cross_filename("thl.default.0000000.nc", ci));
    const auto r = resolve_domain_files({"thl.xy.cross.02.h5", "thl.xy.cross.00.h5"});
    CHECK(r[0] == "thl.xy.cross.00.h5");
    bool threw = false;
    try {
        resolve_domain_files({"thl.xy.cross.00.h5", "qt.xy.cross.01.h5"});
    }
    catch (const std::exception&) {
        threw = true;
    }
    CHECK(threw);
    double scale, epoch;
    CHECK(!parse_time_units("seconds since start", scale, epoch));
    CHECK(parse_time_units("hours since 2020-01-02 03:00:00", scale, epoch) && scale == 3600);
    CHECK(format_unix_time(epoch) == "2020-01-02 03:00:00");

    // colormaps
    Colormap cm, cmr;
    CHECK(find_colormap("viridis", cm) && find_colormap("viridis_r", cmr));
    CHECK(cm.lut[0] == cmr.lut[255]);
    CHECK(find_colormap("WhiteBlueGreenYellowRed", cm));
    CHECK(!find_colormap("nope", cm));
    float d[4] = {0, 1, NAN, 0.5f};
    uint32_t out[4];
    find_colormap("gray", cm);
    colorize(d, 2, 2, false, cm, 0, 1, 0, out);
    CHECK(out[0] == cm.lut[0] && out[1] == cm.lut[255] && out[2] == 0);

    // dataset
    const char* path = "mvpp_test.nc";
    write_file(path);
    {
        auto ds = std::make_shared<Dataset>(path);
        CHECK(ds->groups().size() == 2);
        const Var* thl = ds->var("/", "thl");
        CHECK(thl && thl->dims.size() == 4 && thl->shape[0] == 2 && thl->shape[3] == 4);
        CHECK(ds->var("/", "x") == nullptr);  // coordinate, not a data variable
        const Coord* z = ds->coord("/default", "z");  // inherited from the root group
        CHECK(z && z->values.size() == 3 && z->values[2] == 70);
        const Coord* t = ds->coord("/", "time");
        CHECK(t && !t->is_datetime && t->values[1] == 60);
        const auto slab = ds->read(*thl, {0, 0, 0, 0}, {1, 3, 1, 4});
        CHECK(slab.size() == 12 && slab[0] == 0 && std::isnan(slab[5]) && slab[11] == 11);
        const Var* u = ds->var("/default", "u");
        CHECK(u && u->group == "/default");
        CHECK(ds->read(*u, {1, 0}, {1, 3})[2] == 6);

        Loader loader(1 << 20);
        SliceKey k{ds, thl, {1, 0, 0, 0}, {1, 3, 1, 4}};
        loader.request({k});
        Slice s;
        for (int i = 0; i < 200 && !(s = loader.get(k)); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(5));
        CHECK(s && s->size() == 12 && (*s)[0] == 12);
        loader.clear();
        CHECK(!loader.get(k));
    }
    std::remove(path);

    if (failures == 0) std::printf("all tests passed\n");
    return failures == 0 ? 0 : 1;
}
