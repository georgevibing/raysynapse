// Linked only into programs that call Mixer::mouth. Before main() it registers the speech model. In a browser it also
// embeds the module that runs it.
#include "hear.hpp"
#include "sound.hpp"

namespace raysynapse::sound {
namespace {
#ifdef __EMSCRIPTEN__
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wc++26-extensions"
constexpr unsigned char module[]{
#embed RAYSYNAPSE_SOUND_MOUTH
};
#pragma clang diagnostic pop
[[maybe_unused]] const bool here = (speaking = {true, module}, true);
#else
[[maybe_unused]] const bool here = (speaking.wanted = true);
#endif
} // namespace

std::array<float, 15> Mixer::mouth(Voice voice) {
    return lips(voice);
}
} // namespace raysynapse::sound
