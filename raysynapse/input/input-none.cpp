// Platforms without a backend. The application posts events itself.
#include "backend.hpp"

namespace raysynapse::input::detail {
std::unique_ptr<Backend> openBackend(Devices&, const Window&) {
    return nullptr;
}
} // namespace raysynapse::input::detail
