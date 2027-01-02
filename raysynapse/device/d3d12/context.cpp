#include "context.hpp"
#include "../no-memory.hpp"
#include "../../render/console.hpp"
#include "../../render/profile.hpp"
#include <algorithm>
#include <bit>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <format>
#include <functional>
#include <limits>
#include <mutex>
#include <stdexcept>
#include <system_error>
#include <vector>
#include <psapi.h>

namespace raysynapse::gpu::d3d12 {

// Resources are released on any thread and can outlive the context.
struct FollowedMemory {
    std::mutex mutex;
    render::detail::MemoryBook book;
    std::uint64_t failed = 0;
};

namespace {
struct Reason {
    HRESULT code;
    const char *name, *meaning;
};
constexpr Reason REASONS[]{
    {DXGI_ERROR_DEVICE_HUNG, "DXGI_ERROR_DEVICE_HUNG", "a GPU command took longer than Windows allows, or accessed memory outside its resources"},
    {DXGI_ERROR_DEVICE_REMOVED, "DXGI_ERROR_DEVICE_REMOVED", "Windows removed it, for example after a driver update or a hardware change"},
    {DXGI_ERROR_DEVICE_RESET, "DXGI_ERROR_DEVICE_RESET", "an invalid GPU command caused a reset"},
    {DXGI_ERROR_DRIVER_INTERNAL_ERROR, "DXGI_ERROR_DRIVER_INTERNAL_ERROR", "the driver failed. A newer driver may help"},
    {DXGI_ERROR_INVALID_CALL, "DXGI_ERROR_INVALID_CALL", "the application made an invalid call. Set Config::debug to find it"},
};
bool stopped(HRESULT result) {
    return result == DXGI_ERROR_DEVICE_HUNG || result == DXGI_ERROR_DEVICE_REMOVED || result == DXGI_ERROR_DEVICE_RESET ||
           result == DXGI_ERROR_DRIVER_INTERNAL_ERROR;
}
std::string utf8(const wchar_t* text) {
    std::string out(std::size_t((std::max)(0, WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr))), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), int(out.size()), nullptr, nullptr);
    while (!out.empty() && !out.back())
        out.pop_back();
    return out;
}
// Live contexts, so that a failed call can look up the reason for a device loss.
struct Living {
    std::mutex mutex;
    std::vector<const Context*> all;
};
Living& living() {
    static Living contexts;
    return contexts;
}
// DLL interception must precede the process's first native graphics call,
// including a Context that failed or has already been destroyed. Serialize
// this short bootstrap so another Context cannot begin graphics during it.
struct GraphicsStartup {
    std::mutex mutex;
    bool started = false;
};
GraphicsStartup& graphicsStartup() {
    static GraphicsStartup state;
    return state;
}
} // namespace

void check(HRESULT result, std::string_view action) {
    if (SUCCEEDED(result))
        return;
    if (stopped(result))
        if (auto about = Context::anyLost())
            throw gpu::DeviceLost(std::move(*about));
    const auto message = std::format("{} failed (HRESULT 0x{:08X})", action, static_cast<unsigned>(result));
    if (result == E_OUTOFMEMORY)
        throw NoMemory(message);
    throw std::runtime_error(message);
}

// ---- Marks ----

