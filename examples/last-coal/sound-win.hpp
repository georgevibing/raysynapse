#pragma once

#include <filesystem>
#include <memory>

namespace coal {
struct Frame;
namespace sound {

// The window owns this switch. No decoder or audio device exists at startup.
class Playback {
public:
  Playback();
  ~Playback();
  void cycle();
  void restart() { ++generation; }
  const wchar_t *update(const Frame &, const std::filesystem::path &player,
                        bool paused);

private:
  struct Worker;
  std::unique_ptr<Worker> worker;
  enum class Mode { off, music, fire, unavailable } mode = Mode::off;
  unsigned generation = 0;
};
} // namespace sound
} // namespace coal
