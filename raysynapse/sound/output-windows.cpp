// WASAPI output in shared mode. The mix has the speaker layout that is set up in Windows: stereo, 5.1 or 7.1. Windows
// converts any other.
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

namespace raysynapse::sound {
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

// Device notifications. Windows calls them on a thread of its own.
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
    ULONG STDMETHODCALLTYPE AddRef() override { return 1; } // Outlives its registration, so it is not counted.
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

std::string nameOf(IMMDevice* device, bool& headphones) {
    constexpr PROPERTYKEY friendly{{0xa45c254e, 0xdf1c, 0x4efd, {0x80, 0x20, 0x67, 0xd1, 0x46, 0xa8, 0x50, 0xe0}}, 14};
    constexpr PROPERTYKEY form{{0x1da5d803, 0xd492, 0x4edd, {0x8c, 0x23, 0xe0, 0xc0, 0xff, 0xee, 0x7f, 0x0e}}, 0};
    Com<IPropertyStore> store;
    std::string out;
    headphones = false;
    if (FAILED(device->OpenPropertyStore(STGM_READ, store.out())))
        return out;
    PROPVARIANT kind;
    PropVariantInit(&kind);
    if (SUCCEEDED(store->GetValue(form, &kind)) && kind.vt == VT_UI4)
        headphones = kind.ulVal == 3 || kind.ulVal == 5; // Headphones or a headset.
    PropVariantClear(&kind);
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

// The speaker layout that is set up in Windows, or stereo.
unsigned speakersOf(IAudioClient* client) {
    WAVEFORMATEX* format = nullptr;
    unsigned channels = 2;
    if (SUCCEEDED(client->GetMixFormat(&format)) && format) {
        if (format->wFormatTag == WAVE_FORMAT_EXTENSIBLE && format->cbSize >= sizeof(WAVEFORMATEXTENSIBLE) - sizeof(WAVEFORMATEX)) {
            const auto mask = reinterpret_cast<const WAVEFORMATEXTENSIBLE*>(format)->dwChannelMask;
            if (format->nChannels == 6 && (mask == 0x3F || mask == 0x60F)) // The surround pair at the back or at the side.
                channels = 6;
            else if (format->nChannels == 8 && mask == 0x63F)
                channels = 8;
        }
        CoTaskMemFree(format);
    }
    return channels;
}

// Plays until the device changes or is removed, or feed.quit is set. Returns the error when it could not start.
std::string onDevice(Feed& feed, IMMDeviceEnumerator* devices, HANDLE changed, HANDLE due) {
    Com<IMMDevice> device;
    if (FAILED(devices->GetDefaultAudioEndpoint(eRender, eConsole, device.out())))
        return "No speakers or headphones are connected";
    Com<IAudioClient> client;
    HRESULT result = device->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr, client.any());
    const unsigned channels = SUCCEEDED(result) ? speakersOf(client.get()) : 2;
    WAVEFORMATEXTENSIBLE format{};
    format.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    format.Format.nChannels = WORD(channels);
    format.Format.nSamplesPerSec = core::RATE;
    format.Format.wBitsPerSample = 32;
    format.Format.nBlockAlign = WORD(channels * 4);
    format.Format.nAvgBytesPerSec = core::RATE * channels * 4;
    format.Format.cbSize = sizeof(format) - sizeof(format.Format);
    format.Samples.wValidBitsPerSample = 32;
    format.dwChannelMask = channels == 8 ? 0x63F : channels == 6 ? 0x3F : SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT;
    format.SubFormat = {0x00000003, 0x0000, 0x0010, {0x80, 0x00, 0x00, 0xaa, 0x00, 0x38, 0x9b, 0x71}}; // Float samples.
    constexpr DWORD convert = 0x80000000u | 0x08000000u; // AUTOCONVERTPCM and SRC_DEFAULT_QUALITY.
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
        feed.pull(reinterpret_cast<float*>(to), frames, channels);
        return render->ReleaseBuffer(frames, 0);
    };
    if (SUCCEEDED(result))
        result = fill(size);
    if (SUCCEEDED(result))
        result = client->Start();
    if (FAILED(result))
        return "Windows could not open the audio device, code " + hex(result);
    REFERENCE_TIME engine = 0; // Latency beyond the buffer, in 100 ns.
    client->GetStreamLatency(&engine);
    feed.latency = float(size) / float(core::RATE) + float(engine) * 1e-7f;
    bool headphones = false;
    auto name = nameOf(device.get(), headphones);
    // With spatial sound Windows reports headphones with more than two speakers and does the virtualization itself.
    feed.tell(Status::playing, {}, std::move(name), channels, headphones && channels == 2);
    const HANDLE waits[]{changed, due};
    std::uint32_t rounds = 0;
    for (int stuck = 0; !feed.quit; ++rounds) {
        const DWORD woke = WaitForMultipleObjects(2, waits, FALSE, 500);
        if (woke == WAIT_OBJECT_0)
            return {};
        if (woke == WAIT_TIMEOUT) { // Some drivers stop without an error.
            if (++stuck > 2)
                break;
            continue;
        }
        stuck = 0;
        UINT32 waiting = 0;
        if (FAILED(client->GetCurrentPadding(&waiting)))
            break; // The device was removed.
        if (!waiting)
            ++feed.gaps;
        if (waiting < size && FAILED(fill(size - waiting)))
            break;
    }
    client->Stop();
    return rounds || feed.quit ? std::string() : "The audio device stopped immediately after it was opened";
}

// Mixes in silence without a device, so that sounds end and music advances as usual.
void withoutDevice(Feed& feed, HANDLE changed) {
    std::array<float, 1024> out;
    LARGE_INTEGER rate, start, now;
    QueryPerformanceFrequency(&rate);
    QueryPerformanceCounter(&start);
    feed.latency = 0;
    for (std::uint64_t done = 0; !feed.quit && done < core::RATE * 2;) { // Two seconds, then look for a device again.
        if (WaitForSingleObject(changed, 5) == WAIT_OBJECT_0)
            return;
        QueryPerformanceCounter(&now);
        const auto due = std::uint64_t(double(now.QuadPart - start.QuadPart) / double(rate.QuadPart) * core::RATE);
        if (due > done + core::RATE)
            done = due - 512; // The system was suspended.
        for (; done + 512 <= due; done += 512)
            feed.pull(out.data(), 512);
    }
}
// Raises the thread to the "Pro Audio" class of the multimedia scheduler. avrt.dll is loaded at run time. Without it
// the thread sets its own priority.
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
            const auto why = devices ? onDevice(feed, devices.get(), changed, due) : "The Windows audio service is not available, code " + hex(made);
            if (!why.empty()) {
                feed.tell(Status::silent, why);
                withoutDevice(feed, changed);
            }
        }
        if (devices)
            devices->UnregisterEndpointNotificationCallback(&watcher);
    }
    CloseHandle(due); // `changed` stays open until the Mixer is destroyed, because wake() may still use it.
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
} // namespace raysynapse::sound