void PassMarks::create(ID3D12Device5& device) {
    D3D12_FEATURE_DATA_D3D12_OPTIONS3 writes{};
    D3D12_FEATURE_DATA_EXISTING_HEAPS heaps{};
    if (FAILED(device.CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS3, &writes, sizeof(writes))) ||
        !(writes.WriteBufferImmediateSupportFlags & D3D12_COMMAND_LIST_SUPPORT_FLAG_DIRECT) ||
        FAILED(device.CheckFeatureSupport(D3D12_FEATURE_EXISTING_HEAPS, &heaps, sizeof(heaps))) || !heaps.Supported)
        return;
    // Heap sizes are multiples of 64 KiB.
    constexpr UINT64 STEP = 65536, BYTES = (UINT64(SLOTS) * PASSES * 2 * sizeof(UINT) + STEP - 1) / STEP * STEP;
    memory.reset(VirtualAlloc(nullptr, SIZE_T(BYTES), MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE));
    const auto desc = bufferDesc(BYTES, D3D12_RESOURCE_FLAG_ALLOW_CROSS_ADAPTER);
    if (!memory || FAILED(device.OpenExistingHeapFromAddress(memory.get(), IID_PPV_ARGS(&heap))) ||
        FAILED(device.CreatePlacedResource(heap.Get(), 0, &desc, D3D12_RESOURCE_STATE_COPY_DEST, nullptr, IID_PPV_ARGS(&buffer)))) {
        buffer.Reset(), heap.Reset(), memory.reset();
        return;
    }
    (void)buffer->SetName(L"Pass marks");
}
void PassMarks::open() {
    recording = ready();
    if (!recording)
        return;
    auto& slot = slots[++ticket % SLOTS];
    slot.names.clear();
    slot.ticket = ticket;
}
void PassMarks::write(List& list, UINT place, D3D12_WRITEBUFFERIMMEDIATE_MODE mode) const {
    const D3D12_WRITEBUFFERIMMEDIATE_PARAMETER value{buffer->GetGPUVirtualAddress() + place * sizeof(UINT), ticket};
    list.WriteBufferImmediate(1, &value, &mode);
}
UINT PassMarks::begin(List& list, const char* title) {
    auto& slot = slots[ticket % SLOTS];
    if (!recording || slot.names.size() >= PASSES)
        return PASSES;
    const auto pass = UINT(slot.names.size());
    slot.names.push_back(title);
    write(list, (ticket % SLOTS * PASSES + pass) * 2, D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_IN);
    return pass;
}
void PassMarks::end(List& list, UINT pass) {
    if (recording && pass < PASSES)
        write(list, (ticket % SLOTS * PASSES + pass) * 2 + 1, D3D12_WRITEBUFFERIMMEDIATE_MODE_MARKER_OUT);
}
void PassMarks::tell(gpu::LostDevice& about) const {
    if (!ready())
        return;
    // The oldest submission with an unfinished pass.
    const auto read = [&](UINT place) {
        UINT value = 0;
        std::memcpy(&value, static_cast<const std::byte*>(memory.get()) + place * sizeof(UINT), sizeof(value));
        return value;
    };
    for (UINT age = (std::min)(SLOTS, ticket); age-- > 0;) {
        const UINT number = ticket - age, first = number % SLOTS * PASSES;
        const auto& slot = slots[number % SLOTS];
        gpu::LostDevice found;
        for (UINT pass = 0; pass < UINT(slot.names.size()); ++pass) {
            const bool begun = read((first + pass) * 2) == number, ended = read((first + pass) * 2 + 1) == number;
            (ended ? found.finished : begun ? found.running : found.waiting).emplace_back(slot.names[pass]);
        }
        if (found.running.empty() && found.waiting.empty() && age)
            continue;
        about.located = true;
        about.finished = std::move(found.finished), about.running = std::move(found.running), about.waiting = std::move(found.waiting);
        return;
    }
}

std::optional<gpu::LostDevice> Context::lost() const {
    const auto result = gpu ? gpu->GetDeviceRemovedReason() : S_OK;
    if (SUCCEEDED(result))
        return {};
    heardLost = true;
    gpu::LostDevice about{.adapter = name};
    const auto* const known = std::ranges::find(REASONS, result, &Reason::code);
    about.reason = known != std::end(REASONS) ? known->name : std::format("0x{:08X}", static_cast<unsigned>(result));
    about.meaning = known != std::end(REASONS) ? known->meaning : "the reported code is unknown";
    marks.tell(about);
    // The page fault record of DRED. Enabled with Config::debug.
    ComPtr<ID3D12DeviceRemovedExtendedData> data;
    D3D12_DRED_PAGE_FAULT_OUTPUT fault{};
    if (SUCCEEDED(gpu.As(&data)) && SUCCEEDED(data->GetPageFaultAllocationOutput(&fault)) && fault.PageFaultVA) {
        const auto collect = [&](const D3D12_DRED_ALLOCATION_NODE* node, const char* when) {
            for (; node && about.memory.size() < 32; node = node->pNext)
                about.memory.push_back((node->ObjectNameW ? utf8(node->ObjectNameW) : node->ObjectNameA ? node->ObjectNameA : "without a name") + std::string(when));
        };
        collect(fault.pHeadExistingAllocationNode, "");
        collect(fault.pHeadRecentFreedAllocationNode, " (released)");
        if (about.memory.empty())
            about.memory.push_back("nothing");
        about.memory.push_back(std::format("0x{:X}", fault.PageFaultVA));
    }
    return about;
}
std::optional<gpu::LostDevice> Context::anyLost() {
    const std::lock_guard guard(living().mutex);
    for (const auto* const each : living().all)
        if (auto about = each->lost())
            return about;
    return {};
}
bool Context::any() {
    const std::lock_guard guard(living().mutex);
    return !living().all.empty();
}

