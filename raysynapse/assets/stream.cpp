#include "stream.hpp"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <fstream>
#include <mutex>
#include <stdexcept>
#include <system_error>

// A worker needs the opt-in build flag and real threads. Emscripten without pthreads has neither.
#if defined(RAYSYNAPSE_ASSETS_THREADS) && RAYSYNAPSE_ASSETS_THREADS &&                                               \
    (!defined(__EMSCRIPTEN__) || defined(__EMSCRIPTEN_PTHREADS__))
#define RAYSYNAPSE_STREAM_WORKER 1
#include <thread>
#else
#define RAYSYNAPSE_STREAM_WORKER 0
#endif

namespace raysynapse::assets {
Source Source::file(std::filesystem::path path) {
    if (path.empty())
        throw std::invalid_argument("Asset source path is empty");
    Source source;
    source.location = std::move(path);
    return source;
}

Source Source::memory(std::vector<std::byte> bytes) {
    return memory(std::make_shared<const std::vector<std::byte>>(std::move(bytes)));
}

Source Source::memory(std::shared_ptr<const std::vector<std::byte>> bytes) {
    if (!bytes)
        throw std::invalid_argument("Asset source bytes are missing");
    Source source;
    source.data = std::move(bytes);
    return source;
}

namespace detail {
struct StreamCore::Shared {
    struct Job {
        uint64_t ticket = 0;
        std::vector<Source> sources;
        Decode decode;
        std::atomic<bool> cancel{false};
    };
    struct Outcome {
        uint64_t ticket = 0;
        LoadStatus status = LoadStatus::failed;
        Decoded value;
        std::string error;
    };

    StreamOptions options;
    bool threaded = false;
    std::string fallback;

    // Shared with the worker under the mutex.
    std::mutex mutex;
    std::condition_variable wake;
    std::shared_ptr<Job> pending, running;
    std::optional<Outcome> done;
    uint64_t live = 0; // Ticket whose outcome may still be published. Zero after cancel.
    bool stopping = false;
#if RAYSYNAPSE_STREAM_WORKER
    std::thread worker;
#endif

    // Owning thread only.
    LoadStatus status = LoadStatus::idle;
    std::string message;
    Decoded result;
    uint64_t submitted = 0;

    // Cooperative file staging for the pending job.
    size_t stage = 0;
    std::ifstream file;
    uint64_t fileSize = 0;
    std::vector<std::byte> staged;

    void resetStaging() {
        stage = 0;
        if (file.is_open())
            file.close();
        file.clear();
        fileSize = 0;
        staged = {};
    }

