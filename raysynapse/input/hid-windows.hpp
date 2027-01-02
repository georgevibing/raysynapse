#pragma once
// PlayStation and Switch gamepads on Windows without Steam, which XInput does not support. A thread opens the devices
// and exchanges the reports of hid.cpp. It sleeps when none is connected. Included only by input-windows.cpp.
#include "hid.hpp"

#include <windows.h>
// Requires windows.h.
#include <cfgmgr32.h>
#include <hidsdi.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdio>
#include <cwctype>
#include <deque>
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <thread>

namespace raysynapse::input::detail {
class DirectPads {
  public:
    struct News {
        enum class What : std::uint8_t { came, moved, gone };
        What what;
        std::uint32_t pad;
        hid::Reading reading{};
        double at = 0;
        DeviceInfo info{}; // Set for News::What::came.
    };
    explicit DirectPads(double (*now)()) : seconds(now), wake(CreateEventW(nullptr, FALSE, FALSE, nullptr)), thread([this] { run(); }) {}
    DirectPads(const DirectPads&) = delete;
    DirectPads& operator=(const DirectPads&) = delete;
    ~DirectPads() {
        stop = true;
        SetEvent(wake);
        thread.join();
        CloseHandle(wake);
    }
    void look() { // A device was connected or disconnected. Repeats the search for a short time because a gamepad may not respond at once.
        lookUntil = seconds() + 3;
        SetEvent(wake);
    }
    void shake(std::uint32_t pad, const Rumble& effect) {
        const std::scoped_lock lock(gate);
        wishes[pad] = effect;
        SetEvent(wake);
    }
    std::vector<News> take() {
        const std::scoped_lock lock(gate);
        return std::exchange(news, {});
    }

  private:
    struct Question {
        bool handshake = false; // USB handshake of a Switch gamepad.
        std::uint8_t what = 0;
        std::vector<std::uint8_t> with{};
        bool answered = true; // The command has a reply.
    };
    struct Open {
        std::uint32_t id = 0;
        const hid::Known* known = nullptr;
        std::wstring path;
        std::string address; // Identical over USB and Bluetooth.
        HANDLE file = INVALID_HANDLE_VALUE;
        OVERLAPPED in{}, out{};
        std::vector<std::uint8_t> heard, said;
        std::size_t longest = 0, features = 0; // Report sizes in bytes required by Windows.
        bool cable = false, reading = false, writing = false, told = false, awake = false, newer = false;
        hid::Calibration calibration;
        hid::Reading last;
        std::deque<Question> questions;
        double asked = 0, began = 0;
        int tries = 0;
        unsigned count = 0;
        float low = 0, high = 0; // Motor strengths, their end time and the time of the last report.
        double until = 0, shaken = 0;
        bool changed = false;
        [[nodiscard]] bool nintendo() const { return known->model == hid::Model::switchPro; }
    };
    static constexpr double never = std::numeric_limits<double>::infinity();
    double (*seconds)();
    std::mutex gate;
    std::vector<News> news;
    std::map<std::uint32_t, Rumble> wishes;
    std::atomic<bool> stop = false;
    std::atomic<double> lookUntil = 0;
    HANDLE wake;
    std::vector<std::unique_ptr<Open>> pads;
    std::vector<std::wstring> refused; // Devices that could not be opened, until they are disconnected.
    std::uint32_t numbers = 0;
    std::thread thread; // Last member: it uses all of the above.