void Descriptors::create(ID3D12Device& device, D3D12_DESCRIPTOR_HEAP_TYPE type, UINT count, Use use) {
    D3D12_DESCRIPTOR_HEAP_DESC desc{};
    desc.Type = type;
    desc.NumDescriptors = count;
    if (type == D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV && use == Use::shaders)
        desc.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    check(device.CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap)), "Create descriptor heap");
    first = heap->GetCPUDescriptorHandleForHeapStart();
    shown = desc.Flags & D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE ? heap->GetGPUDescriptorHandleForHeapStart() : D3D12_GPU_DESCRIPTOR_HANDLE{};
    stride = device.GetDescriptorHandleIncrementSize(type);
    size = count;
}

// Command lists and upload memory of Context::ahead. An item is reused once `serial` has completed.
struct Context::Ahead {
    static constexpr UINT64 PAGE = 256ull << 10, MOST = 1ull << 20, KEPT = 4ull << 20;
    static constexpr unsigned CHANGES = 64;
    struct Batch {
        ComPtr<ID3D12CommandAllocator> allocator;
        ComPtr<List> list;
        UINT64 serial = 0;
    };
    struct Page {
        Resource buffer;
        std::byte* data = nullptr;
        UINT64 size = 0, used = 0, serial = 0;
    };
    std::optional<Batch> open;
    std::vector<Batch> batches;
    std::vector<Page> pages;
    UINT64 bytes = 0;     // Of the pending changes.
    unsigned changes = 0;

    // Keeps a few pages for reuse. Oversized pages are released as soon as they are free.
    void trim(UINT64 finished) {
        UINT64 held = 0;
        std::erase_if(pages, [&](const Page& page) {
            const bool go = page.serial <= finished && (page.size > MOST || held + page.size > KEPT);
            held += go ? 0 : page.size;
            return go;
        });
        while (batches.size() > FRAME_COUNT + 1 && batches.front().serial <= finished)
            batches.erase(batches.begin());
    }
};

