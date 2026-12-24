// The speakers of a Windows computer through WASAPI, which is part of Windows. Shared mode, so other programs
// are heard too. Windows converts from 48 kHz stereo to what the device wants.
#include "output.hpp"

#include <algorithm>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <audioclient.h>
#include <mmdeviceapi.h>
#include <mmreg.h>
#include <propidl.h>

namespace engine::sound {
namespace {
template <class T>
class Com { // Releases a COM object.
    T* p = nullptr;

  public:
    Com() = default;
    Com(const Com&) = delete;
    Com& operator=(const Com&) = delete;
    ~Com() { reset(); }
    void reset() {
        if (p)
            p->Release(), p = nullptr;
    }
    T* operator->() const { return p; }
    T* get() const { return p; }
    T** out() {
        reset();
        return &p;
    }
    void** any() { return reinterpret_cast<void**>(out()); }
    explicit operator bool() const { return p; }
};

// Told by Windows, on a thread of its own, when speakers come, go or are chosen.
class Watcher final : public IMMNotificationClient {
    HANDLE changed;

  public:
    explicit Watcher(HANDLE event) : changed(event) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID id, void** out) override {
        if (id != __uuidof(IUnknown) && id != __uuidof(IMMNotificationClient)) {
            *out = nullptr;
            return E_NOINTERFACE;
        }
        *out = static_cast<IMMNotificationClient*>(this);
        return S_OK;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; } // Lives longer than its registration.
    ULONG STDMETHODCALLTYPE Release() override { return 1; }
    HRESULT STDMETHODCALLTYPE OnDefaultDeviceChanged(EDataFlow flow, ERole role, LPCWSTR) override {
        if (flow == eRender && role == eConsole)
            SetEvent(changed);
        return S_OK;
    }
    HRESULT STDMETHODCALLTYPE OnDeviceStateChanged(LPCWSTR, DWORD) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceAdded(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnDeviceRemoved(LPCWSTR) override { return S_OK; }
    HRESULT STDMETHODCALLTYPE OnPropertyValueChanged(LPCWSTR, const PROPERTYKEY) override { return S_OK; }
};

std::string nameOf(IMMDevice* device) {
    constexpr PROPERTYKEY friendly{{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
    Com<IPropertyStore> store;
    std::string out;
    if (FAILED(device->OpenPropertyStore(STGM_READ, store.out())))
        return out;
    PROPVARIANT value;
    PropVariantInit(&value);
    if (SUCCEEDED(store->GetValue(friendly, &value)) && value.vt == VT_LPWSTR && value.pwszVal) {
        char text[256];
        const int length = WideCharToMultiByte(CP_UTF8, 0, value.pwszVal, -1, text, sizeof text, nullptr, nullptr);
        if (length > 1)
            out.assign(text, std::size_t(length) - 1);
    }
    PropVariantClear(&value);
    return out;
}
std::string hex(HRESULT code) {
    constexpr char digits[] = "0123456789ABCDEF";
    std::string out = "0x";
    for (int shift = 28; shift >= 0; shift -= 4)
        out += digits[std::uint32_t(code) >> shift & 15];
    return out;
}

// Plays until the device changes or goes away, or the game ends. Returns why it could not start.
std::string onDevice(Feed& feed, IMMDeviceEnumerator* devices, HANDLE changed, HANDLE due) {
    Com<IMMDevice> device;
    if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, device.out())))
        return "No speakers or headphones are connected";
    Com<IAudioClient> client;
    WAVEFORMATEXTENSIBLE format{};
    format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    format.Format.nChannels = 2;
    format.Format.nSamplesPerSec = core::RATE;
    format.Format.wBitsPerSample = 32;
    format.Format.nBlockAlign = 8;
    format.Format.nAvgBytesPerSec = core::RATE * 8;
    format.Format.cbSize = sizeof(format) - sizeof(format.Format);
    format.Samples.wValidBitsPerSample = 32;
    format.dwChannelMask = SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    format.SubFormat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}}; // Float samples.
    constexpr DWORD convert = 0x80000000u | 0x08000000u; // AUTOCONVERTPCM and SRC_DEFAULT_QUALITY.
    HRESULT result = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.any());
    if (SUCCEEDED(result))
        result = client->Initialize(AUDCLNT_SHAREMODE_SHARED, AUDCLNT_STREAMFLAGS_EVENTCALLBACK | convert, 0, 0, &format.Format, nullptr);
    if (SUCCEEDED(result))
        result = client->SetEventHandle(due);
    UINT32 size = 0;
    if (SUCCEEDED(result))
        result = client->GetBufferSize(&size);
    Com<IAudioRenderClient> render;
    if (SUCCEEDED(result))
        result = client->GetService(__uuidof(IAudioRenderClient), render.any());
    const auto fill = [&](UINT32 frames) {
        BYTE* to = nullptr;
        const HRESULT got = render->GetBuffer(frames, &to);
        if (FAILED(got))
            return got;
        feed.pull(reinterpret_cast<float*>(to), frames);
        return render->ReleaseBuffer(frames, 0);
    };
    if (SUCCEEDED(result))
        result = fill(size);
    if (SUCCEEDED(result))
        result = client->Start();
    if (FAILED(result))
        return "Windows refused to open the speakers, code " + hex(result);
    REFERENCE_TIME engine = 0; // In 100 ns, beyond the buffer.
    client->GetStreamLatency(&engine);
    feed.latency = float(size) / float(core::RATE) + float(engine) * 1e-7f;
    feed.tell(Status::playing, {}, nameOf(device.get()));
    const HANDLE waits[]{changed, due};
    std::uint32_t rounds = 0;
    for (int stuck = 0; !feed.quit; ++rounds) {
        const DWORD woke = WaitForMultipleObjects(2, waits, FALSE, 500);
        if (woke == WAIT_OBJECT_0)
            return {};
        if (woke == WAIT_TIMEOUT) { // Some drivers stop without a word.
            if (++stuck > 2)
                break;
            continue;
        }
        stuck = 0;
        UINT32 waiting = 0;
        if (FAILED(client->GetCurrentPadding(&waiting)))
            break; // Unplugged.
        if (!waiting)
            ++feed.gaps;
        if (waiting < size && FAILED(fill(size - waiting)))
            break;
    }
    client->Stop();
    return rounds || feed.quit ? std::string() : "The speakers stopped as soon as they were opened";
}

