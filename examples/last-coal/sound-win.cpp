#include "sound-win.hpp"
#include "sound.hpp"

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <windows.h>
#include <wrl/client.h>
#include <xaudio2.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

namespace coal::sound {
namespace {
using Microsoft::WRL::ComPtr;
using Path = std::filesystem::path;
constexpr unsigned rate = 48000;
using Stereo = std::array<short, 2>;
using Loop = std::vector<Stereo>;

void check(HRESULT hr) {
  if (FAILED(hr))
    throw hr;
}

// Media Foundation can be absent on Windows N. Resolve it only on a sound
// request.
struct Library {
  HMODULE handle;
  explicit Library(const wchar_t *name)
      : handle(LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) {
    if (!handle)
      throw HRESULT_FROM_WIN32(GetLastError());
  }
  Library(const Library &) = delete;
  Library &operator=(const Library &) = delete;
  ~Library() { FreeLibrary(handle); }
  template <class T> T get(const char *name) const {
    auto function = GetProcAddress(handle, name);
    if (!function)
      throw HRESULT_FROM_WIN32(GetLastError());
    return std::bit_cast<T>(function);
  }
};

struct Decoder {
  Library platform{L"mfplat.dll"}, readers{L"mfreadwrite.dll"};
  decltype(&MFShutdown) shutdown =
      platform.get<decltype(&MFShutdown)>("MFShutdown");
  decltype(&MFCreateMediaType) createType =
      platform.get<decltype(&MFCreateMediaType)>("MFCreateMediaType");
  decltype(&MFCreateSourceReaderFromURL) open =
      readers.get<decltype(&MFCreateSourceReaderFromURL)>(
          "MFCreateSourceReaderFromURL");
  Decoder() {
    check(platform.get<decltype(&MFStartup)>("MFStartup")(MF_VERSION,
                                                          MFSTARTUP_LITE));
  }
  ~Decoder() { shutdown(); }

  Loop read(const Path &file, unsigned seconds) const {
    constexpr DWORD stream =
        static_cast<DWORD>(MF_SOURCE_READER_FIRST_AUDIO_STREAM);
    const size_t frames = seconds * rate;
    ComPtr<IMFSourceReader> reader;
    check(open(file.c_str(), nullptr, &reader));
    ComPtr<IMFMediaType> type;
    check(createType(&type));
    check(type->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio));
    check(type->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_PCM));
    check(reader->SetCurrentMediaType(stream, nullptr, type.Get()));
    check(reader->GetCurrentMediaType(stream, type.ReleaseAndGetAddressOf()));
    auto require = [&](REFGUID key, unsigned value) {
      UINT32 actual;
      check(type->GetUINT32(key, &actual));
      if (actual != value)
        throw E_INVALIDARG;
    };
    require(MF_MT_AUDIO_SAMPLES_PER_SECOND, rate);
    require(MF_MT_AUDIO_NUM_CHANNELS, 2);
    require(MF_MT_AUDIO_BITS_PER_SAMPLE, 16);

    Loop data;
    data.reserve(frames + 4096);
    for (;;) {
      DWORD flags;
      ComPtr<IMFSample> sample;
      check(reader->ReadSample(stream, 0, nullptr, &flags, nullptr, &sample));
      if (flags &
          (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_CURRENTMEDIATYPECHANGED))
        throw E_FAIL;
      if (sample) {
        ComPtr<IMFMediaBuffer> buffer;
        check(sample->ConvertToContiguousBuffer(&buffer));
        BYTE *bytes;
        DWORD length;
        check(buffer->Lock(&bytes, nullptr, &length));
        const auto n = length / sizeof(Stereo);
        const auto pos = data.size();
        if (!length || length % sizeof(Stereo) || pos + n > frames + 4096) {
          buffer->Unlock();
          throw E_INVALIDARG;
        }
        data.resize(pos + n);
        std::memcpy(data.data() + pos, bytes, length);
        check(buffer->Unlock());
      }
      if (flags & MF_SOURCE_READERF_ENDOFSTREAM)
        break;
      if (!sample)
        throw E_FAIL;
    }
    // These four Xing-tagged MP3s have 1,105 samples of codec delay.
    // MF on Windows 11 also decodes the 1,152-sample header frame but
    // drops its first 528 samples. Accept an already gapless decode too.
    if (data.size() != frames) {
      constexpr size_t packet = 1152, delay = 1105, header = packet - 528;
      const size_t padded =
          ((frames + delay + packet - 1) / packet) * packet + header;
      if (data.size() != padded)
        throw E_INVALIDARG;
      data.erase(data.begin(), data.begin() + header + delay);
      data.resize(frames);
    }
    return data;
  }
};