Context::Context(const Choice& choice) {
    auto& graphics = graphicsStartup();
    std::unique_lock bootstrap(graphics.mutex);
    if (choice.startVendors && choice.vendorUpscaling)
        vendorOwner = choice.startVendors(*choice.vendorUpscaling, choice.prepareVendors, graphics.started);
    struct Startup {
        Context& context;
        bool ready = false;
        ~Startup() { if (!ready) context.stopVendors(); }
    } startup{*this};
    graphics.started = true;
    bootstrap.unlock();
    const bool validate = choice.validate || choice.validateShaders;
    if (validate) {
        ComPtr<ID3D12Debug> debug;
        check(D3D12GetDebugInterface(IID_PPV_ARGS(&debug)), "Enable Graphics Tools validation");
        debug->EnableDebugLayer();
        if (ComPtr<ID3D12Debug1> shaders; choice.validateShaders && SUCCEEDED(debug.As(&shaders)))
            shaders->SetEnableGPUBasedValidation(TRUE);
        if (ComPtr<ID3D12DeviceRemovedExtendedDataSettings> records; SUCCEEDED(D3D12GetDebugInterface(IID_PPV_ARGS(&records))))
            records->SetPageFaultEnablement(D3D12_DRED_ENABLEMENT_FORCED_ON);
    }
    check(CreateDXGIFactory2(validate ? DXGI_CREATE_FACTORY_DEBUG : 0U, IID_PPV_ARGS(&factory)),
          "Create DXGI factory");
    for (UINT index = 0;; ++index) {
        ComPtr<IDXGIAdapter3> candidate;
        const HRESULT result = !choice.software ? factory->EnumAdapterByGpuPreference(index, choice.preference, IID_PPV_ARGS(&candidate))
                               : index          ? DXGI_ERROR_NOT_FOUND
                                                : factory->EnumWarpAdapter(IID_PPV_ARGS(&candidate));
        if (result == DXGI_ERROR_NOT_FOUND)
            break;
        check(result, "Enumerate DXGI adapters");
        DXGI_ADAPTER_DESC1 desc{};
        check(candidate->GetDesc1(&desc), "Query adapter");
        if (!choice.software && (desc.Flags & DXGI_ADAPTER_FLAG_SOFTWARE) != 0)
            continue;
        const auto title = utf8(desc.Description);
        if (title.empty())
            throw std::runtime_error("Invalid DXGI adapter name");
        const HRESULT made = D3D12CreateDevice(candidate.Get(), D3D_FEATURE_LEVEL_12_0, IID_PPV_ARGS(&gpu));
        // D3D12 has one device per adapter in a process. Do not fall through to another adapter after a device loss.
        if (made == DXGI_ERROR_DEVICE_REMOVED || made == DXGI_ERROR_DEVICE_HUNG || made == DXGI_ERROR_DEVICE_RESET)
            throw std::runtime_error(std::format("{} has stopped, and this program still holds its lost device (0x{:08X}). Destroy every Pipeline of the lost device first",
                                                 title, static_cast<unsigned>(made)));
        if (FAILED(made)) {
            // Device creation can fail temporarily. The fallback adapter can differ in speed and in its image.
            render::writeLog(render::LogLevel::warning, "gpu",
                             std::format("{} could not create a Direct3D 12 device (0x{:08X}). Trying the next adapter.", title, static_cast<unsigned>(made)));
            continue;
        }
        D3D12_FEATURE_DATA_SHADER_MODEL shaders{D3D_SHADER_MODEL_6_5};
        if (FAILED(gpu->CheckFeatureSupport(D3D12_FEATURE_SHADER_MODEL, &shaders, sizeof(shaders))) ||
            shaders.HighestShaderModel < D3D_SHADER_MODEL_6_5) {
            gpu.Reset();
            continue;
        }
        D3D12_FEATURE_DATA_D3D12_OPTIONS5 options{};
        raytracing =
            SUCCEEDED(gpu->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS5, &options, sizeof(options))) &&
            options.RaytracingTier >= D3D12_RAYTRACING_TIER_1_1;
        D3D12_FEATURE_DATA_D3D12_OPTIONS7 newer{}; // The query succeeds only where D3D12_HEAP_FLAG_CREATE_NOT_ZEROED exists.
        notZeroed = SUCCEEDED(gpu->CheckFeatureSupport(D3D12_FEATURE_D3D12_OPTIONS7, &newer, sizeof(newer)));
        largestBuffer = std::clamp(UINT64(double(desc.DedicatedVideoMemory) * D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_B_TERM),
                                   UINT64(D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_A_TERM) << 20,
                                   UINT64(D3D12_REQ_RESOURCE_SIZE_IN_MEGABYTES_EXPRESSION_C_TERM) << 20);
        reserved = UINT64(choice.reservedMiB) << 20;
        adapter = std::move(candidate);
        name = title;
        break;
    }
    if (!adapter)
        throw std::runtime_error(choice.software ? "The Windows software adapter does not support Shader Model 6.5. Use a newer version of Windows"
                                                 : "A hardware Direct3D 12 adapter with Shader Model 6.5 is required");
    if (validate) {
        check(gpu.As(&info), "Query D3D12 validation messages");
        if (IsDebuggerPresent()) {
            (void)info->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_CORRUPTION, TRUE);
            (void)info->SetBreakOnSeverity(D3D12_MESSAGE_SEVERITY_ERROR, TRUE);
        }
    }
    if (choice.follow)
        followed = std::make_shared<FollowedMemory>();
    if (choice.mark || validate)
        marks.create(*gpu.Get());
    BOOL canTear = FALSE;
    tearing = SUCCEEDED(factory->CheckFeatureSupport(DXGI_FEATURE_PRESENT_ALLOW_TEARING, &canTear,
                                                     sizeof(canTear))) &&
              canTear;
    D3D12_COMMAND_QUEUE_DESC desc{};
    desc.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    // WARP compiles a shader at its first draw, which can exceed the GPU timeout. Hardware adapters keep the timeout.
    software = choice.software;
    if (software)
        desc.Flags = D3D12_COMMAND_QUEUE_FLAG_DISABLE_GPU_TIMEOUT;
    check(gpu->CreateCommandQueue(&desc, IID_PPV_ARGS(&queue)), "Create graphics queue");
    check(queue->GetTimestampFrequency(&frequency), "Query GPU timestamp frequency");
    check(gpu->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)), "Create fence");
    event.reset(CreateEventW(nullptr, FALSE, FALSE, nullptr));
    if (!event)
        throw std::system_error(static_cast<int>(GetLastError()), std::system_category(), "Fence event");
    if (vendorOwner) vendorOwner->bind(*gpu.Get());
    const std::lock_guard guard(living().mutex);
    living().all.push_back(this);
    startup.ready = true;
}

