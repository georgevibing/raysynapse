// Windows backend. Keys, buttons, wheel, touch and pen come from the messages of the application's window. Raw mouse
// motion, the detection of gamepads and rumble run on a separate thread, because these calls can take longer than a
// frame. Gamepads are read at every poll.
#include "backend.hpp"
#include "hid.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
// Requires windows.h.
#include "hid-windows.hpp"
#include <commctrl.h>
#include <windowsx.h>
#include <xinput.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <thread>

namespace raysynapse::input::detail {
namespace {
double seconds() {
    return std::chrono::duration<double>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// XInput is part of Windows, and Steam emulates gamepads through it. Two exports have no name; their ordinals are
// unchanged since Windows 8: 100 also returns the guide button, and 108 the vendor and product ID.
class XInput {
    HMODULE library = nullptr;
    struct Capabilities {
        XINPUT_CAPABILITIES known{};
        WORD vendor = 0, product = 0, version = 0, unused = 0;
        DWORD more = 0;
    };
    template <class F> F* call(const char* name) const {
        return library ? reinterpret_cast<F*>(reinterpret_cast<void*>(GetProcAddress(library, name))) : nullptr;
    }
    DWORD(WINAPI* stateCall)(DWORD, XINPUT_STATE*) = nullptr;
    DWORD(WINAPI* setCall)(DWORD, XINPUT_VIBRATION*) = nullptr;
    DWORD(WINAPI* aboutCall)(DWORD, DWORD, XINPUT_CAPABILITIES*) = nullptr;
    DWORD(WINAPI* moreCall)(DWORD, DWORD, DWORD, Capabilities*) = nullptr;

  public:
    XInput() {
        for (const auto* name : {L"xinput1_4.dll", L"xinput9_1_0.dll"})
            if ((library = LoadLibraryExW(name, nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32)) != nullptr)
                break;
        stateCall = call<DWORD WINAPI(DWORD, XINPUT_STATE*)>(MAKEINTRESOURCEA(100));
        if (!stateCall)
            stateCall = call<DWORD WINAPI(DWORD, XINPUT_STATE*)>("XInputGetState");
        setCall = call<DWORD WINAPI(DWORD, XINPUT_VIBRATION*)>("XInputSetState");
        aboutCall = call<DWORD WINAPI(DWORD, DWORD, XINPUT_CAPABILITIES*)>("XInputGetCapabilities");
        moreCall = call<DWORD WINAPI(DWORD, DWORD, DWORD, Capabilities*)>(MAKEINTRESOURCEA(108));
    }
    XInput(const XInput&) = delete;
    XInput& operator=(const XInput&) = delete;
    ~XInput() {
        if (library)
            FreeLibrary(library);
    }
    [[nodiscard]] bool read(DWORD slot, XINPUT_GAMEPAD& out) const {
        struct { // The unnamed export writes four more bytes than XINPUT_GAMEPAD.
            XINPUT_STATE state{};
            DWORD extra = 0;
        } answer;
        if (!stateCall || stateCall(slot, &answer.state) != ERROR_SUCCESS)
            return false;
        out = answer.state.Gamepad;
        return true;
    }
    void shake(DWORD slot, float low, float high) const {
        XINPUT_VIBRATION motors{WORD(low * 65535), WORD(high * 65535)};
        if (setCall)
            setCall(slot, &motors);
    }
    [[nodiscard]] DeviceInfo about(DWORD slot) const {
        DeviceInfo out;
        out.kind = DeviceKind::pad;
        out.family = Family::xbox; // XInput devices have the button labels of an Xbox gamepad.
        out.name = "Xbox controller";
        out.rumble = setCall != nullptr;
        Capabilities all;
        if (moreCall && moreCall(1, slot, 0, &all) == ERROR_SUCCESS)
            out.vendor = all.vendor, out.product = all.product;
        else if (aboutCall)
            aboutCall(slot, 0, &all.known);
        out.wireless = (all.known.Flags & 2) != 0; // XINPUT_CAPS_WIRELESS
        // Steam emulates an Xbox gamepad for every device and lists the physical one in a file.
        if (std::array<wchar_t, 1024> path{}; out.vendor == 0x28DE && out.product == 0x11FF &&
                                              GetEnvironmentVariableW(L"SteamVirtualGamepadInfo", path.data(), DWORD(path.size())) - 1 < path.size() - 1) {
            std::ifstream file(path.data(), std::ios::binary);
            if (const auto real = hid::steamPad(std::string(std::istreambuf_iterator<char>(file), std::istreambuf_iterator<char>()), all.more)) {
                out.vendor = real->vendor, out.product = real->product, out.name = real->name;
                if (real->vendor == 0x054C) // Steam can swap the labels of other families.
                    out.family = Family::playstation;
            }
        }
        return out;
    }
};

// Sleeps unless the mouse is captured, a motor is on or a device was connected.
class Reader {
  public:
    struct Step {
        float x = 0, y = 0;
        double at = 0;
    };
    explicit Reader(const XInput& xinput) : xinput(xinput), wake(CreateEventW(nullptr, FALSE, FALSE, nullptr)), thread([this] { run(); }) {}
    ~Reader() {
        stop = true;
        SetEvent(wake);
        thread.join();
        CloseHandle(wake);
    }
    void raw(bool on) {
        wantRaw = on;
        SetEvent(wake);
    }
    void look() { // A device was connected. Repeats the search for a short time because a gamepad may not respond at once.
        lookUntil = seconds() + 3;
        SetEvent(wake);
    }
    void shake(unsigned slot, const Rumble& effect) {
        const std::scoped_lock lock(gate);
        motors[slot] = {effect.low, effect.high, effect.seconds > 0 ? seconds() + effect.seconds : 0, true};
        SetEvent(wake);
    }
    std::vector<Step> take() {
        const std::scoped_lock lock(gate);
        return std::exchange(steps, {});
    }
    // One bit per XInput slot. The main thread clears it when the gamepad stops responding.
    std::atomic<unsigned> present = 0;

  private:
    struct Motor {
        float low = 0, high = 0;
        double until = 0;
        bool changed = false;
    };
    const XInput& xinput;
    std::mutex gate;
    std::vector<Step> steps;
    std::array<Motor, 4> motors;
    std::atomic<bool> stop = false, wantRaw = false;
    std::atomic<double> lookUntil = 0;
    HANDLE wake;
    glm::ivec2 place{0};
    bool placed = false;
    std::thread thread; // Last member: it uses all of the above.

    void moved(const RAWINPUT& input, double now) {
        if (input.header.dwType != RIM_TYPEMOUSE)
            return;
        const auto& mouse = input.data.mouse;
        glm::vec2 by(float(mouse.lLastX), float(mouse.lLastY));
        if (mouse.usFlags & MOUSE_MOVE_ABSOLUTE) { // Remote desktops and tablets report absolute positions.
            const bool all = (mouse.usFlags & MOUSE_VIRTUAL_DESKTOP) != 0;
            const glm::ivec2 size(GetSystemMetrics(all ? SM_CXVIRTUALSCREEN : SM_CXSCREEN), GetSystemMetrics(all ? SM_CYVIRTUALSCREEN : SM_CYSCREEN));
            const glm::ivec2 at(MulDiv(mouse.lLastX, size.x, 65535), MulDiv(mouse.lLastY, size.y, 65535));
            by = placed ? glm::vec2(at - place) : glm::vec2(0);
            place = at, placed = true;
            if (std::max(std::abs(by.x), std::abs(by.y)) > float(size.y) / 6) // A jump of a pen to another position is not a motion.
                return;
        }
        if (by == glm::vec2(0))
            return;
        // Merges the reports of mice with high polling rates into one entry per millisecond.
        const std::scoped_lock lock(gate);
        if (!steps.empty() && now - steps.back().at < .001)
            steps.back().x += by.x, steps.back().y += by.y;
        else if (steps.size() < 4096)
            steps.push_back({by.x, by.y, now});
    }
    void drain() {
        alignas(8) static thread_local std::array<std::byte, 64 * 1024> room;
        const double now = seconds();
        if constexpr (sizeof(void*) == 8) // The layout of the rows differs in a 32-bit process.
            for (;;) {
                UINT size = UINT(room.size());
                const UINT count = GetRawInputBuffer(reinterpret_cast<RAWINPUT*>(room.data()), &size, sizeof(RAWINPUTHEADER));
                if (count == 0 || count == UINT(-1))
                    break;
                const auto* next = room.data();
                for (UINT i = 0; i < count; ++i) {
                    const auto& input = *reinterpret_cast<const RAWINPUT*>(next);
                    moved(input, now);
                    next += (input.header.dwSize + 7u) & ~7u;
                }
            }
        // Input that arrived in the meantime is delivered as messages.
        MSG message;
        while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
            if (message.message == WM_INPUT) {
                RAWINPUT input{};
                UINT size = sizeof(input);
                if (GetRawInputData(reinterpret_cast<HRAWINPUT>(message.lParam), RID_INPUT, &input, &size, sizeof(RAWINPUTHEADER)) != UINT(-1))
                    moved(input, now);
            }
            DispatchMessageW(&message);
        }
    }
    void run() {
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
        const HWND ear = CreateWindowExW(0, L"STATIC", nullptr, 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, GetModuleHandleW(nullptr), nullptr);
        bool raw = false;
        double nextLook = 0;
        while (!stop) {
            if (const bool on = wantRaw; on != raw && ear) {
                const RAWINPUTDEVICE mouse{1, 2, DWORD(on ? 0 : RIDEV_REMOVE), on ? ear : nullptr};
                if (!RegisterRawInputDevices(&mouse, 1, sizeof(mouse)))
                    std::fprintf(stderr, "Input: Windows gives no raw mouse movement (error %lu)\n", GetLastError());
                raw = on, placed = false;
            }
            const double now = seconds();
            double next = now + 3;
            std::array<Motor, 4> work;
            {
                const std::scoped_lock lock(gate);
                for (auto& motor : motors) {
                    // The timeout stops the motors when the application hangs.
                    if (motor.until > 0 && now >= motor.until)
                        motor = {.changed = true};
                    if (motor.until > 0)
                        next = std::min(next, motor.until);
                }
                work = motors;
                for (auto& motor : motors)
                    motor.changed = false;
            }
            for (unsigned slot = 0; slot < 4; ++slot)
                if (work[slot].changed && present >> slot & 1)
                    xinput.shake(slot, work[slot].low, work[slot].high);
            // Polling an empty XInput slot is slow, so it happens on this thread and at a low rate.
            const bool soon = now < lookUntil;
            if (now >= nextLook || soon) {
                for (unsigned slot = 0; slot < 4; ++slot)
                    if (XINPUT_GAMEPAD pad; !(present >> slot & 1) && xinput.read(slot, pad))
                        present |= 1u << slot;
                nextLook = now + (soon ? .25 : 3);
            }
            next = std::min(next, nextLook);
            const auto wait = DWORD(std::clamp((next - seconds()) * 1000 + 1, 1., 3000.));
            MsgWaitForMultipleObjectsEx(1, &wake, wait, QS_ALLINPUT, MWMO_INPUTAVAILABLE);
            drain();
        }
        for (unsigned slot = 0; slot < 4; ++slot)
            if (motors[slot].until > 0)
                xinput.shake(slot, 0, 0);
        if (raw) {
            const RAWINPUTDEVICE mouse{1, 2, RIDEV_REMOVE, nullptr};
            RegisterRawInputDevices(&mouse, 1, sizeof(mouse));
        }
        if (ear)
            DestroyWindow(ear);
    }
};

std::string utf8(std::wstring_view text) {
    std::string out(std::size_t(WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), nullptr, 0, nullptr, nullptr)), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.data(), int(text.size()), out.data(), int(out.size()), nullptr, nullptr);
    return out;
}

