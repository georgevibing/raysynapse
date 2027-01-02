#pragma once

// Model detail that stays in a file and is read at run time. Link RaySynapse::assets-stream.
//
//   auto town = stage.load(bytesOfTownPack, "town", raysynapse::assets::openPages("models/town.pages"));
//
// Import the model with --stream. That writes town.pages beside town.pack.

#include "../render/clusters.hpp"
#include <cstdint>
#include <filesystem>
#include <memory>

namespace raysynapse::assets {
// Native builds take a file and read it on a thread where the build has threads. Throws std::runtime_error when the
// file is missing or is not a .pages file. Browser builds take an address as for fetch(), relative to the page, and
// request ranges of the file. From a server without range requests the file is downloaded once as a whole. Later errors
// appear in Pipeline::virtualGeometry().error, and the coarser version of the model stays. A browser may cache the
// file, so give a new build a new address, for example "town.pages?2".
[[nodiscard]] std::shared_ptr<render::clusters::Source> openPages(const std::filesystem::path& where);

namespace detail {
// Shared file-backed Source implementation compiled in RaySynapse::assets (pack.cpp).
[[nodiscard]] std::shared_ptr<render::clusters::Source> openPagesFile(const std::filesystem::path& where,
                                                                      bool threaded);
} // namespace detail
} // namespace raysynapse::assets
