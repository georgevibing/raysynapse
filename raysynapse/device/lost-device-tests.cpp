// Checks the report of a lost graphics device. No device required.
#include "lost-device.hpp"

#include <cstdio>
#include <stdexcept>
#include <string>

namespace {
void same(const std::string& got, const std::string& wanted) {
    if (got != wanted)
        throw std::runtime_error("got\n" + got + "\ninstead of\n" + wanted);
}
} // namespace

int main() {
    using raysynapse::gpu::DeviceLost, raysynapse::gpu::LostDevice;
    try {
        const LostDevice hung{.adapter = "Card", .reason = "DXGI_ERROR_DEVICE_HUNG", .meaning = "it took too long", .message = {}, .located = true,
                              .finished = {"Depth", "Shadow page", "Shadow page", "Fog"}, .running = {"Bloom"}, .waiting = {"Output", "HUD", "A", "B", "C"},
                              .memory = {"Old \"grid\""}};
        same(hung.text(), "The graphics device was lost: it took too long (DXGI_ERROR_DEVICE_HUNG, Card). It was working on: Bloom. "
                          "Just before: Shadow page (2), Fog. Still to come: Output, HUD, A and 2 more. Memory at the wrong address: Old \"grid\".");
        same(hung.json(), "{\"adapter\":\"Card\",\"reason\":\"DXGI_ERROR_DEVICE_HUNG\",\"meaning\":\"it took too long\",\"message\":\"\",\"located\":true,"
                          "\"finished\":[\"Depth\",\"Shadow page\",\"Shadow page\",\"Fog\"],\"running\":[\"Bloom\"],\"waiting\":[\"Output\",\"HUD\",\"A\",\"B\",\"C\"],"
                          "\"memory\":[\"Old \\\"grid\\\"\"]}");
        const LostDevice page{.adapter = {}, .reason = "unknown", .meaning = "the browser took it away", .message = "Gone", .located = false,
                              .finished = {}, .running = {}, .waiting = {"Depth", "Output"}, .memory = {}};
        same(page.text(), "The graphics device was lost: the browser took it away (unknown). Gone. The last frame had: Depth, Output.");
        const LostDevice idle{.adapter = {}, .reason = "R", .meaning = "m", .message = {}, .located = true, .finished = {}, .running = {}, .waiting = {"Depth"}, .memory = {}};
        same(idle.text(), "The graphics device was lost: m (R). It had not begun the frame. Still to come: Depth.");
        const LostDevice done{.adapter = {}, .reason = "R", .meaning = "m", .message = {}, .located = true, .finished = {"Depth"}, .running = {}, .waiting = {}, .memory = {}};
        same(done.text(), "The graphics device was lost: m (R). It had finished the frame. Just before: Depth.");
        try {
            throw DeviceLost(hung);
        } catch (const std::runtime_error& error) {
            same(error.what(), hung.text());
            same(dynamic_cast<const DeviceLost&>(error).report().running.at(0), "Bloom");
        }
    } catch (const std::exception& problem) {
        std::fprintf(stderr, "Lost device: %s\n", problem.what());
        return 1;
    }
    std::puts("The report of a lost device passes");
}