constexpr size_t chunk = rate / 100;
using Block = std::array<float, 2 * chunk>;
struct Request {
  Gains gains;
  unsigned generation;
  bool audible;
};

struct Mixer {
  std::array<Loop, 4> loops;
  std::array<size_t, 4> cursor{};
  std::array<float, 2> filtered{};
  Gains gains{};
  unsigned generation = 0;
  bool audible = false;

  void load(const Path &directory) {
    Decoder decoder;
    loops[0] = decoder.read(directory / L"fire.mp3", 32);
    loops[1] = decoder.read(directory / L"embers.mp3", 23);
    loops[2] = decoder.read(directory / L"wind.mp3", 29);
    loops[3] = decoder.read(directory / L"score.mp3", 52);
  }

  // One-pole low pass with a -3 dB corner at the requested frequency.
  static float coefficient(float hz) {
    float d = 1.f - std::cos(6.2831853f * hz / rate);
    return std::sqrt(d * (d + 2.f)) - d;
  }

  // Queue one 10 ms block at a time. A pause or restart ramps to silence
  // before freezing or rewinding. The four loops share one playback clock.
  bool render(Request request, Block &output) {
    if (generation != request.generation) {
      if (audible)
        request.audible = false;
      else {
        cursor = {};
        filtered = {};
        generation = request.generation;
      }
    }
    if (!audible && !request.audible)
      return false;
    if (!audible) {
      gains.pan = request.gains.pan;
      gains.cutoff = request.gains.cutoff;
    }
    audible = request.audible;
    auto &target = request.gains;
    const float slew = 1.f - std::exp(-.01f / .08f);
    const float music = 1.f - std::exp(-.01f / .2f);
    auto fade = [&](float from, float to, float weight) {
      return audible ? std::lerp(from, to, weight) : 0.f;
    };
    Gains end{fade(gains.fire, target.fire, slew),
              fade(gains.embers, target.embers, slew),
              fade(gains.wind, target.wind, slew),
              fade(gains.score, target.score, music),
              std::lerp(gains.pan, target.pan, slew),
              std::lerp(gains.cutoff, target.cutoff, slew)};
    const auto initial = coefficient(gains.cutoff),
               final = coefficient(end.cutoff);
    for (size_t i = 0; i < chunk; ++i) {
      float t = float(i + 1) / chunk;
      float pan = std::lerp(gains.pan, end.pan, t);
      float alpha = std::lerp(initial, final, t);
      for (size_t side = 0; side < 2; ++side) {
        auto sample = [&](size_t track, float start, float stop) {
          return loops[track][cursor[track]][side] *
                 (std::lerp(start, stop, t) / 32768.f);
        };
        float fire = sample(0, gains.fire, end.fire) +
                     sample(1, gains.embers, end.embers);
        filtered[side] += alpha * (fire - filtered[side]);
        float balance = 1.f - std::max(0.f, side == 0 ? pan : -pan);
        float stereo =
            sample(2, gains.wind, end.wind) + sample(3, gains.score, end.score);
        output[2 * i + side] =
            std::clamp(balance * filtered[side] + stereo, -1.f, 1.f);
      }
      for (size_t j = 0; j < cursor.size(); ++j)
        if (++cursor[j] == loops[j].size())
          cursor[j] = 0;
    }
    gains = end;
    return true;
  }
};

// A single interleaved stream preserves loop alignment on every speaker layout.
struct Output : IXAudio2EngineCallback {
  ComPtr<IXAudio2> engine;
  IXAudio2MasteringVoice *master = nullptr;
  IXAudio2SourceVoice *voice = nullptr;
  std::atomic<HRESULT> error{S_OK};
  std::array<Block, 4> blocks{};
  size_t index = 0;

