// SPDX-License-Identifier: MIT
// Says what went wrong in the processor when it draws for Direct3D 12 on a computer without a graphics card. Its driver
// catches its own faults and only reports a lost device, whatever the fault was. Windows alone.
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <atomic>
#include <cstdio>
#include <cstring>

namespace {
void say(const char* text) {
    DWORD done = 0;
    WriteFile(GetStdHandle(STD_ERROR_HANDLE), text, DWORD(std::strlen(text)), &done, nullptr);
}
// Runs on the thread of the fault, before the driver's own handler.
LONG CALLBACK seen(EXCEPTION_POINTERS* about) {
    static std::atomic<int> count = 0;
    static char text[8][1400]; // A thread whose stack is full has no room for them.
    const auto& record = *about->ExceptionRecord;
    if (record.ExceptionCode >> 28 != 0xC) // C++ exceptions begin with E, messages to a debugger with 4.
        return EXCEPTION_CONTINUE_SEARCH;
    const int at = count++;
    if (at >= 8)
        return EXCEPTION_CONTINUE_SEARCH;
    char* const line = text[at];
    int n = std::snprintf(line, sizeof(text[0]), "fault %lx at %p", record.ExceptionCode, record.ExceptionAddress);
    const auto add = [&](const char* format, auto... values) {
        if (n > 0 && n < int(sizeof(text[0])))
            n += std::snprintf(line + n, sizeof(text[0]) - size_t(n), format, values...);
    };
    if ((record.ExceptionCode == EXCEPTION_ACCESS_VIOLATION || record.ExceptionCode == EXCEPTION_IN_PAGE_ERROR) && record.NumberParameters > 1)
        add(", %s %p", record.ExceptionInformation[0] == 0 ? "reads" : record.ExceptionInformation[0] == 1 ? "writes" : "runs", reinterpret_cast<void*>(record.ExceptionInformation[1]));
    HMODULE module = nullptr;
    char name[MAX_PATH] = "";
    if (GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, static_cast<const char*>(record.ExceptionAddress), &module))
        GetModuleFileNameA(module, name, MAX_PATH);
    add(", in %s", module ? name : "a program made at run time");
    ULONG_PTR low = 0, high = 0;
    GetCurrentThreadStackLimits(&low, &high);
#if defined(_M_X64)
    const auto& c = *about->ContextRecord;
    add(", %lld bytes of %lld of its stack left\n  ax %llx bx %llx cx %llx dx %llx si %llx di %llx bp %llx sp %llx\n  r8 %llx r9 %llx r10 %llx r11 %llx r12 %llx r13 %llx r14 %llx r15 %llx\n  code",
        static_cast<long long>(c.Rsp - low), static_cast<long long>(high - low), c.Rax, c.Rbx, c.Rcx, c.Rdx, c.Rsi, c.Rdi, c.Rbp, c.Rsp, c.R8, c.R9, c.R10, c.R11, c.R12, c.R13, c.R14, c.R15);
    unsigned char code[96]{};
    SIZE_T got = 0;
    ReadProcessMemory(GetCurrentProcess(), reinterpret_cast<const char*>(c.Rip) - 64, code, sizeof(code), &got);
    for (SIZE_T i = 0; i < got; ++i)
        add(i == 64 ? " | %02x" : " %02x", code[i]);
#endif
    add("%s", "\n");
    say(line);
    return EXCEPTION_CONTINUE_SEARCH;
}
} // namespace

void watchFaults() { AddVectoredExceptionHandler(1, seen); }
