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

// Runs one row sweep at a time, with the calling thread claiming chunks too.
#ifndef DIRACFIT_ROW_POOL_H
#define DIRACFIT_ROW_POOL_H

#include <algorithm>
#include <complex>
#include <condition_variable>
#include <cstddef>
#include <exception>
#include <mutex>
#include <thread>
#include <utility>
#include <vector>

namespace diracfit {

class RowPool {
  public:
    RowPool(int total, size_t scratch);
    ~RowPool();

    int count() const;
    std::vector<std::complex<double>>& scratch(int worker);

    // How many chunks to split `rows` into for this pool: at most two per worker, so a chunk
    // that finishes early can be followed by another, and no more than the work supports, so
    // the merge never costs more than the sweep. `grain` is the smallest useful chunk.
    size_t jobs_for(size_t grain, size_t rows) const;

    // A chunk's range follows from its index alone, so the split is a property of
    // the sweep and never of how many workers happen to arrive. The body sees (worker,
    // chunk, begin, end): the chunk index is what a caller indexes its partials by.
    //
    // A body that throws cancels the sweep and is rethrown here, on the caller, after every
    // worker has stopped: `body` lives in this frame, so the sweep cannot be abandoned while a
    // helper still holds a pointer to it.
    template <class F>
    void run(size_t rows, size_t chunks, F& body) {
        chunks = std::max<size_t>(1, std::min(chunks, rows));
        if (chunks == 1 || count() == 1) {
            body(0, 0, 0, rows);
            return;
        }
        {
            std::lock_guard<std::mutex> held(mutex_);
            rows_ = rows;
            chunks_ = chunks;
            next_ = 0;
            pending_ = 0;
            failure_ = nullptr;
            context_ = &body;
            call_ = [](const void* context, int worker, size_t chunk, size_t begin, size_t end) {
                (*static_cast<F*>(const_cast<void*>(context)))(worker, chunk, begin, end);
            };
            ++generation_;
        }
        ready_.notify_all();
        claim(helpers_);
        std::exception_ptr failed;
        {
            std::unique_lock<std::mutex> held(mutex_);
            done_.wait(held, [this] { return pending_ == 0 && next_ >= chunks_; });
            failed = std::exchange(failure_, nullptr);
        }
        if (failed) std::rethrow_exception(failed);
    }

  private:
    void shutdown();
    void claim(int worker);
    void worker(int id);

    std::mutex mutex_;
    std::condition_variable ready_;
    std::condition_variable done_;
    void (*call_)(const void*, int, size_t, size_t, size_t) = nullptr;
    const void* context_ = nullptr;
    size_t rows_ = 0;
    size_t chunks_ = 0;
    size_t next_ = 0;
    size_t pending_ = 0;
    size_t generation_ = 0;
    // The first chunk to fail, kept until the caller can be told: a sweep has one outcome.
    std::exception_ptr failure_;
    bool stop_ = false;
    int helpers_ = 0;
    std::vector<std::thread> threads_;
    std::vector<std::vector<std::complex<double>>> scratch_;
};

}  // namespace diracfit

#endif  // DIRACFIT_ROW_POOL_H
