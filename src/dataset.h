// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <map>
#include <memory>
#include <string>
#include <vector>

// A coordinate variable. CF time coordinates are converted to unix seconds.
struct Coord {
    std::vector<double> values;
    std::string units;
    bool is_datetime = false;
};

struct Var {
    std::string name;
    std::string group;
    int gid = -1;
    int varid = -1;
    std::vector<std::string> dims;
    std::vector<size_t> shape;
    std::string units;
    std::string long_name;
    // Decoding: values equal to fill/missing become NaN, then scale/offset.
    bool has_fill = false, has_missing = false;
    float fill = 0, missing = 0;
    double scale = 1, offset = 0;
};

struct Group {
    std::string path;  // "/" for the root group
    int gid = -1;
    std::vector<Var> vars;               // data variables, sorted by name
    std::map<std::string, Coord> coords; // coordinates visible in this group (inherited from parents)
};

// One open netCDF file (netCDF-3/4 or HDF5). All netCDF calls of all
// Dataset objects are serialized by one mutex, as netCDF-C is not thread safe.
class Dataset {
public:
    explicit Dataset(const std::string& path);
    ~Dataset();
    Dataset(const Dataset&) = delete;
    Dataset& operator=(const Dataset&) = delete;

    const std::string& path() const { return path_; }
    const std::vector<Group>& groups() const { return groups_; }
    const Group* group(const std::string& path) const;
    const Var* var(const std::string& group, const std::string& name) const;
    const Coord* coord(const std::string& group, const std::string& dim) const;

    // Read a hyperslab (start/count per dim of v) as float, NaN where missing.
    std::vector<float> read(const Var& v, const std::vector<size_t>& start,
                            const std::vector<size_t>& count) const;

private:
    void scan_group(int gid, const std::map<std::string, Coord>& inherited);

    std::string path_;
    int ncid_ = -1;
    std::vector<Group> groups_;
};

using DatasetPtr = std::shared_ptr<Dataset>;