    void publish(Outcome& outcome) {
        status = outcome.status;
        result = std::move(outcome.value);
        message = std::move(outcome.error);
    }
};

namespace {
using Shared = StreamCore::Shared;

std::string display(const std::filesystem::path& path) {
    const auto text = path.u8string();
    std::string result;
    result.reserve(text.size());
    for (const auto c : text)
        result.push_back(static_cast<char>(c));
    return result;
}

uint64_t sourceSize(const Source& source) {
    if (source.inMemory())
        return source.bytes().size();
    std::error_code error;
    const auto size = std::filesystem::file_size(source.path(), error);
    if (error)
        throw std::runtime_error("Cannot read asset source " + display(source.path()) + ". " +
                                 error.message());
    return size;
}

void checkSize(const Source& source, uint64_t limit) {
    require(sourceSize(source) <= limit, "Asset source exceeds the stream byte limit");
}

// Decode with cancellation visible to every read the callable makes on this thread.
Shared::Outcome run(Shared::Job& job, uint64_t limit) {
    Shared::Outcome outcome;
    outcome.ticket = job.ticket;
    try {
        const CancelScope scope(job.cancel);
        for (const auto& source : job.sources)
            checkSize(source, limit);
        CancelScope::check();
        outcome.value = job.decode(job.sources);
        require(outcome.value != nullptr, "Asset decode returned no value");
        CancelScope::check();
        outcome.status = LoadStatus::ready;
    } catch (const Cancelled& cancelled) {
        outcome.value.reset();
        outcome.status = LoadStatus::cancelled;
        outcome.error = cancelled.what();
    } catch (const std::exception& error) {
        outcome.value.reset();
        outcome.status = LoadStatus::failed;
        outcome.error = *error.what() ? error.what() : "Asset load failed";
    } catch (...) {
        outcome.value.reset();
        outcome.status = LoadStatus::failed;
        outcome.error = "Asset load failed with an unknown exception";
    }
    // Release inputs and host captures on the thread that used them.
    job.decode = nullptr;
    job.sources.clear();
    return outcome;
}

#if RAYSYNAPSE_STREAM_WORKER
void work(Shared* shared) {
    std::unique_lock lock(shared->mutex);
    for (;;) {
        shared->wake.wait(lock, [shared] { return shared->stopping || shared->pending != nullptr; });
        if (shared->stopping)
            return;
        auto job = std::exchange(shared->pending, nullptr);
        shared->running = job;
        lock.unlock();
        auto outcome = run(*job, shared->options.maxBytes);
        lock.lock();
        shared->running.reset();
        if (outcome.ticket == shared->live && !shared->stopping) {
            shared->done = std::move(outcome);
        } else {
            // Superseded. Free the decoded value without holding the lock.
            lock.unlock();
            outcome = {};
            lock.lock();
        }
    }
}
#endif
} // namespace

StreamCore::StreamCore(StreamOptions options) : state(std::make_unique<Shared>()) {
    if (options.maxBytes == 0 || options.chunkBytes == 0)
        throw std::invalid_argument("Stream byte limit and chunk size must be positive");
    if (options.schedule != Schedule::automatic && options.schedule != Schedule::worker &&
        options.schedule != Schedule::cooperative)
        throw std::invalid_argument("Unknown stream schedule");
    state->options = options;
    if (options.schedule == Schedule::cooperative)
        return;
#if RAYSYNAPSE_STREAM_WORKER
    try {
        state->worker = std::thread(work, state.get());
        state->threaded = true;
    } catch (const std::system_error& error) {
        state->fallback =
            std::string("Worker thread unavailable. Loading cooperatively in poll(). ") + error.what();
    }
#else
    state->fallback = "This build has no worker thread. Loading cooperatively in poll()";
#endif
}

StreamCore::~StreamCore() {
#if RAYSYNAPSE_STREAM_WORKER
    if (state->worker.joinable()) {
        std::shared_ptr<Shared::Job> dropped;
        {
            const std::lock_guard lock(state->mutex);
            state->stopping = true;
            state->live = 0;
            if (state->running)
                state->running->cancel.store(true, std::memory_order_release);
            dropped = std::exchange(state->pending, nullptr);
        }
        state->wake.notify_all();
        // Waits for the running decode to reach its next read or check().
        state->worker.join();
    }
#endif
}

uint64_t StreamCore::submit(std::vector<Source> sources, Decode decode) {
    if (sources.empty())
        throw std::invalid_argument("Asset stream needs at least one source");
    for (const auto& source : sources)
        if (!source.valid())
            throw std::invalid_argument("Invalid asset stream source");
    if (!decode)
        throw std::invalid_argument("Asset stream needs a decode function");
    auto& s = *state;
    auto job = std::make_shared<Shared::Job>();
    job->ticket = s.submitted + 1;
    job->sources = std::move(sources);
    job->decode = std::move(decode);

    std::shared_ptr<Shared::Job> replaced;
    std::optional<Shared::Outcome> stale;
    {
        const std::lock_guard lock(s.mutex);
        s.live = job->ticket;
        if (s.running)
            s.running->cancel.store(true, std::memory_order_release);
        replaced = std::exchange(s.pending, job);
        stale = std::exchange(s.done, std::nullopt);
    }
    s.submitted = job->ticket;
    s.status = LoadStatus::loading;
    s.message.clear();
    s.result.reset();
    if (s.threaded)
        s.wake.notify_one();
    else
        s.resetStaging();
    return s.submitted;
}

void StreamCore::cancel() {
    auto& s = *state;
    std::shared_ptr<Shared::Job> dropped;
    std::optional<Shared::Outcome> stale;
    {
        const std::lock_guard lock(s.mutex);
        s.live = 0;
        if (s.running)
            s.running->cancel.store(true, std::memory_order_release);
        dropped = std::exchange(s.pending, nullptr);
        stale = std::exchange(s.done, std::nullopt);
    }
    if (!s.threaded)
        s.resetStaging();
    s.result.reset();
    if (s.status == LoadStatus::loading || s.status == LoadStatus::ready) {
        s.status = LoadStatus::cancelled;
        s.message = Cancelled().what();
    }
}

LoadStatus StreamCore::poll() {
    auto& s = *state;
    if (s.status != LoadStatus::loading)
        return s.status;
    if (!s.threaded) {
        advance();
        return s.status;
    }
    std::optional<Shared::Outcome> outcome;
    {
        const std::lock_guard lock(s.mutex);
        outcome = std::exchange(s.done, std::nullopt);
    }
    if (outcome && outcome->ticket == s.submitted)
        s.publish(*outcome);
    return s.status;
}

// One bounded step. Read at most chunkBytes of one file, or decode once every input is in memory.
void StreamCore::advance() {
    auto& s = *state;
    const auto job = s.pending;
    if (!job) {
        s.status = LoadStatus::idle;
        return;
    }
    try {
        while (s.stage < job->sources.size()) {
            auto& source = job->sources[s.stage];
            if (source.inMemory()) {
                ++s.stage;
                continue;
            }
            if (!s.file.is_open()) {
                s.fileSize = sourceSize(source);
                require(s.fileSize <= s.options.maxBytes, "Asset source exceeds the stream byte limit");
                require(s.fileSize <= s.staged.max_size(), "Asset source exceeds addressable memory");
                s.file.open(source.path(), std::ios::binary);
                if (!s.file)
                    throw std::runtime_error("Cannot read asset source " + display(source.path()));
                s.staged.clear();
                s.staged.reserve(static_cast<size_t>(s.fileSize));
            }
            const auto have = s.staged.size();
            const auto n = static_cast<size_t>(std::min<uint64_t>(s.options.chunkBytes, s.fileSize - have));
            s.staged.resize(have + n);
            if (n) {
                s.file.read(reinterpret_cast<char*>(s.staged.data() + have), static_cast<std::streamsize>(n));
                if (!s.file)
                    throw std::runtime_error("Cannot read asset source " + display(source.path()) +
                                             ". The file changed while loading");
            }
            if (s.staged.size() == s.fileSize) {
                auto staged = Source::memory(std::exchange(s.staged, {}));
                staged.location = source.location;
                source = std::move(staged);
                s.file.close();
                s.file.clear();
                ++s.stage;
            }
            return;
        }
    } catch (const std::exception& error) {
        Shared::Outcome failed;
        failed.ticket = job->ticket;
        failed.error = *error.what() ? error.what() : "Asset load failed";
        s.pending.reset();
        s.resetStaging();
        s.publish(failed);
        return;
    }
    auto outcome = run(*job, s.options.maxBytes);
    s.pending.reset();
    s.resetStaging();
    s.publish(outcome);
}

Decoded StreamCore::take() {
    auto& s = *state;
    if (s.status == LoadStatus::idle || s.status == LoadStatus::loading)
        return {};
    s.status = LoadStatus::idle;
    return std::exchange(s.result, nullptr);
}

const std::string& StreamCore::error() const noexcept {
    return state->message;
}

uint64_t StreamCore::ticket() const noexcept {
    return state->submitted;
}

bool StreamCore::threaded() const noexcept {
    return state->threaded;
}

const std::string& StreamCore::fallback() const noexcept {
    return state->fallback;
}
} // namespace detail
} // namespace raysynapse::assets