Context::~Context() {
    {
        const std::lock_guard guard(living().mutex);
        std::erase(living().all, this);
    }
    try {
        if (FAILED(gpu->GetDeviceRemovedReason()))
            (void)messages(); // The fence of a removed device is unusable, and the loss has already been reported.
        else
            wait(submitted), diagnostics();
        for (const auto& [text, times] : heard)
            if (times > 1)
                render::writeLog(render::LogLevel::info, "gpu", std::format("{} times: {}", times, text));
    } catch (const std::exception& e) {
        render::writeLog(render::LogLevel::error, "gpu", e.what());
    }
    stopVendors();
    // Releasing the queue waits for its work, which WARP continues after a device removal. Release it before the
    // resources that its commands use: the marks and the copies of scene edits.
    queue.Reset();
}

void Context::stopVendors() noexcept {
    if (!vendorOwner || vendorsStopped) return;
    vendorsStopped = true;
    try {
        // A validation message can throw after a successful wait. It must not
        // turn known GPU completion into an unnecessary runtime quarantine.
        if (gpu && queue && fence && SUCCEEDED(gpu->GetDeviceRemovedReason())) wait(send(nullptr));
    } catch (...) {
        if (gpu && SUCCEEDED(gpu->GetDeviceRemovedReason())) {
            // Completion is uncertain: retain programs/features rather than
            // shutting them down while their commands might still execute.
            (void)vendorOwner.release();
            return;
        }
    }
    vendorOwner->stop();
}

UINT64 Context::submit(List& list) {
    check(list.Close(), "Close command list");
    return send(&list);
}

UINT64 Context::send(List* list) {
    if (!queue)
        wait(0); // The queue was released after a device loss. This throws the reason.
    std::array<ID3D12CommandList*, 2> lists{};
    UINT count = 0;
    const bool waiting = copies && copies->open;
    if (waiting) {
        check(copies->open->list->Close(), "Close the copies of scene edits");
        lists[count++] = copies->open->list.Get();
    }
    if (list)
        lists[count++] = list;
    if (count)
        queue->ExecuteCommandLists(count, lists.data());
    check(queue->Signal(fence.Get(), submitted + 1), "Signal graphics queue");
    ++submitted;
    if (waiting) {
        copies->open->serial = submitted;
        copies->batches.push_back(std::move(*copies->open)); // ahead() reserved the capacity.
        copies->open.reset();
    }
    if (copies) {
        copies->bytes = copies->changes = 0;
        copies->trim(done());
    }
    return submitted;
}

List& Context::ahead() {
    if (!copies)
        copies = std::make_unique<Ahead>();
    auto& held = *copies;
    if (held.open)
        return *held.open->list.Get();
    wait(0); // Checks the device without waiting.
    held.batches.reserve(held.batches.size() + 1);
    Ahead::Batch next;
    const auto done = std::ranges::find_if(held.batches, [&](const auto& batch) { return finished(batch.serial); });
    if (done != held.batches.end()) {
        next = std::move(*done);
        held.batches.erase(done);
        check(next.allocator->Reset(), "Reset the allocator of scene edits");
        check(next.list->Reset(next.allocator.Get(), nullptr), "Reset the copies of scene edits");
    } else {
        next.allocator = allocator();
        next.list = commandList(*next.allocator.Get());
    }
    return *held.open.emplace(std::move(next)).list.Get();
}

Context::Staged Context::stage(UINT64 bytes) {
    if (!copies)
        copies = std::make_unique<Ahead>();
    const auto over = done();
    const auto take = [&](Ahead::Page& page) {
        const auto offset = page.used;
        page.used += (bytes + 15) & ~15ull;
        page.serial = submitted + 1;
        return Staged{page.buffer.Get(), offset, page.data + offset};
    };
    for (auto& page : copies->pages) {
        if (page.serial <= over)
            page.used = 0;
        if (page.used <= page.size && page.size - page.used >= bytes)
            return take(page);
    }
    Ahead::Page page;
    page.size = bytes > Ahead::MOST ? bytes : std::max(Ahead::PAGE, std::bit_ceil(bytes));
    page.buffer = buffer(page.size, D3D12_RESOURCE_STATE_GENERIC_READ, D3D12_HEAP_TYPE_UPLOAD, L"Scene edits");
    const D3D12_RANGE nothing{};
    void* data = nullptr;
    check(page.buffer->Map(0, &nothing, &data), "Map the memory of scene edits");
    page.data = static_cast<std::byte*>(data);
    return take(copies->pages.emplace_back(std::move(page)));
}

