// SPDX-FileCopyrightText: 2026 Wageningen University & Research
// SPDX-FileContributor: Bart van Stratum
// SPDX-License-Identifier: Apache-2.0

#include "loader.h"

#include <exception>

Loader::Loader(size_t cache_bytes) : max_bytes_(cache_bytes), thread_([this] { run(); }) {}

Loader::~Loader()
{
    {
        std::lock_guard<std::mutex> lock(m_);
        stop_ = true;
    }
    cv_.notify_all();
    thread_.join();
}

Slice Loader::get(const SliceKey& key)
{
    std::lock_guard<std::mutex> lock(m_);
    auto it = cache_.find(key);
    if (it == cache_.end()) return nullptr;
    lru_.splice(lru_.begin(), lru_, it->second.second);
    return it->second.first;
}

void Loader::request(const std::vector<SliceKey>& keys)
{
    {
        std::lock_guard<std::mutex> lock(m_);
        queue_.clear();
        for (const auto& k : keys)
            if (!cache_.count(k) && !failed_.count(k)) queue_.push_back(k);
    }
    cv_.notify_all();
}

void Loader::clear()
{
    std::unique_lock<std::mutex> lock(m_);
    queue_.clear();
    idle_cv_.wait(lock, [this] { return busy_ == 0; });
    cache_.clear();
    lru_.clear();
    failed_.clear();
    bytes_ = 0;
}

std::string Loader::take_error()
{
    std::lock_guard<std::mutex> lock(m_);
    std::string e;
    e.swap(error_);
    return e;
}

void Loader::run()
{
    std::unique_lock<std::mutex> lock(m_);
    while (true) {
        cv_.wait(lock, [this] { return stop_ || !queue_.empty(); });
        if (stop_) return;
        SliceKey key = queue_.front();
        queue_.pop_front();
        if (cache_.count(key)) continue;
        ++busy_;
        lock.unlock();

        Slice slice;
        std::string err;
        try {
            slice = std::make_shared<const std::vector<float>>(key.ds->read(*key.var, key.start, key.count));
        }
        catch (const std::exception& e) {
            err = e.what();
        }

        lock.lock();
        --busy_;
        if (slice) {
            const size_t nbytes = slice->size() * sizeof(float);
            lru_.push_front(key);
            cache_[key] = {slice, lru_.begin()};
            bytes_ += nbytes;
            // Evict least recently used, but keep at least the new slice.
            while (bytes_ > max_bytes_ && lru_.size() > 1) {
                auto it = cache_.find(lru_.back());
                bytes_ -= it->second.first->size() * sizeof(float);
                cache_.erase(it);
                lru_.pop_back();
            }
        }
        else {
            failed_.insert(key);
            error_ = err;
        }
        idle_cv_.notify_all();
        if (on_loaded_) {
            lock.unlock();
            on_loaded_();
            lock.lock();
        }
    }
}
