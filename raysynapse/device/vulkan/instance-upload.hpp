// SPDX-License-Identifier: MIT
#pragma once

#include <cstring>
#include <memory>
#include <semaphore>
#include <span>
#include <system_error>
#include <thread>

namespace raysynapse::gpu::vk {
// One writer per pipeline. Only the render thread starts jobs. Its flight
// fence has already retired the previous reader of the destination.
class InstanceUploads {
    struct Worker {
        std::binary_semaphore start{0}, done{0};
        std::span<const std::byte> source;
        std::byte* destination{};
        std::thread thread{[this] {
            for (;;) {
                start.acquire();
                if (!destination)
                    return;
                std::memcpy(destination, source.data(), source.size());
                done.release();
            }
        }};

        ~Worker() {
            destination = nullptr;
            start.release();
            thread.join();
        }
    };
    std::unique_ptr<Worker> worker;
    bool unavailable{};

  public:
    class Copy {
        Worker* pending{};

      public:
        Copy(InstanceUploads& pool, std::span<std::byte> destination, std::span<const std::byte> source) {
            if (source.size() < (1u << 20) || destination.size() < source.size() || pool.unavailable)
                return;
            if (!pool.worker) {
                try {
                    pool.worker = std::make_unique<Worker>();
                } catch (const std::system_error&) {
                    pool.unavailable = true;
                    return;
                } catch (const std::bad_alloc&) {
                    pool.unavailable = true;
                    return;
                }
            }
            pending = pool.worker.get();
            pending->source = source;
            pending->destination = destination.data();
            pending->start.release();
        }
        Copy(const Copy&) = delete;
        Copy& operator=(const Copy&) = delete;
        ~Copy() { finish(); }
        [[nodiscard]] bool started() const noexcept { return pending != nullptr; }
        void finish() noexcept {
            if (pending) {
                pending->done.acquire();
                pending = nullptr;
            }
        }
    };
};
} // namespace raysynapse::gpu::vk
