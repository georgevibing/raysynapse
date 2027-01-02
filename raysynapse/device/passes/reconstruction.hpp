// Reconstruction scheduling for the FidelityFX SDK.
//
// Copyright (C) 2026 Advanced Micro Devices, Inc.
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files(the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and /or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions :
//
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

#pragma once
#include "../upscaling/fsr31.hpp"
#include "../upscaling/plan.hpp"
#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <span>
#include <stdexcept>

namespace raysynapse::gpu::passes::reconstruction {
namespace fsr = upscaling::fsr31;
using fsr::ExtentKind;
using fsr::Pass;
using fsr::Resource;
using upscaling::Extent;

// Logical histories alternate storage only on submission. Instability reuses
// the farthest-depth allocation after its last read. The shading views share
// one three-level image and retain their individual mip indices at binding.
struct Physical {
  Resource base;
  unsigned copy;
  bool operator==(const Physical &) const = default;
};
constexpr Physical physical(Resource name, unsigned previous) {
  if (previous > 1 || name > Resource::result)
    throw std::invalid_argument("Invalid FSR resource or history slot");
  switch (name) {
  case Resource::previousAccumulation:
  case Resource::previousLuma:
  case Resource::previousColorHistory:
  case Resource::previousLumaHistory:
    return {name, previous};
  case Resource::newAccumulation:
    return {Resource::previousAccumulation, 1 - previous};
  case Resource::currentLuma:
    return {Resource::previousLuma, 1 - previous};
  case Resource::newColorHistory:
    return {Resource::previousColorHistory, 1 - previous};
  case Resource::newLumaHistory:
    return {Resource::previousLumaHistory, 1 - previous};
  case Resource::instability:
    return {Resource::farthestDepth, 0};
  case Resource::shadingPyramid:
  case Resource::shadingMip1:
  case Resource::shadingMip2:
    return {Resource::shadingMip0, 0};
  default:
    return {name, 0};
  }
}

constexpr Extent imageSize(ExtentKind kind, Extent render, Extent output) {
  unsigned divisor;
  switch (kind) {
  case ExtentKind::render:
    return render;
  case ExtentKind::output:
    return output;
  case ExtentKind::one:
    return {1, 1};
  case ExtentKind::half:
    divisor = 2;
    break;
  case ExtentKind::quarter:
    divisor = 4;
    break;
  case ExtentKind::eighth:
    divisor = 8;
    break;
  case ExtentKind::sixtyFourth:
    divisor = 64;
    break;
  default:
    throw std::invalid_argument("FSR buffer has no texture extent");
  }
  return {std::max(1u, render.width / divisor),
          std::max(1u, render.height / divisor)};
}

// The caller owns the result. Shading mip views have a logical entry in
// the manifest but allocate only as part of their base image.
constexpr bool owned(Resource name) {
  return name > Resource::exposure && name != Resource::result &&
         physical(name, 0).base == name;
}

// Every adapter allocates in manifest order. Resolve a logical version and
// mip to its allocation once, including the two intentional aliases above.
struct Allocation {
  Physical slot;
  unsigned levels; // zero for a structured buffer
};
inline constexpr auto allocations = [] {
  constexpr auto count = [] {
    unsigned n = 0;
    for (const auto &info : fsr::resourceInfos)
      if (owned(info.resource))
        n += info.copies;
    return n;
  }();
  std::array<Allocation, count> result{};
  unsigned next = 0;
  for (const auto &info : fsr::resourceInfos) {
    if (!owned(info.resource))
      continue;
    const bool buffer = info.extent == ExtentKind::one ||
                        info.extent == ExtentKind::lockWords ||
                        info.extent == ExtentKind::renderWords;
    const auto levels = buffer ? 0u : info.resource == Resource::shadingMip0 ? 3u : 1u;
    for (unsigned copy = 0; copy != info.copies; ++copy)
      result[next++] = {{info.resource, copy}, levels};
  }
  return result;
}();

// Where the copies of each resource begin. GCC 11 takes no static constant in a constexpr function.
inline constexpr auto firstCopies = [] {
  std::array<unsigned, unsigned(Resource::result) + 1> offsets{};
  offsets.fill(unsigned(allocations.size()));
  for (unsigned i = 0; i != allocations.size(); ++i)
    if (!allocations[i].slot.copy)
      offsets[unsigned(allocations[i].slot.base)] = i;
  return offsets;
}();

constexpr unsigned index(Resource name, unsigned previous) {
  auto slot = physical(name, previous);
  const auto i = firstCopies[unsigned(slot.base)] + slot.copy;
  if (i >= allocations.size() || allocations[i].slot != slot)
    throw std::invalid_argument("Unbound FSR internal resource");
  return i;
}

constexpr bool singleMip(Resource name) {
  return name >= Resource::shadingMip0 && name <= Resource::shadingMip2;
}
constexpr unsigned mip(Resource name) {
  return singleMip(name) ? unsigned(name) - unsigned(Resource::shadingMip0) : 0;
}

struct Storage {
  fsr::Format format;
  Extent size{};
  unsigned levels = 0;
  std::uint64_t bufferBytes = 0;
};

inline Storage storage(const fsr::ResourceInfo &info, Extent render,
                       Extent output, UpscaleFormatTier tier) {
  if (!owned(info.resource) ||
      (tier != UpscaleFormatTier::narrow && tier != UpscaleFormatTier::wide))
    throw std::invalid_argument("Invalid FSR allocation or format tier");
  const auto format =
      tier == UpscaleFormatTier::narrow ? info.narrow : info.wide;
  switch (info.extent) {
  case ExtentKind::lockWords:
    return {.format = format,
            .bufferBytes =
                4 * ((std::uint64_t(output.width) * output.height + 3) / 4)};
  case ExtentKind::renderWords:
    return {.format = format,
            .bufferBytes = 4ull * render.width * render.height};
  case ExtentKind::one:
    return {.format = format, .bufferBytes = sizeof(fsr::resetFrameInfo)};
  default:
    return {.format = format,
            .size = imageSize(info.extent, render, output),
            .levels = allocations[index(info.resource, 0)].levels};
  }
}

template <class Request>
void requestStorage(Extent render, Extent output, UpscaleFormatTier tier, Request request) {
  for (const auto &info : fsr::resourceInfos) {
    if (!owned(info.resource))
      continue;
    const auto spec = storage(info, render, output, tier);
    for (unsigned copy = 0; copy != info.copies; ++copy)
      request(info, copy, spec);
  }
}

struct History {
  unsigned previous = 0;
  float age = 0;
  bool valid = false, reset = true;

  [[nodiscard]] bool clearImage(Resource name, unsigned copy) const {
    return !valid || name == Resource::lumaSummary ||
           (name == Resource::previousAccumulation && copy == previous);
  }
  void submitted(float nextAge) noexcept {
    previous ^= 1;
    age = nextAge;
    valid = true;
    reset = false;
  }
};

struct Frame {
  const fsr::Constants &constants;
  const History &history;

  // AMD cpp:848-868,1045-1065. On a cut keep previous luma and colour.
  // Frame info is reset separately, after image clears and before dispatch.
  template <class Clear, class Sentinel>
  void initialize(Clear clear, Sentinel sentinel) const {
    if (!constants.reset)
      return;
    for (unsigned i = 0; i != allocations.size(); ++i) {
      const auto &[slot, levels] = allocations[i];
      if (levels && history.clearImage(slot.base, slot.copy))
        clear(i, levels);
    }
    sentinel(index(Resource::frameInfo, history.previous));
  }
};

inline void validate(const fsr::Constants &c) {
  const auto positive = [](float x) { return x > 0 && std::isfinite(x); };
  const auto bounded = [](float x) { return std::abs(x) <= 1; };
  for (float v : c.deviceToViewDepth)
    if (!std::isfinite(v))
      throw std::invalid_argument("Invalid FSR depth constants");
  if (!c.deviceToViewDepth[1] || !c.deviceToViewDepth[2] ||
      !c.deviceToViewDepth[3])
    throw std::invalid_argument("Degenerate FSR depth transform");
  if (!std::ranges::all_of(c.jitter, bounded) ||
      !std::ranges::all_of(c.previousJitter, bounded) ||
      c.motionVectorScale != std::array<float, 2>{1, 1} ||
      c.motionVectorJitterCancellation != std::array<float, 2>{})
    throw std::invalid_argument(
        "FSR needs subpixel jitter and UV motion without jitter");
  if (!positive(c.tanHalfFov) || !positive(c.jitterPhaseCount) ||
      !positive(c.deltaPreExposure) || !positive(c.viewSpaceToMeters) ||
      !(c.deltaTime >= 0 && c.deltaTime <= 1) || c.reset > 1 ||
      c.invertedDepth > 1 || !std::isfinite(c.frameIndex) || c.frameIndex < 0 ||
      !std::isfinite(c.velocityFactor) || !std::isfinite(c.reactivenessScale) ||
      !std::isfinite(c.shadingChangeScale) ||
      !std::isfinite(c.accumulationAddedPerFrame) ||
      !std::isfinite(c.minDisocclusionAccumulation))
    throw std::invalid_argument("Invalid FSR frame constants");
}

struct Dispatch {
  Pass pass;
  Extent groups;
  [[nodiscard]] const fsr::PassInfo &program() const { return fsr::info(pass); }
};

// Construct once per allocation set. The manifest owns the program order,
// sampler and reduction requirements, read/write access and binding slots.
class Schedule {
public:
  const Extent render, output;

  Schedule(Extent source, Extent destination)
      : render(source), output(destination) {
    if (!upscaling::fsrSize(render, output))
      throw std::invalid_argument("Invalid FSR render or output size");
    mips = upscaling::reductionMipCount(render);
    for (const auto &info : fsr::passes) {
      if (info.pass == Pass::lumaGlobal && mips <= 6)
        continue;
      entries[count++] = {info.pass, groups(info)};
    }
  }

  [[nodiscard]] std::span<const Dispatch> steps() const {
    return std::span(entries).first(count);
  }
  [[nodiscard]] fsr::ReductionConstants reduction() const {
    const auto tiles = blocks(render, 64, 64);
    return {.mipCount = mips,
            .numWorkGroups = tiles.width * tiles.height,
            .renderSize = {render.width, render.height}};
  }
  void prepare(fsr::Constants &c, Extent scene, const History &history) const {
    validate(c);
    if (scene.width < render.width || scene.height < render.height ||
        scene.width > INT32_MAX || scene.height > INT32_MAX ||
        history.previous > 1)
      throw std::invalid_argument(
          "Invalid FSR scene attachment or history slot");
    const auto size = [](Extent e) {
      return std::array{std::int32_t(e.width), std::int32_t(e.height)};
    };
    c.renderSize = c.previousRenderSize = c.maxRenderSize = size(render);
    c.upscaleSize = c.previousUpscaleSize = c.maxUpscaleSize = size(output);
    c.sceneAttachmentSize = size(scene);
    c.downscaleFactor = {float(render.width) / float(output.width),
                         float(render.height) / float(output.height)};
    c.reset = history.reset || !history.valid || c.reset;
    c.frameIndex = c.reset ? 0 : history.age + 1;
    if (!history.valid)
      c.deltaPreExposure = 1;
  }

private:
  static unsigned ceilDiv(unsigned n, unsigned d) {
    return n / d + unsigned(n % d != 0);
  }
  static Extent blocks(Extent size, unsigned x, unsigned y) {
    return {ceilDiv(size.width, x), ceilDiv(size.height, y)};
  }
  [[nodiscard]] Extent groups(const fsr::PassInfo &info) const {
    switch (info.pass) {
    case Pass::clear: {
      const auto words = std::max(render.width * render.height,
                                  ceilDiv(output.width * output.height, 4));
      const auto n = ceilDiv(words, info.workgroup[0]);
      return {std::min(256u, n), ceilDiv(n, 256)};
    }
    case Pass::lumaGlobal:
      return {1, 1};
    case Pass::lumaTile:
    case Pass::shadingPyramid:
      return blocks(render, 64, 64);
    default: {
      const auto size = info.pass == Pass::accumulate ? output
                        : info.pass == Pass::shadingChange
                            ? imageSize(ExtentKind::half, render, output)
                            : render;
      return blocks(size, info.workgroup[0], info.workgroup[1]);
    }
    }
  }
  std::array<Dispatch, std::size(fsr::passes)> entries{};
  unsigned count = 0, mips = 0;
};

// Per-view recording. The encoder owns native transitions and lifetimes.
// Only an accepted ticket can publish the write parity and history age.
class Recording {
  History history;
  std::uint64_t ticket = 0;
  float nextAge = 0;
  bool encoding = false;

  // Public tickets carry one integer. Independent per-view counters would
  // accept another view's first ticket, including after destruction/reload.
  static std::uint64_t issue() {
    static std::atomic<std::uint64_t> next{1};
    auto value = next.load(std::memory_order_relaxed);
    for (;;) {
      if (value == UINT64_MAX)
        throw std::overflow_error("FSR recording tickets exhausted");
      if (next.compare_exchange_weak(value, value + 1, std::memory_order_relaxed))
        return value;
    }
  }

public:
  Recording() = default;
  Recording(const Recording &) = delete;
  Recording &operator=(const Recording &) = delete;
  [[nodiscard]] bool busy() const noexcept { return encoding || ticket; }
  [[nodiscard]] std::uint64_t pending() const noexcept { return ticket; }

  template <class Begin, class Invoke, class Finish>
  std::uint64_t encode(const Schedule &schedule, Extent scene, fsr::Constants c,
                       Begin begin, Invoke invoke, Finish finish) {
    if (busy())
      throw std::logic_error("FSR recording unavailable");
    schedule.prepare(c, scene, history);
    const auto token = issue();
    const Frame frame{c, history};
    encoding = true;
    try {
      begin(frame);
      for (const auto &step : schedule.steps())
        invoke(step, history.previous);
      finish();
    } catch (...) {
      encoding = false;
      throw;
    }
    encoding = false;
    nextAge = c.frameIndex;
    ticket = token;
    return ticket;
  }
  bool discard(std::uint64_t value) noexcept {
    if (!value || value != ticket)
      return false;
    ticket = 0;
    return true;
  }
  bool submitted(std::uint64_t value) noexcept {
    if (!discard(value))
      return false;
    history.submitted(nextAge);
    return true;
  }
  void reset() {
    if (busy())
      throw std::invalid_argument("Reset during FSR recording");
    history.reset = true;
  }
  void retire() {
    if (busy())
      throw std::logic_error("Retirement during FSR recording");
    history = {};
  }
};

} // namespace raysynapse::gpu::passes::reconstruction
