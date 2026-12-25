// A computer without a layer of its own. The game posts its events.
#include "backend.hpp"

namespace engine::input::detail {
std::unique_ptr<Backend> openBackend(Devices&, const Window&) {
    return nullptr;
}
} // namespace engine::input::detail