class Desktop final : public Backend {
    HWND window;
    XInput xinput;
    Reader reader{xinput};
    struct Slot {
        Device device{};
        Held held;
    };
    std::array<Slot, 4> slots;
    struct Other {
        Device device{};
        Held held;
        hid::Reading last;
    };
    std::map<std::uint32_t, Other> others; // Keyed by the ID that the reader assigned.
    std::optional<DirectPads> direct;
    std::array<bool, 256> down{}; // Indexed by key.
    char32_t high = 0;            // High surrogate of a character that is sent in two messages.
    unsigned buttons = 0;         // One bit per mouse button.
    POINT last{};
    bool capturedByUs = false, inside = false;
    // The mouse is captured only while the window is active and no button is down. After a loss of focus the next click
    // restores the capture.
    bool want = false, may = false, holding = false;
    RECT clip{};
    POINT before{};
    struct Finger {
        glm::vec2 at{0};
        float way = 0; // Distance moved.
        double began = 0;
    };
    std::map<UINT32, Finger> fingers;

  public:
    Desktop(Devices& devices, HWND window, bool all) : Backend(devices), window(window) {
        if (all)
            direct.emplace(&seconds);
        for (auto& slot : slots)
            slot.held.away(); // Buttons held before the start are ignored until released.
        readLabels();
    }
    ~Desktop() override {
        release();
        if (window)
            RemoveWindowSubclass(window, &Desktop::hear, 1);
    }
    [[nodiscard]] bool listen() { return SetWindowSubclass(window, &Desktop::hear, 1, reinterpret_cast<DWORD_PTR>(this)) != FALSE; }

