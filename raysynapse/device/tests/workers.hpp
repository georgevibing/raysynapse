// SPDX-License-Identifier: MIT
#pragma once
// For tests of the library's own threads on Windows: a scene that needs them, and the list of those that run.
#include "pictures/test-scene.hpp"
#include <stdexcept>
#include <vector>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <tlhelp32.h>
#include <winternl.h>

namespace raysynapse::gpu::test {
// Threads that began in this program. std::thread starts there, a driver's threads start in the driver.
inline std::vector<DWORD> ownThreads() {
    using Query = LONG(NTAPI*)(HANDLE, ULONG, void*, ULONG, ULONG*);
    static const auto query = reinterpret_cast<Query>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationThread"));
    constexpr ULONG startAddress = 9; // ThreadQuerySetWin32StartAddress
    const auto snapshot = query ? CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0) : INVALID_HANDLE_VALUE;
    if (snapshot == INVALID_HANDLE_VALUE)
        throw std::runtime_error("Cannot list threads and where they start");
    THREADENTRY32 entry{.dwSize = sizeof(entry)};
    std::vector<DWORD> found;
    for (BOOL more = Thread32First(snapshot, &entry); more; more = Thread32Next(snapshot, &entry)) {
        if (entry.th32OwnerProcessID != GetCurrentProcessId() || entry.th32ThreadID == GetCurrentThreadId()) continue;
        const auto thread = OpenThread(THREAD_QUERY_INFORMATION, FALSE, entry.th32ThreadID);
        if (!thread) continue; // It ended since the snapshot.
        void* start = nullptr;
        HMODULE from = nullptr;
        if (query(thread, startAddress, &start, sizeof(start), nullptr) >= 0 && start &&
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               static_cast<LPCWSTR>(start), &from) &&
            (from == GetModuleHandleW(nullptr) || from == GetModuleHandleW(L"ucrtbase.dll")))
            found.push_back(entry.th32ThreadID);
        CloseHandle(thread);
    }
    CloseHandle(snapshot);
    return found;
}

// 12,000 casters exceed both limits of Vulkan: 512 draws for recording pages and 1 MiB for copying instances.
inline render::Scene crowd() {
    auto scene = receiverAndBlocker();
    for (unsigned i = 0; i < 12000; ++i) {
        const auto node = unsigned(scene.nodes.size());
        scene.nodes.push_back({"caster"});
        auto& local = scene.nodes.back().local;
        local[0][0] = local[1][1] = .01f;
        local[3] = {-1.4f + .025f * float(i % 110), -.9f + .016f * float(i / 110), .2f, 1};
        auto draw = scene.draws[1];
        draw.node = node;
        scene.draws.push_back(draw);
    }
    scene.updateWorld();
    return scene;
}
struct Casters : render::ScenePolicy {
    void configure(unsigned id, const render::Material&, render::DrawStyle& style) const {
        style.castsShadow = id != 0;
        style.moves = id == 1;
    }
};
inline Quality crowdQuality() {
    return {.shadowResolution = 128, .photometric = true, .shadowPages = 1, .pageSize = 512, .virtualGeometry = 0, .occlusionCulling = false, .sunCache = false};
}
} // namespace raysynapse::gpu::test