    // ---- Discovery ----
    static std::string narrow(std::wstring_view text) {
        std::string out;
        for (const wchar_t c : text)
            out += c > 0 && c < 128 ? char(c) : '?';
        return out;
    }
    static std::string variable(const char* name) {
        std::string out(GetEnvironmentVariableA(name, nullptr, 0), '\0');
        out.resize(out.empty() ? 0 : std::min<std::size_t>(GetEnvironmentVariableA(name, out.data(), DWORD(out.size())), out.size() - 1));
        return out;
    }
    static std::vector<std::wstring> present() {
        GUID kind;
        HidD_GetHidGuid(&kind);
        std::vector<std::wstring> out;
        ULONG size = 0;
        if (CM_Get_Device_Interface_List_SizeW(&size, &kind, nullptr, CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS || size < 2)
            return out;
        std::vector<wchar_t> room(size + 256); // The list can grow between the two calls.
        if (CM_Get_Device_Interface_ListW(&kind, nullptr, room.data(), ULONG(room.size()), CM_GET_DEVICE_INTERFACE_LIST_PRESENT) != CR_SUCCESS)
            return out;
        for (const wchar_t* path = room.data(); *path; path += out.back().size() + 1)
            out.emplace_back(path);
        return out;
    }
    void search() {
        const auto found = present();
        std::erase_if(refused, [&](const std::wstring& path) { return std::ranges::find(found, path) == found.end(); });
        const auto passed = variable("SDL_GAMECONTROLLER_IGNORE_DEVICES"); // Steam emulates these devices for the game.
        for (const auto& path : found) {
            const auto who = hid::numbers(narrow(path));
            const auto* known = who ? hid::find(who->first, who->second) : nullptr;
            if (!known || pads.size() >= 16 || std::ranges::find(refused, path) != refused.end() ||
                std::ranges::any_of(pads, [&](const auto& pad) { return pad->path == path; }) || hid::listed(passed, known->vendor, known->product))
                continue;
            if (!open(path, *known))
                refused.push_back(path);
        }
    }
    bool open(const std::wstring& path, const hid::Known& known) {
        auto pad = std::make_unique<Open>();
        pad->known = &known, pad->path = path;
        pad->file = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (pad->file == INVALID_HANDLE_VALUE) {
            std::fprintf(stderr, "Input: Windows does not open the %s (error %lu). Another program may keep it.\n", known.name, GetLastError());
            return false;
        }
        HIDP_CAPS about{};
        PHIDP_PREPARSED_DATA data = nullptr;
        const bool described = HidD_GetPreparsedData(pad->file, &data) && HidP_GetCaps(data, &about) == HIDP_STATUS_SUCCESS;
        if (data)
            HidD_FreePreparsedData(data);
        if (!described || about.UsagePage != 1 || (about.Usage != 4 && about.Usage != 5) || about.InputReportByteLength < 10 || !about.OutputReportByteLength) {
            CloseHandle(pad->file);
            return false;
        }
        pad->longest = about.OutputReportByteLength, pad->features = about.FeatureReportByteLength;
        pad->cable = about.InputReportByteLength == 64 && path.find(L"{00001124-") == path.npos; // The GUID identifies Bluetooth HID.
        pad->heard.resize(about.InputReportByteLength);
        HidD_SetNumInputBuffers(pad->file, 64);
        findAddress(*pad);
        // A gamepad can be connected over USB and Bluetooth at once. Both have the same address; USB has the lower
        // latency.
        if (const auto twin = std::ranges::find_if(pads, [&](const auto& other) { return !pad->address.empty() && other->address == pad->address; }); twin != pads.end()) {
            if (!pad->cable) {
                CloseHandle(pad->file);
                return false;
            }
            const auto other = (*twin)->path;
            close(**twin);
            pads.erase(twin);
            refused.push_back(other);
        }
        if (pad->nintendo())
            greet(*pad);
        else if (pad->cable)
            readFirmware(*pad);
        pad->in.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        pad->out.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        pad->id = ++numbers;
        if (!listen(*pad)) {
            close(*pad);
            return false;
        }
        pads.push_back(std::move(pad));
        return true;
    }
    static std::vector<std::uint8_t> feature(const Open& pad, std::uint8_t what) {
        std::vector<std::uint8_t> out(std::max<std::size_t>(pad.features, 64));
        out[0] = what;
        return HidD_GetFeature(pad.file, out.data(), ULONG(out.size())) ? out : std::vector<std::uint8_t>();
    }
    static void findAddress(Open& pad) {
        if (pad.nintendo())
            return;
        constexpr std::string_view digits = "0123456789abcdef";
        if (pad.cable) {
            const auto answer = feature(pad, pad.known->model == hid::Model::dualShock4 ? 0x12 : 0x09);
            for (std::size_t i = 6; i > 0 && answer.size() > 6; --i)
                (pad.address += digits[answer[i] >> 4]) += digits[answer[i] & 15];
        } else if (std::array<wchar_t, 128> text{}; HidD_GetSerialNumberString(pad.file, text.data(), ULONG(sizeof(text) - sizeof(wchar_t))))
            for (const wchar_t c : std::wstring_view(text.data()))
                if (std::iswxdigit(c))
                    pad.address += char(std::towlower(c));
        if (pad.address.size() != 12 || pad.address == "000000000000")
            pad.address.clear();
    }
    static void readFirmware(Open& pad) {
        pad.newer = pad.known->model == hid::Model::dualSenseEdge;
        if (pad.known->model == hid::Model::dualSense)
            if (const auto answer = feature(pad, 0x20); answer.size() > 45)
                pad.newer = (answer[44] | unsigned(answer[45]) << 8) >= 0x0224;
        pad.awake = true;
    }
    static void greet(Open& pad) {
        if (pad.cable)
            pad.questions = {{true, 0x02}, {true, 0x03}, {true, 0x02}, {true, 0x04, {}, false}}; // Handshake, 3 Mbit/s, handshake, and disable the USB timeout.
        for (const auto& [at, count] : {std::pair(hid::leftStickMade, 9), std::pair(hid::rightStickMade, 9), std::pair(hid::leftStickOwn, 11), std::pair(hid::rightStickOwn, 11)})
            pad.questions.push_back({false, 0x10, {std::uint8_t(at), std::uint8_t(at >> 8), 0, 0, std::uint8_t(count)}});
        pad.questions.push_back({false, 0x03, {0x30}}); // Full report mode.
        pad.questions.push_back({false, 0x48, {0x01}}); // Enables the motors.
        pad.questions.push_back({false, 0x30, {0x01}}); // Player LED 1.
        pad.awake = true;
    }

    // ---- Communication ----
    static bool listen(Open& pad) {
        ResetEvent(pad.in.hEvent);
        pad.reading = ReadFile(pad.file, pad.heard.data(), DWORD(pad.heard.size()), nullptr, &pad.in) || GetLastError() == ERROR_IO_PENDING;
        return pad.reading;
    }
    void say(Open& pad, std::vector<std::uint8_t> bytes) {
        pad.said = std::move(bytes);
        pad.said.resize(std::max(pad.said.size(), pad.longest)); // Windows requires the full report length.
        ResetEvent(pad.out.hEvent);
        pad.writing = WriteFile(pad.file, pad.said.data(), DWORD(pad.said.size()), nullptr, &pad.out) || GetLastError() == ERROR_IO_PENDING;
        pad.began = seconds();
    }
    // Returns true when the last write has completed.
    bool silent(Open& pad) {
        if (pad.writing && !HasOverlappedIoCompleted(&pad.out)) {
            if (seconds() - pad.began > 1)
                CancelIoEx(pad.file, &pad.out);
            return false;
        }
        pad.writing = false;
        return true;
    }
    // Sends what is due. Returns the time of the next call.
    double serve(Open& pad) {
        const double now = seconds();
        if (pad.until > 0 && now >= pad.until)
            pad.low = pad.high = 0, pad.until = 0, pad.changed = true;
        if (!silent(pad))
            return now + .004;
        if (!pad.questions.empty()) {
            const auto& question = pad.questions.front();
            if (pad.tries && now - pad.asked < .1)
                return pad.asked + .1;
            if (pad.tries == 5) { // Not supported by this device.
                pad.questions.pop_front();
                pad.tries = 0;
                return now;
            }
            say(pad, question.handshake ? std::vector<std::uint8_t>{0x80, question.what} : hid::order(pad.count++, question.what, question.with));
            ++pad.tries, pad.asked = now;
            if (question.answered)
                return now + .1;
            pad.questions.pop_front();
            pad.tries = 0;
            return now + .004;
        }
        // The motors of a Switch gamepad stop shortly after the last report, those of the others after a few seconds.
        const double again = pad.nintendo() ? .05 : 2, pause = pad.nintendo() ? .03 : .008;
        if (pad.changed || (pad.until > 0 && now - pad.shaken >= again)) {
            if (now - pad.shaken < pause)
                return pad.shaken + pause;
            if (!pad.awake) { // Over Bluetooth, the motors respond only after a feature report was read.
                if (pad.known->model == hid::Model::dualShock4)
                    (void)feature(pad, 0x02), pad.awake = true;
                else
                    readFirmware(pad);
            }
            say(pad, hid::motors(pad.known->model, pad.cable, pad.count++, pad.low, pad.high, pad.newer));
            pad.shaken = now, pad.changed = false;
        }
        return pad.until > 0 ? std::min(pad.until, pad.shaken + again) : never;
    }
    void answer(Open& pad, hid::Bytes report) {
        if (pad.questions.empty() || report.size() < 20)
            return;
        const auto& question = pad.questions.front();
        if (question.handshake ? report[0] != 0x81 || report[1] != question.what : report[0] != 0x21 || report[14] != question.what)
            return;
        if (!question.handshake && question.what == 0x10) {
            if (report[15] != question.with[0] || report[16] != question.with[1])
                return; // Reply to an earlier request.
            const auto at = report[15] | std::uint32_t(report[16]) << 8;
            hid::calibrate(pad.calibration, at, report.subspan(20, std::min<std::size_t>(report[19], report.size() - 20)));
        }
        pad.questions.pop_front();
        pad.tries = 0;
    }
    void tell(News entry) {
        const std::scoped_lock lock(gate);
        // Merges consecutive stick changes. A change of a button always gets its own entry.
        if (entry.what == News::What::moved && !news.empty() && news.back().what == News::What::moved && news.back().pad == entry.pad &&
            (news.back().reading.buttons == entry.reading.buttons || news.size() >= 1024))
            news.back().reading = entry.reading;
        else
            news.push_back(std::move(entry));
    }
    // Returns false when the device was disconnected.
    bool hear(Open& pad) {
        DWORD count = 0;
        if (!GetOverlappedResult(pad.file, &pad.in, &count, FALSE))
            return GetLastError() == ERROR_IO_INCOMPLETE;
        pad.reading = false;
        const auto report = hid::Bytes(pad.heard).first(std::min<std::size_t>(count, pad.heard.size()));
        if (pad.nintendo())
            answer(pad, report);
        if (const auto reading = pad.questions.empty() ? hid::read(pad.known->model, pad.cable, report, pad.calibration) : std::nullopt) {
            const double now = seconds();
            if (!pad.told) {
                News entry{News::What::came, pad.id};
                entry.info.kind = DeviceKind::pad, entry.info.family = pad.known->family, entry.info.name = pad.known->name;
                entry.info.vendor = pad.known->vendor, entry.info.product = pad.known->product;
                entry.info.rumble = true, entry.info.wireless = !pad.cable, entry.info.battery = reading->battery;
                tell(std::move(entry));
            }
            if (!pad.told || *reading != pad.last)
                tell({News::What::moved, pad.id, *reading, now});
            pad.told = true, pad.last = *reading;
        }
        return listen(pad);
    }
    void close(Open& pad) {
        // Windows can write to the buffers until the cancelled operations complete.
        CancelIoEx(pad.file, nullptr);
        DWORD count = 0;
        if (pad.reading)
            GetOverlappedResult(pad.file, &pad.in, &count, TRUE);
        if (pad.writing)
            GetOverlappedResult(pad.file, &pad.out, &count, TRUE);
        CloseHandle(pad.file);
        CloseHandle(pad.in.hEvent);
        CloseHandle(pad.out.hEvent);
        if (pad.told)
            tell({News::What::gone, pad.id});
    }
    void run() {
        double nextLook = 0;
        while (!stop) {
            const double now = seconds();
            const bool soon = now < lookUntil;
            if (now >= nextLook || (soon && nextLook > now + .5)) {
                search();
                nextLook = soon ? now + .5 : never;
            }
            {
                const std::scoped_lock lock(gate);
                for (const auto& pad : pads)
                    if (const auto wish = wishes.find(pad->id); wish != wishes.end()) {
                        const auto& effect = wish->second;
                        pad->low = effect.low, pad->high = effect.high, pad->changed = true;
                        pad->until = effect.seconds > 0 ? now + effect.seconds : 0;
                        if (!(effect.seconds > 0))
                            pad->low = pad->high = 0;
                    }
                wishes.clear();
            }
            double next = nextLook;
            std::array<HANDLE, 17> ready{wake};
            DWORD count = 1;
            for (const auto& pad : pads) {
                next = std::min(next, serve(*pad));
                ready[count++] = pad->in.hEvent;
            }
            const double left = (next - seconds()) * 1000;
            WaitForMultipleObjects(count, ready.data(), FALSE, next == never ? INFINITE : DWORD(std::clamp(left + 1, 0., 5000.)));
            for (auto pad = pads.begin(); pad != pads.end();)
                if (WaitForSingleObject((*pad)->in.hEvent, 0) != WAIT_OBJECT_0 || hear(**pad))
                    ++pad;
                else {
                    close(**pad);
                    pad = pads.erase(pad);
                    refused.clear(); // The same gamepad may still be connected over Bluetooth.
                    lookUntil = seconds() + 3;
                }
        }
        for (const auto& pad : pads) {
            if (pad->until > 0 || pad->changed) { // Stops the motors on exit.
                WaitForSingleObject(pad->out.hEvent, pad->writing ? 100 : 0);
                if (silent(*pad)) {
                    say(*pad, hid::motors(pad->known->model, pad->cable, pad->count++, 0, 0, pad->newer));
                    WaitForSingleObject(pad->out.hEvent, 100);
                }
            }
            close(*pad);
        }
    }
};
} // namespace raysynapse::input::detail