    void capture(bool on) override {
        want = may = on;
        if (!on)
            release();
    }
    void rumble(Device device, const Rumble& effect) override {
        for (unsigned i = 0; i < 4; ++i)
            if (slots[i].device == device && device)
                reader.shake(i, effect);
        for (const auto& [pad, other] : others)
            if (other.device == device && device)
                direct->shake(pad, effect);
    }
    void poll() override {
        const double here = clock(), now = seconds();
        if (want && may && !holding && !buttons && window && GetFocus() == window)
            hold();
        if (holding) { // Other programs and the system can remove the clip rectangle.
            RECT fence;
            if (GetClipCursor(&fence) && !EqualRect(&fence, &clip))
                ClipCursor(&clip);
        }
        for (const auto& step : reader.take())
            if (holding)
                devices.post(devices.mouse(), Mouse::move, {step.x, -step.y}, std::clamp(here - (now - step.at), lastPoll(), here));
        // Windows does not report the release of the first of two Shift keys, nor reliably of the Windows key.
        for (const auto [key, code] : {std::pair(Key::leftShift, VK_LSHIFT), std::pair(Key::rightShift, VK_RSHIFT),
                                       std::pair(Key::leftMeta, VK_LWIN), std::pair(Key::rightMeta, VK_RWIN)})
            if (down[std::size_t(key)] && !(GetAsyncKeyState(code) & 0x8000))
                press(key, false, here);
        const bool front = window && GetForegroundWindow() == GetAncestor(window, GA_ROOT);
        readPads(here, front);
        if (direct)
            readOthers(here, now, front);
    }