void Context::changed(UINT64 bytes) {
    if (!copies)
        copies = std::make_unique<Ahead>();
    copies->bytes += bytes;
    if (++copies->changes >= Ahead::CHANGES || copies->bytes > Ahead::MOST)
        (void)send(nullptr);
}

UINT64 Context::flush() {
    return copies && copies->open ? send(nullptr) : submitted;
}

void Context::forget() noexcept {
    // The failed change released resources that the list references, so the list cannot be closed.
    if (copies)
        copies->open.reset();
}

void Context::wait(UINT64 serial) {
    if (fence->GetCompletedValue() < serial) {
        const render::Zone zone("Wait for the graphics card", render::ZoneKind::wait);
        check(fence->SetEventOnCompletion(serial, event.get()), "Set graphics queue event");
        const auto result = WaitForSingleObject(event.get(), INFINITE);
        if (result != WAIT_OBJECT_0)
            throw std::runtime_error("GPU fence wait failed");
    }
    if (fence->GetCompletedValue() == std::numeric_limits<UINT64>::max()) {
        (void)messages();
        if (auto about = lost())
            throw gpu::DeviceLost(std::move(*about));
        throw std::runtime_error("The graphics device was lost, and the driver gave no reason");
    }
}

void Context::drain() {
    wait(send(nullptr));
    diagnostics();
}

void Context::end() {
    try {
        drain();
    } catch (const gpu::DeviceLost&) {
        if (!vendorOwner) // The vendor session still needs the queue.
            queue.Reset();
        throw;
    }
}

void Context::diagnostics() {
    if (const auto error = messages(); !error.empty())
        throw std::runtime_error("D3D12 validation error: " + error);
}
std::string Context::messages() {
    std::string error;
    if (!info)
        return error;
    const auto count = info->GetNumStoredMessagesAllowedByRetrievalFilter();
    for (UINT64 i = 0; i < count; ++i) {
        SIZE_T size = 0;
        check(info->GetMessage(i, nullptr, &size), "Query validation length");
        std::vector<std::byte> bytes(size);
        auto* msg = reinterpret_cast<D3D12_MESSAGE*>(bytes.data());
        check(info->GetMessage(i, msg, &size), "Query validation");
        const bool bad = msg->Severity <= D3D12_MESSAGE_SEVERITY_ERROR;
        auto text = std::format("D3D12 [{}] {}", static_cast<unsigned>(msg->ID), msg->pDescription);
        if (bad && error.empty())
            error = text;
        // Messages can repeat every frame. Log the first one and report the count at the end.
        if (const auto known = heard.find(text); known != heard.end()) {
            ++known->second;
            continue;
        }
        render::writeLog(bad                                                    ? render::LogLevel::error
                         : msg->Severity == D3D12_MESSAGE_SEVERITY_WARNING ? render::LogLevel::warning
                                                                           : render::LogLevel::detail,
                         "gpu", text);
        if (heard.size() < 1000)
            heard.emplace(std::move(text), 1u);
    }
    info->ClearStoredMessages();
    return error;
}

UINT64 Context::allocated() const {
    DXGI_QUERY_VIDEO_MEMORY_INFO usage{};
    // Some adapters do not expose memory budgets. Profiling is optional.
    return SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &usage))
               ? usage.CurrentUsage
               : 0;
}

std::optional<Context::LocalMemory> Context::localMemory() const noexcept {
    DXGI_QUERY_VIDEO_MEMORY_INFO usage{};
    if (FAILED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &usage)) || !usage.Budget)
        return std::nullopt;
    return LocalMemory{usage.Budget, usage.CurrentUsage + reserved};
}

Resource Context::create(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap,
                         std::wstring_view label, const D3D12_CLEAR_VALUE* clear, NewMemory holds) const {
    auto result = tryCreate(desc, state, heap, label, clear, holds);
    if (!result)
        throw NoMemory("The GPU has no memory left for: " + utf8(std::wstring(label).c_str()));
    return result;
}

