/*
 * Copyright (C) 2026 The LineageOS Project
 * Copyright (C) 2026 Edrick Sinsuan <evcsinsuan@gmail.com>
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#include "RowPool.h"

namespace diracfit {

RowPool::RowPool(int total, size_t scratch)
    : helpers_(total - 1),
      scratch_(size_t(total), std::vector<std::complex<double>>(scratch, std::complex<double>(0.0))) {
    threads_.reserve(size_t(helpers_));
    try {
        for (int i = 0; i < helpers_; ++i) threads_.emplace_back([this, i] { worker(i); });
    } catch (...) {
        shutdown();
        throw;
    }
}

RowPool::~RowPool() { shutdown(); }

int RowPool::count() const { return helpers_ + 1; }

size_t RowPool::jobs_for(size_t grain, size_t rows) const {
    const size_t grain_rows = std::max<size_t>(1, grain);
    const size_t useful = rows / grain_rows + (rows % grain_rows != 0 ? 1 : 0);
    return std::max<size_t>(1, std::min(2 * size_t(count()), useful));
}

std::vector<std::complex<double>>& RowPool::scratch(int worker) {
    return scratch_[size_t(worker)];
}

void RowPool::shutdown() {
    {
        std::lock_guard<std::mutex> held(mutex_);
        stop_ = true;
        ++generation_;
    }
    ready_.notify_all();
    for (std::thread& t : threads_)
        if (t.joinable()) t.join();
    threads_.clear();
}

void RowPool::claim(int worker) {
    for (;;) {
        void (*call)(const void*, int, size_t, size_t, size_t) = nullptr;
        const void* context = nullptr;
        size_t chunk = 0;
        size_t begin = 0;
        size_t end = 0;
        {
            std::lock_guard<std::mutex> held(mutex_);
            if (next_ >= chunks_) return;
            chunk = next_++;
            begin = chunk * rows_ / chunks_;
            end = (chunk + 1) * rows_ / chunks_;
            call = call_;
            context = context_;
            ++pending_;
        }
        try {
            call(context, worker, chunk, begin, end);
        } catch (...) {
            // The sweep has one outcome: the first failure is the one reported, and the
            // remaining chunks are not handed out.
            std::lock_guard<std::mutex> held(mutex_);
            if (!failure_) failure_ = std::current_exception();
            next_ = chunks_;
        }
        {
            std::lock_guard<std::mutex> held(mutex_);
            --pending_;
            // One waiter, one completion transition per sweep: the last chunk to land is the
            // only event that can end the sweep, so the rest notify a thread that is still
            // claiming rather than waking the caller early.
            if (pending_ == 0 && next_ >= chunks_) done_.notify_one();
        }
    }
}

void RowPool::worker(int id) {
    size_t seen = 0;
    for (;;) {
        {
            std::unique_lock<std::mutex> held(mutex_);
            ready_.wait(held, [this, seen] { return stop_ || generation_ != seen; });
            if (stop_) return;
            seen = generation_;
        }
        claim(id);
    }
}

}  // namespace diracfit