  private:
    void readOthers(double here, double now, bool front) {
        const auto say = [&](Other& pad, double at) {
            const auto put = [&](Pad control, glm::vec2 value) { pad.held.say(devices, pad.device, control, value, at); };
            const auto& all = pad.last;
            for (auto i = unsigned(Pad::south); i <= unsigned(Pad::paddle4); ++i)
                if (Pad(i) != Pad::leftTrigger && Pad(i) != Pad::rightTrigger)
                    put(Pad(i), {all.buttons >> i & 1 ? 1.f : 0.f, 0});
            put(Pad::leftTrigger, {all.leftTrigger, 0}), put(Pad::rightTrigger, {all.rightTrigger, 0});
            put(Pad::leftStick, all.left), put(Pad::rightStick, all.right);
        };
        for (const auto& entry : direct->take()) {
            auto& pad = others[entry.pad];
            if (entry.what == DirectPads::News::What::came) {
                pad.device = devices.connect(entry.info);
                pad.held.away(); // Buttons that are held already are ignored until released.
            } else if (entry.what == DirectPads::News::What::gone) {
                devices.disconnect(pad.device);
                others.erase(entry.pad);
            } else {
                if (entry.reading.battery != pad.last.battery)
                    battery(pad.device, entry.reading.battery);
                pad.last = entry.reading;
                if (front)
                    say(pad, std::clamp(here - (now - entry.at), lastPoll(), std::max(here, lastPoll())));
            }
        }
        for (auto& [number, pad] : others)
            if (front)
                say(pad, here), pad.held.back();
            else
                pad.held.away();
    }
    void readPads(double here, bool front) {
        for (unsigned i = 0; i < 4; ++i) {
            auto& slot = slots[i];
            XINPUT_GAMEPAD pad{};
            if (!(reader.present >> i & 1) || !xinput.read(i, pad)) {
                if (slot.device) {
                    devices.disconnect(slot.device);
                    slot = {};
                    reader.present &= ~(1u << i);
                    reader.look(); // Steam can move a gamepad to another slot.
                }
                continue;
            }
            if (!slot.device)
                slot.device = devices.connect(xinput.about(i));
            if (!front) {
                slot.held.away();
                continue;
            }
            const auto say = [&](Pad control, glm::vec2 value) { slot.held.say(devices, slot.device, control, value, here); };
            constexpr std::array<std::pair<WORD, Pad>, 15> names{{
                {WORD(0x1000), Pad::south}, {WORD(0x2000), Pad::east}, {WORD(0x4000), Pad::west}, {WORD(0x8000), Pad::north},
                {WORD(0x0001), Pad::up}, {WORD(0x0002), Pad::down}, {WORD(0x0004), Pad::left}, {WORD(0x0008), Pad::right},
                {WORD(0x0100), Pad::leftBumper}, {WORD(0x0200), Pad::rightBumper}, {WORD(0x0040), Pad::leftStickPress},
                {WORD(0x0080), Pad::rightStickPress}, {WORD(0x0010), Pad::start}, {WORD(0x0020), Pad::select}, {WORD(0x0400), Pad::guide}}};
            for (const auto& [bit, control] : names)
                say(control, {pad.wButtons & bit ? 1.f : 0.f, 0});
            say(Pad::leftTrigger, {float(pad.bLeftTrigger) / 255, 0});
            say(Pad::rightTrigger, {float(pad.bRightTrigger) / 255, 0});
            const auto stick = [](SHORT x, SHORT y) { return glm::max(glm::vec2(x, y) / 32767.f, -1.f); };
            say(Pad::leftStick, stick(pad.sThumbLX, pad.sThumbLY));
            say(Pad::rightStick, stick(pad.sThumbRX, pad.sThumbRY));
            slot.held.back();
        }
    }

