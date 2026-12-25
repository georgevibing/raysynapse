#pragma once

// The detail of a model that a game leaves on the disk and reads while it plays. Link engine::assets-stream.
//
//   auto town = stage.load(bytesOfTownPack, "town", engine::assets::openPages("models/town.pages"));
//
// Import the model with --stream. That writes town.pages beside town.pack.

#include "../render/clusters.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>

namespace engine::assets {
// Natively a file, read on a thread of its own where the build has threads. Throws std::runtime_error when there is
// none or when it is something else. In a browser an address as fetch() takes it, relative to the page. It reads parts
// of the file. From a server that only sends whole files it downloads the file once. What goes wrong there shows in
// Pipeline::virtualGeometry().error, and the coarser version of the model stays. A browser may keep an old file for a
// while, so give a new build a new address, for example "town.pages?2".
[[nodiscard]] std::shared_ptr<render::clusters::Source> openPages(const std::filesystem::path& where);
} // namespace engine::assets