Resource Context::tryCreate(const D3D12_RESOURCE_DESC& desc, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap,
                            std::wstring_view label, const D3D12_CLEAR_VALUE* clear, NewMemory holds) const {
    Resource result;
    D3D12_HEAP_PROPERTIES props{};
    props.Type = heap;
    props.CreationNodeMask = props.VisibleNodeMask = 1;
    const auto flags = notZeroed && holds == NewMemory::unknown ? D3D12_HEAP_FLAG_CREATE_NOT_ZEROED : D3D12_HEAP_FLAG_NONE;
    const auto made = gpu->CreateCommittedResource(&props, flags, &desc, state, clear, IID_PPV_ARGS(&result));
    if (FAILED(made) && followed) {
        const std::lock_guard guard(followed->mutex);
        ++followed->failed;
    }
    if (made == E_OUTOFMEMORY)
        return {};
    check(made, "Create GPU resource");
    const std::wstring title(label);
    check(result->SetName(title.c_str()), "Label GPU resource");
    if (followed)
        follow(*result.Get(), utf8(title.c_str()), heap != D3D12_HEAP_TYPE_DEFAULT ? render::MemoryKind::transfer
                                                   : desc.Dimension == D3D12_RESOURCE_DIMENSION_BUFFER ? render::MemoryKind::buffer
                                                                                                       : render::MemoryKind::texture,
               gpu->GetResourceAllocationInfo(0, 1, &desc).SizeInBytes,
               heap == D3D12_HEAP_TYPE_UPLOAD ? render::MemoryHeap::upload :
               heap == D3D12_HEAP_TYPE_READBACK ? render::MemoryHeap::readback :
               heap == D3D12_HEAP_TYPE_DEFAULT ? render::MemoryHeap::device : render::MemoryHeap::unknown);
    return result;
}

// ---- Memory report ----

namespace {
// Private data whose release marks the destruction of its object.
class Leaving final : public IUnknown {
  public:
    Leaving(std::shared_ptr<FollowedMemory> owner, std::size_t place, UINT64 bytes) : owner(std::move(owner)), place(place), bytes(bytes) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (!out)
            return E_POINTER;
        *out = id == __uuidof(IUnknown) ? this : nullptr;
        if (!*out)
            return E_NOINTERFACE;
        AddRef();
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ULONG(InterlockedIncrement(&references)); }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto left = InterlockedDecrement(&references);
        if (!left)
            delete this;
        return ULONG(left);
    }

  private:
    ~Leaving() {
        const std::lock_guard guard(owner->mutex);
        owner->book.remove(place, bytes);
    }
    std::shared_ptr<FollowedMemory> owner;
    std::size_t place;
    UINT64 bytes;
    LONG references = 1;
};
constexpr GUID LEAVING{0x6f1c7a52, 0x3b0e, 0x4c55, {0x9a, 0x1d, 0x58, 0x27, 0x4e, 0xd3, 0x60, 0xb4}};
} // namespace