    // ---- Mouse capture ----
    void hold() {
        RECT area;
        GetClientRect(window, &area);
        POINT middle{(area.left + area.right) / 2, (area.top + area.bottom) / 2};
        ClientToScreen(window, &middle);
        if (!holding)
            GetCursorPos(&before);
        clip = {middle.x, middle.y, middle.x + 1, middle.y + 1};
        ClipCursor(&clip);
        if (holding)
            return;
        holding = true;
        SetCursor(nullptr);
        reader.raw(true);
        (void)reader.take();
        captured(true);
        pointer(std::nullopt);
    }
    void release() {
        if (!std::exchange(holding, false))
            return;
        reader.raw(false);
        ClipCursor(nullptr);
        SetCursorPos(before.x, before.y); // The system then requests the cursor with WM_SETCURSOR.
        captured(false);
    }

    // ---- Messages ----
    // Time at which the current message was sent.
    [[nodiscard]] double sent() const {
        const double here = clock(), age = double(GetTickCount() - DWORD(GetMessageTime())) / 1000;
        return std::clamp(here - (age < .25 ? age : 0), lastPoll(), std::max(here, lastPoll()));
    }
    void press(Key key, bool on, double at) {
        if (key == Key::none || down[std::size_t(key)] == on)
            return;
        down[std::size_t(key)] = on;
        devices.post(devices.keyboard(), key, on ? 1.f : 0.f, at);
    }
    void press(unsigned button, bool on, double at) {
        constexpr std::array names{Mouse::left, Mouse::right, Mouse::middle, Mouse::back, Mouse::forward};
        if ((buttons >> button & 1) == unsigned(on))
            return;
        buttons ^= 1u << button;
        devices.post(devices.mouse(), names[button], on ? 1.f : 0.f, at);
    }
    // Ignores mouse events that Windows generates from touch and pen input.
    void click(unsigned button, bool on) {
        if ((GetMessageExtraInfo() & 0xFFFFFF00) == 0xFF515700)
            return;
        if (on && want && !holding && !may) {
            may = true; // This click only starts the capture.
            return;
        }
        press(button, on, sent());
        if (on && !GetCapture())
            SetCapture(window), capturedByUs = true;
        else if (!buttons && std::exchange(capturedByUs, false) && GetCapture() == window)
            ReleaseCapture();
    }
    [[nodiscard]] float scale() const { return float(std::max(GetDpiForWindow(window), 96u)) / 96; }
    void move(POINT at) {
        if ((GetMessageExtraInfo() & 0xFFFFFF00) == 0xFF515700)
            return;
        if (!inside) {
            TRACKMOUSEEVENT track{sizeof(track), TME_LEAVE, window, 0};
            inside = TrackMouseEvent(&track) != FALSE;
        }
        if (!holding) {
            if (buttons && (at.x != last.x || at.y != last.y))
                devices.post(devices.mouse(), Mouse::drag, glm::vec2(at.x - last.x, last.y - at.y) / scale(), sent());
            pointer(glm::vec2(at.x, at.y));
        }
        last = at;
    }
    // Returns false when the pointer is neither touch nor pen.
    bool touch(UINT message, UINT32 id) {
        POINTER_INPUT_TYPE type = PT_POINTER;
        POINTER_INFO info{};
        if (!GetPointerType(id, &type) || (type != PT_TOUCH && type != PT_PEN) || !GetPointerInfo(id, &info))
            return false;
        POINT place = info.ptPixelLocation;
        ScreenToClient(window, &place);
        const glm::vec2 at(place.x, place.y);
        auto& list = contacts();
        std::erase_if(list, [&](const Contact& contact) { return contact.id == id; });
        const auto finger = fingers.find(id);
        const bool touches = (info.pointerFlags & POINTER_FLAG_INCONTACT) != 0 && message != WM_POINTERCAPTURECHANGED;
        const double when = sent();
        if (touches) {
            float pressure = 0;
            if (POINTER_PEN_INFO pen{}; type == PT_PEN && GetPointerPenInfo(id, &pen) && pen.penMask & PEN_MASK_PRESSURE)
                pressure = float(pen.pressure) / 1024;
            if (POINTER_TOUCH_INFO tip{}; type == PT_TOUCH && GetPointerTouchInfo(id, &tip) && tip.touchMask & TOUCH_MASK_PRESSURE)
                pressure = float(tip.pressure) / 1024;
            list.push_back({id, at, pressure, type == PT_PEN});
            if (finger == fingers.end())
                fingers[id] = {at, 0, when};
            else if (const auto by = (at - finger->second.at) / scale(); by != glm::vec2(0)) {
                finger->second.at = at, finger->second.way += glm::length(by);
                devices.post(devices.touch(), Touch::look, {by.x, -by.y}, when);
            }
        } else if (finger != fingers.end()) {
            if (message == WM_POINTERUP && !(info.pointerFlags & POINTER_FLAG_CANCELED)) // A cancelled touch is no tap.
                lifted(when - finger->second.began, finger->second.way, when);
            fingers.erase(finger);
        }
        return true;
    }
    void leave() {
        down = {};
        buttons = 0;
        capturedByUs = false;
        fingers.clear();
        release();
        may = false;
        devices.focusLost();
    }
    // Labels in the current keyboard layout. Keys without a character keep the label of keys.hpp.
    void readLabels() {
        const auto layout = GetKeyboardLayout(0);
        for (const auto& key : keys) {
            const auto number = unsigned(key.key);
            if (!key.scan || key.key == Key::space || (number >= unsigned(Key::padDivide) && number <= unsigned(Key::padDecimal)))
                continue;
            const auto code = MapVirtualKeyExW(key.scan, MAPVK_VSC_TO_VK_EX, layout);
            constexpr std::array<BYTE, 256> none{};
            std::array<wchar_t, 8> text{};
            // The flag 4 keeps the keyboard state, including a pending dead key. A negative result is a dead key.
            const int count = code ? ToUnicodeEx(code, key.scan, none.data(), text.data(), int(text.size()), 4, layout) : 0;
            if (const int length = std::min(std::abs(count), int(text.size())); length > 0 && text[0] > L' ') {
                CharUpperBuffW(text.data(), DWORD(length));
                label(key.key, utf8({text.data(), std::size_t(length)}));
            }
        }
    }

