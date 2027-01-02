// SPDX-License-Identifier: MIT
#include "memory.hpp"
#include <iostream>
#include <stdexcept>

namespace {
void check(bool ok, const char* message) {
    if (!ok) throw std::runtime_error(message);
}
}

int main() {
    using namespace raysynapse::render;
    MemoryReport report;
    check(report.json().contains("\"privateWorkingSet\":null") && report.json().contains("\"transfers\":null"),
          "unavailable counters are not measured zeroes");
    detail::MemoryBook book;
    const auto a = book.add("copy", MemoryKind::transfer, 1024, MemoryHeap::upload);
    const auto b = book.add("copy", MemoryKind::transfer, 2048, MemoryHeap::readback);
    const auto c = book.add("copy", MemoryKind::transfer, 256, MemoryHeap::upload);
    const auto d = book.add("other", MemoryKind::transfer, 512, MemoryHeap::upload);
    check(a == c && a != b, "a label shared by two heap types must keep its direction");
    book.write(report);
    check(report.bytes == 3840 && report.uses.size() == 3 && report.transfers->upload == 1792 &&
          report.transfers->readback == 2048, "one charge per live allocation");
    book.remove(b, 2048);
    book.remove(a, 1024);
    const auto e = book.add("scene", MemoryKind::buffer, 1ull << 33, MemoryHeap::device);
    book.write(report);
    report.nonLocalUsed = 0;
    report.privateWorkingSet = 1234;
    const auto text = report.json();
    check(report.bytes == (1ull << 33) + 768 && report.peak == report.bytes && report.transfers->peakUpload == 1792 &&
          report.transfers->readback == 0 && report.transfers->peakReadback == 2048, "retired allocations retain their watermark");
    check(text.contains("\"nonLocalUsed\":0") && text.contains("\"privateWorkingSet\":1234") &&
          text.contains("\"heap\":\"upload\"") && text.contains("\"bytes\":8589934592"), "JSON preserves zero and byte counts");
    book.remove(c, 256);
    book.remove(d, 512);
    book.remove(e, 1ull << 33);
    book.write(report);
    check(report.uses.empty() && report.bytes == 0 && report.peak > 0 && report.transfers->upload == 0, "all retired");
    const auto hole = book.add("scene", MemoryKind::buffer, 4096);
    const auto live = book.add("shared", MemoryKind::buffer, 32);
    book.remove(hole, 4096);
    for (unsigned i = 0; i < 4096; ++i) {
        const auto place = book.add("asset-" + std::to_string(i), MemoryKind::texture, 64);
        check(place == hole, "distinct labels reuse the first retired slot");
        book.remove(place, 64);
    }
    const auto reused = book.add("scene", MemoryKind::buffer, 64);
    book.write(report);
    check(report.bytes == 96 && report.uses.front().peak == 64 && report.uses.back().name == "shared",
          "reuse leaves other owners in place and starts a fresh label peak");
    book.remove(live, 32);
    book.remove(reused, 64);
    book.write(report);
    std::cout << text << '\n' << report.json() << '\n';
}
