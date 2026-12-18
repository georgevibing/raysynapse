// SPDX-License-Identifier: MIT
#include "../brazier.hpp"

#include <bit>
#include <cstdio>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

// Pipe the same interleaved layout uploaded by the player directly to Node.
int main() {
    static_assert(sizeof(coal::Vertex) == 48);
    static_assert(std::endian::native == std::endian::little);
#ifdef _WIN32
    if (_setmode(_fileno(stdout), _O_BINARY) < 0)
        return 1;
#endif
    const auto mesh = coal::brazier();
    const auto vertices = static_cast<std::uint32_t>(mesh.vertices.size());
    const auto indices = static_cast<std::uint32_t>(mesh.indices.size());
    const std::uint32_t header[] = {vertices, indices};
    if (std::fwrite(header, sizeof(header), 1, stdout) != 1 ||
        std::fwrite(mesh.vertices.data(), sizeof(coal::Vertex), vertices, stdout) != vertices ||
        std::fwrite(mesh.indices.data(), sizeof(std::uint32_t), indices, stdout) != indices)
        return 1;
    return std::fflush(stdout) == 0 ? 0 : 1;
}