    static LRESULT CALLBACK hear(HWND handle, UINT message, WPARAM first, LPARAM second, UINT_PTR, DWORD_PTR self) {
        auto& desktop = *reinterpret_cast<Desktop*>(self);
        if (const auto answer = desktop.on(message, first, second))
            return *answer;
        if (message == WM_NCDESTROY) {
            RemoveWindowSubclass(handle, &Desktop::hear, 1);
            desktop.window = nullptr;
        }
        return DefSubclassProc(handle, message, first, second);
    }
    // Messages are passed on to the application, except for those answered here.
    std::optional<LRESULT> on(UINT message, WPARAM first, LPARAM second) {
        const POINT at{GET_X_LPARAM(second), GET_Y_LPARAM(second)};
        switch (message) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
        case WM_KEYUP:
        case WM_SYSKEYUP: {
            const bool on = message == WM_KEYDOWN || message == WM_SYSKEYDOWN;
            auto scan = std::uint16_t(HIWORD(second) & 0xFF);
            if (HIWORD(second) & KF_EXTENDED)
                scan |= 0xE000;
            if (!scan) // Some keyboards and programs send only a virtual key.
                scan = std::uint16_t(MapVirtualKeyW(UINT(first), MAPVK_VK_TO_VSC_EX));
            const auto key = keyFromScan(scan);
            // Windows sends a synthetic left Ctrl before AltGr.
            if (MSG next; on && key == Key::leftControl && PeekMessageW(&next, window, WM_KEYFIRST, WM_KEYLAST, PM_NOREMOVE) &&
                          (next.message == WM_KEYDOWN || next.message == WM_SYSKEYDOWN) && next.wParam == VK_MENU &&
                          HIWORD(next.lParam) & KF_EXTENDED && next.time - DWORD(GetMessageTime()) < 3)
                break;
            // A repeat of a key that was pressed in another window. Ignored until it is released.
            if (on && HIWORD(second) & KF_REPEAT && !down[std::size_t(key)])
                break;
            press(key, on, sent());
            // Only the release of this key is reported reliably.
            if (on && key == Key::printScreen)
                press(key, false, sent());
            break;
        }
        case WM_SYSCOMMAND: // Alt and F10 would open the system menu and block the message loop.
            if ((first & 0xFFF0) == SC_KEYMENU && !second && !GetMenu(window))
                return 0;
            break;
        case WM_CHAR: { // Characters above U+FFFF arrive as two surrogates.
            const auto unit = char32_t(first & 0xFFFF);
            if (unit >= 0xD800 && unit < 0xDC00) {
                high = unit;
                break;
            }
            const auto half = std::exchange(high, U'\0');
            if (unit >= 0xDC00 && unit < 0xE000) {
                if (half)
                    typed(0x10000 + ((half - 0xD800) << 10) + (unit - 0xDC00));
            } else if (unit == U'\r')
                typed(U'\n');
            else if (unit == U'\b' || (unit >= 0x20 && unit != 0x7F))
                typed(unit);
            break;
        }
        case WM_SYSCHAR: // Suppresses the system sound for Alt with a letter. Alt + Space still opens the system menu.
            if (first != L' ' && !GetMenu(window))
                return 0;
            break;
        case WM_LBUTTONDOWN:
        case WM_LBUTTONDBLCLK: click(0, true); break;
        case WM_LBUTTONUP: click(0, false); break;
        case WM_RBUTTONDOWN:
        case WM_RBUTTONDBLCLK: click(1, true); break;
        case WM_RBUTTONUP: click(1, false); break;
        case WM_MBUTTONDOWN:
        case WM_MBUTTONDBLCLK: click(2, true); break;
        case WM_MBUTTONUP: click(2, false); break;
        case WM_XBUTTONDOWN:
        case WM_XBUTTONDBLCLK: click(GET_XBUTTON_WPARAM(first) == XBUTTON1 ? 3 : 4, true); break;
        case WM_XBUTTONUP: click(GET_XBUTTON_WPARAM(first) == XBUTTON1 ? 3 : 4, false); break;
        case WM_CAPTURECHANGED: // Another window took the capture, so button releases are no longer received.
            if (reinterpret_cast<HWND>(second) != window && buttons) {
                capturedByUs = false;
                for (unsigned i = 0; i < 5; ++i)
                    press(i, false, clock());
            }
            break;
        case WM_MOUSEMOVE: move(at); break;
        case WM_MOUSELEAVE:
            inside = false;
            pointer(std::nullopt);
            break;
        case WM_MOUSEWHEEL:
        case WM_MOUSEHWHEEL: {
            const float notches = float(GET_WHEEL_DELTA_WPARAM(first)) / WHEEL_DELTA;
            devices.post(devices.mouse(), Mouse::wheel, message == WM_MOUSEWHEEL ? glm::vec2(0, notches) : glm::vec2(notches, 0), sent());
            break;
        }
        case WM_SETCURSOR:
            if (holding && LOWORD(second) == HTCLIENT) {
                SetCursor(nullptr);
                return TRUE;
            }
            break;
        case WM_POINTERDOWN:
        case WM_POINTERUPDATE:
        case WM_POINTERUP:
        case WM_POINTERCAPTURECHANGED:
            if (touch(message, GET_POINTERID_WPARAM(first)))
                return 0; // Prevents the conversion to mouse messages.
            break;
        case WM_KILLFOCUS: leave(); break;
        case WM_SIZE:
        case WM_MOVE:
            if (holding)
                hold();
            break;
        case WM_INPUTLANGCHANGE: readLabels(); break;
        case WM_DEVICECHANGE:
            reader.look();
            if (direct)
                direct->look();
            break;
        }
        return std::nullopt;
    }
};
} // namespace

std::unique_ptr<Backend> openBackend(Devices& devices, const Window& window) {
    const auto handle = static_cast<HWND>(window.window);
    if (!handle || !IsWindow(handle)) {
        std::fprintf(stderr, "Input: Window::window is not a valid window handle. No device is read\n");
        return nullptr;
    }
    auto desktop = std::make_unique<Desktop>(devices, handle, window.directPads);
    if (!desktop->listen()) {
        std::fprintf(stderr, "Input: Devices has to be created on the thread that created Window::window. No device is read\n");
        return nullptr;
    }
    return desktop;
}
} // namespace raysynapse::input::detail
