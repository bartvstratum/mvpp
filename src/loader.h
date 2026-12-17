// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#pragma once

#include <condition_variable>
#include <deque>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <thread>
#include <vector>

#include "dataset.h"

struct SliceKey {
    DatasetPtr ds;
    const Var* var = nullptr;
    std::vector<size_t> start, count;

    bool operator<(const SliceKey& o) const
    {
        if (ds.get() != o.ds.get()) return ds.get() < o.ds.get();
        if (var != o.var) return var < o.var;
        if (start != o.start) return start < o.start;
        return count < o.count;
    }
    bool operator==(const SliceKey& o) const { return !(*this < o) && !(o < *this); }
};

using Slice = std::shared_ptr<const std::vector<float>>;

// Reads slices on a background thread into an LRU cache, so the UI never
// waits on disk and playback can prefetch ahead.
class Loader {
public:
    explicit Loader(size_t cache_bytes);
    ~Loader();

    // Called on the loader thread after each completed read (e.g. to wake the UI).
    void set_on_loaded(std::function<void()> f) { on_loaded_ = std::move(f); }

    // Cached slice or nullptr. Does not queue a read.
    Slice get(const SliceKey& key);

    // Replace the read queue by these keys, in order (first = most urgent).
    void request(const std::vector<SliceKey>& keys);

    // Drop the queue and the cache, e.g. before closing files.
    void clear();

    // Last read error (empty if none), cleared on read.
    std::string take_error();

private:
    void run();

    size_t max_bytes_;
    size_t bytes_ = 0;
    std::mutex m_;
    std::condition_variable cv_;
    std::deque<SliceKey> queue_;
    std::list<SliceKey> lru_;  // front = most recent
    std::map<SliceKey, std::pair<Slice, std::list<SliceKey>::iterator>> cache_;
    std::set<SliceKey> failed_;
    std::string error_;
    std::function<void()> on_loaded_;
    bool stop_ = false;
    int busy_ = 0;
    std::condition_variable idle_cv_;
    std::thread thread_;
};