void Context::follow(ID3D12Object& object, std::string label, render::MemoryKind kind, UINT64 bytes, render::MemoryHeap heap) const {
    if (!followed)
        return;
    std::size_t place = 0;
    {
        const std::lock_guard guard(followed->mutex);
        place = followed->book.add(label.empty() ? "Without a name" : label, kind, bytes, heap);
    }
    ComPtr<IUnknown> leaving;
    try {
        leaving.Attach(new Leaving(followed, place, bytes));
    } catch (...) {
        const std::lock_guard guard(followed->mutex);
        followed->book.remove(place, bytes);
        throw;
    }
    (void)object.SetPrivateDataInterface(LEAVING, leaving.Get()); // On failure the entry is removed immediately.
}
render::MemoryReport Context::memory() const {
    render::MemoryReport report;
    if (followed) {
        const std::lock_guard guard(followed->mutex);
        followed->book.write(report);
        report.failedResourceAllocations = followed->failed;
    }
    if (report.tracked && vendorOwner) vendorOwner->memory(report);
    DXGI_QUERY_VIDEO_MEMORY_INFO usage{};
    if (SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_LOCAL, &usage)) && usage.Budget)
        report.used = usage.CurrentUsage, report.budget = usage.Budget;
    if (followed && SUCCEEDED(adapter->QueryVideoMemoryInfo(0, DXGI_MEMORY_SEGMENT_GROUP_NON_LOCAL, &usage))) {
        report.nonLocalUsed = usage.CurrentUsage;
        if (usage.Budget) report.nonLocalBudget = usage.Budget;
    }
    // Older SDKs omit PROCESS_MEMORY_COUNTERS_EX2. Some systems accept its
    // length but only fill the EX prefix. Preserve "unavailable" in that case.
    struct Counters {
        PROCESS_MEMORY_COUNTERS_EX base{};
        SIZE_T privateSet = std::numeric_limits<SIZE_T>::max();
        ULONG64 shared = std::numeric_limits<ULONG64>::max();
    } process;
    const auto sample = [&](DWORD size) {
        process.base.cb = size;
        return K32GetProcessMemoryInfo(GetCurrentProcess(), reinterpret_cast<PROCESS_MEMORY_COUNTERS*>(&process), size);
    };
    const bool extended = followed && sample(sizeof(process));
    if (extended || sample(sizeof(process.base))) {
        report.program = process.base.PrivateUsage;
        report.peakCommit = process.base.PeakPagefileUsage;
        report.workingSet = process.base.WorkingSetSize;
        report.peakWorkingSet = process.base.PeakWorkingSetSize;
        if (extended && process.privateSet != std::numeric_limits<SIZE_T>::max()) report.privateWorkingSet = process.privateSet;
        if (extended && process.shared != std::numeric_limits<ULONG64>::max()) report.sharedCommit = process.shared;
    }
    HEAP_SUMMARY summary{};
    summary.cb = sizeof(summary);
    if (followed && HeapSummary(GetProcessHeap(), 0, &summary)) {
        report.heapAllocated = summary.cbAllocated;
        report.heapCommitted = summary.cbCommitted;
        report.heapReserved = summary.cbReserved;
    }
    return report;
}

D3D12_RESOURCE_DESC bufferDesc(UINT64 bytes, D3D12_RESOURCE_FLAGS flags) {
    if (bytes == 0)
        throw std::invalid_argument("Empty GPU buffer");
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    desc.Width = bytes;
    desc.Height = desc.DepthOrArraySize = desc.MipLevels = 1;
    desc.SampleDesc.Count = 1;
    desc.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    desc.Flags = flags;
    return desc;
}

Resource Context::buffer(UINT64 bytes, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap,
                         std::wstring_view label, D3D12_RESOURCE_FLAGS flags) const {
    return create(bufferDesc(bytes + reach(heap), flags), state, heap, label);
}

Resource Context::tryBuffer(UINT64 bytes, D3D12_RESOURCE_STATES state, D3D12_HEAP_TYPE heap,
                            std::wstring_view label, D3D12_RESOURCE_FLAGS flags) const {
    return tryCreate(bufferDesc(bytes + reach(heap), flags), state, heap, label);
}

ComPtr<ID3D12CommandAllocator> Context::allocator() const {
    ComPtr<ID3D12CommandAllocator> result;
    check(gpu->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&result)),
          "Create command allocator");
    return result;
}

ComPtr<List> Context::commandList(ID3D12CommandAllocator& owner) const {
    ComPtr<List> result;
    check(gpu->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, &owner, nullptr, IID_PPV_ARGS(&result)),
          "Create graphics command list");
    return result;
}

D3D12_RESOURCE_DESC imageDesc(UINT width, UINT height, DXGI_FORMAT format, D3D12_RESOURCE_FLAGS flags,
                              UINT16 levels, UINT16 layers) {
    D3D12_RESOURCE_DESC desc{};
    desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    desc.Format = format;
    desc.Width = width;
    desc.Height = height;
    desc.DepthOrArraySize = layers;
    desc.MipLevels = levels;
    desc.SampleDesc.Count = 1;
    desc.Flags = flags;
    return desc;
}

void transition(List& list, ID3D12Resource& resource, D3D12_RESOURCE_STATES before,
                D3D12_RESOURCE_STATES after) {
    if (before == after)
        return;
    D3D12_RESOURCE_BARRIER barrier{};
    barrier.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    barrier.Transition = {&resource, D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES, before, after};
    list.ResourceBarrier(1, &barrier);
}

Mapping::Mapping(ID3D12Resource& buffer, D3D12_RANGE read) : owner(buffer), readOnly(read.End > 0) {
    check(owner.Map(0, &read, &address), "Map graphics buffer");
}

Mapping::~Mapping() {
    constexpr D3D12_RANGE empty{};
    owner.Unmap(0, readOnly ? &empty : nullptr);
}

} // namespace raysynapse::gpu::d3d12