// Without a device the mix goes on, so that sounds end and music is where it should be when one appears.
void withoutDevice(Feed& feed, HANDLE changed) {
    std::array<float, 1024> out;
    LARGE_INTEGER rate, start, now;
    QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&start);
    feed.latency = 0;
    for (std::uint64_t done = 0; !feed.quit && done < core::RATE * 2;) { // Then look for one again.
        if (WaitForSingleObject(changed, 5) == WAIT_OBJECT_0)
            return;
        QueryPerformanceCounter(&now);
        const auto due = std::uint64_t(double(now.QuadPart - start.QuadPart) / double(rate.QuadPart) * core::RATE);
        if (due > done + core::RATE)
            done = due - 512; // The computer slept.
        for (; done + 512 <= due; done += 512)
            feed.pull(out.data(), 512);
    }
}
// Asks Windows to run this thread before others, as it does for every player of sound. Without avrt.dll the
// thread asks for its own priority, so a game does not need the file to start.
class Priority {
    HMODULE library = LoadLibraryExW(L"avrt.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    HANDLE task = nullptr;

    template <class F>
    F find(const char* name) const {
        return reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(library, name)));
    }

  public:
    Priority() {
        DWORD index = 0;
        if (library)
            if (const auto set = find<HANDLE(WINAPI*)(LPCWSTR, LPDWORD)>("AvSetMmThreadCharacteristicsW"))
                task = set(L"Pro Audio", &index);
        if (!task)
            SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
    }
    Priority(const Priority&) = delete;
    Priority& operator=(const Priority&) = delete;
    ~Priority() {
        if (task)
            if (const auto revert = find<BOOL(WINAPI*)(HANDLE)>("AvRevertMmThreadCharacteristics"))
                revert(task);
        if (library)
            FreeLibrary(library);
    }
};
} // namespace

void play(Feed& feed) {
    const Priority first;
    const bool com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    const HANDLE due = CreateEventW(nullptr, FALSE, FALSE, nullptr), changed = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    feed.signal = changed;
    {
        Watcher watcher(changed);
        Com<IMMDeviceEnumerator> devices;
        const HRESULT made = CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, __uuidof(IMMDeviceEnumerator), devices.any());
        if (devices)
            devices->RegisterEndpointNotificationCallback(&watcher);
        while (!feed.quit) {
            const auto why = devices ? onDevice(feed, devices.get(), changed, due) : "Windows has no sound service, code " + hex(made);
            if (!why.empty()) {
                feed.tell(Status::silent, why);
                withoutDevice(feed, changed);
            }
        }
        if (devices)
            devices->UnregisterEndpointNotificationCallback(&watcher);
    }
    CloseHandle(due); // `changed` stays until the Mixer is gone, because wake() may still use it.
    if (com)
        CoUninitialize();
}
void wake(Feed& feed) {
    if (const HANDLE signal = feed.signal)
        SetEvent(signal);
}
void forget(Feed& feed) {
    if (const HANDLE signal = feed.signal)
        CloseHandle(signal);
}
} // namespace engine::sound