  void STDMETHODCALLTYPE OnProcessingPassStart() override {}
  void STDMETHODCALLTYPE OnProcessingPassEnd() override {}
  void STDMETHODCALLTYPE OnCriticalError(HRESULT hr) override { error = hr; }
  void open() {
    check(XAudio2Create(&engine));
    check(engine->RegisterForCallbacks(this));
    check(engine->CreateMasteringVoice(&master));
    WAVEFORMATEX format{WAVE_FORMAT_IEEE_FLOAT, 2, rate, rate * 8, 8, 32, 0};
    check(engine->CreateSourceVoice(&voice, &format, XAUDIO2_VOICE_NOPITCH));
    check(voice->Start());
  }
  ~Output() {
    if (voice)
      voice->DestroyVoice();
    if (master)
      master->DestroyVoice();
    if (engine)
      engine->UnregisterForCallbacks(this);
  }

  unsigned queued() {
    check(error.load());
    XAUDIO2_VOICE_STATE state{};
    voice->GetState(&state, XAUDIO2_VOICE_NOSAMPLESPLAYED);
    return state.BuffersQueued;
  }
  void send(bool last) {
    XAUDIO2_BUFFER buffer{};
    buffer.pAudioData = reinterpret_cast<const BYTE *>(blocks[index].data());
    buffer.AudioBytes = sizeof(Block);
    buffer.Flags = last ? XAUDIO2_END_OF_STREAM : 0;
    check(voice->SubmitSourceBuffer(&buffer));
    index = (index + 1) % blocks.size();
  }
};
} // namespace

struct Playback::Worker {
  enum Status { loading, ready, failed };
  std::atomic<Status> status{loading};
  std::mutex mutex;
  std::condition_variable_any wake;
  Request request{};
  std::jthread thread;

  explicit Worker(Path folder)
      : thread([this, folder](std::stop_token stop) {
          const HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
          try {
            check(hr);
            run(stop, folder);
          } catch (HRESULT reason) {
            std::fprintf(stderr,
                         "Sound unavailable (0x%08lx). Check audio files and "
                         "output device, then press M.\n",
                         static_cast<unsigned long>(reason));
            status = failed;
          } catch (...) {
            status = failed;
          }
          if (SUCCEEDED(hr))
            CoUninitialize();
        }) {}

  void run(std::stop_token stop, const Path &folder) {
    Mixer mixer;
    mixer.load(folder);
    status = ready;
    while (!stop.stop_requested()) {
      {
        std::unique_lock lock(mutex);
        if (!wake.wait(lock, stop, [&] { return request.audible; }))
          break;
      }
      Output device;
      device.open();
      while (!stop.stop_requested()) {
        auto pending = device.queued();
        if (pending < device.blocks.size()) {
          Request target;
          {
            std::lock_guard lock(mutex);
            target = request;
          }
          if (mixer.render(target, device.blocks[device.index])) {
            device.send(!mixer.audible);
            continue;
          }
          if (!pending)
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(4));
      }
    }
  }

  void publish(Request target) {
    std::lock_guard lock(mutex);
    if (!request.audible && target.audible)
      wake.notify_one();
    request = target;
  }
};

Playback::Playback() = default;
Playback::~Playback() = default;

void Playback::cycle() {
  if (mode == Mode::unavailable ||
      (worker && worker->status == Worker::failed)) {
    worker.reset();
    mode = Mode::off;
  }
  mode = mode == Mode::off     ? Mode::music
         : mode == Mode::music ? Mode::fire
                               : Mode::off;
}

const wchar_t *Playback::update(const Frame &frame, const Path &player,
                                bool paused) {
  if (mode == Mode::unavailable)
    return L"Unavailable, M to retry";
  if (mode == Mode::off) {
    if (worker)
      worker->publish({{}, generation, false});
    return L"Off";
  }
  if (!worker) {
    try {
      worker = std::make_unique<Worker>(player / L"audio");
    } catch (...) {
      mode = Mode::unavailable;
      return L"Unavailable, M to retry";
    }
  }
  Gains gains = mix(frame);
  if (mode == Mode::fire)
    gains.score = 0;
  worker->publish({gains, generation, !paused});
  switch (worker->status.load()) {
  case Worker::loading:
    return L"Loading";
  case Worker::failed:
    return L"Unavailable, M to retry";
  case Worker::ready:
    if (paused)
      return mode == Mode::music ? L"Fire + music (muted)"
                                 : L"Fire only (muted)";
    return mode == Mode::music ? L"Fire + music" : L"Fire only";
  }
  return L"Off";
}
} // namespace coal::sound
