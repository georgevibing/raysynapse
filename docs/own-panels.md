# Draw your own tools over the picture

Bring your own panels, such as those of [Dear ImGui](https://github.com/ocornut/imgui). One object of yours draws last in each frame, over the finished picture and the HUD, with the graphics interface of the platform in its hands. The same panels work on Windows and in the browser.

## Turn it on

Derive a class from `LastPass` and give it to each frame:

```cpp
#include <raysynapse/device/last-pass.hpp>

effects.lastPass = &panels; // Your object. Null draws nothing.
```

Its `draw` gets the size and the format of the picture, the device, the queue, and the open command list of Direct3D 12 or the open render pass of WebGPU or Vulkan.

### Record a Vulkan overlay

Build the host with the Vulkan device target (`RAYSYNAPSE_VULKAN=ON`, legacy alias `RAYSYNAPSE_EXPERIMENTAL_VULKAN=ON`). Test `RAYSYNAPSE_VULKAN` (or legacy `RAYSYNAPSE_EXPERIMENTAL_VULKAN`) before `_WIN32` when choosing an integration. In `draw`, use the supplied `frame.commands` inside subpass zero of `frame.pass`. The command buffer already targets the finished picture. Leave both open and let the renderer submit. Keep the borrowed handles within the call. Rebuild any incompatible pipeline when `frame.format` changes. For scRGB draw in linear light and scale white by `frame.white`.

See the [small overlay check](../raysynapse/device/tests/pictures/output-tests.cpp) for a complete example using `vkCmdClearAttachments`. It checks the SDR and HDR frames and verifies a camera feed does not run the overlay. The Dear ImGui example below uses D3D12 and WebGPU.

### Use Dear ImGui

RaySynapse does not bring the library. Put it in your project, for example under `third-party/imgui`, and save this as `panels.hpp`:

```cpp
#pragma once
#include <raysynapse/device/last-pass.hpp>
#include <raysynapse/input/input.hpp>
#include <imgui.h>
#include <stdexcept>
#include <vector>
#ifdef _WIN32
#include <d3d12.h>
#include <imgui_impl_dx12.h>
#undef near // Windows takes these two words. Your code and the engine use them.
#undef far
#else
#include <imgui_impl_wgpu.h>
#endif

class Panels final : public raysynapse::gpu::LastPass {
  public:
    Panels() {
        ImGui::CreateContext();
        ImGui::GetIO().IniFilename = nullptr; // Writes no file.
    }
    ~Panels() override {
        stop();
        ImGui::DestroyContext();
    }
    // Once a frame in Game::draw, before your panels. False until the first frame has been drawn.
    bool begin(raysynapse::input::Devices& devices, unsigned width, unsigned height, float seconds) {
        if (!device)
            return false;
        if (begun)
            ImGui::EndFrame();
        auto& io = ImGui::GetIO();
        io.DisplaySize = {float(width), float(height)};
        io.DeltaTime = seconds > 0 ? seconds : 1.f / 60;
        listen(devices, io);
        ImGui::NewFrame();
        return begun = true;
    }
    // The player uses a panel, so let the controls of the game rest.
    [[nodiscard]] bool busy() const { return ImGui::GetIO().WantCaptureMouse || ImGui::GetIO().WantCaptureKeyboard; }

    void draw(const Frame& frame) override {
        if (device != frame.device || format != frame.format) { // The first frame, a new pipeline or another display.
            stop();
            start(frame);
            return;
        }
        if (!begun)
            return;
        begun = false;
        ImGui::Render();
#ifdef _WIN32
        ID3D12DescriptorHeap* heaps[]{heap};
        frame.list->SetDescriptorHeaps(1, heaps);
        ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), frame.list);
#else
        ImGui_ImplWGPU_RenderDrawData(ImGui::GetDrawData(), frame.pass);
#endif
    }

  private:
    static void listen(raysynapse::input::Devices& devices, ImGuiIO& io) {
        using namespace raysynapse::input;
        const auto at = devices.pointer();
        io.AddMousePosEvent(at ? at->x : -FLT_MAX, at ? at->y : -FLT_MAX);
        constexpr std::pair<Key, ImGuiKey> known[]{{Key::tab, ImGuiKey_Tab}, {Key::left, ImGuiKey_LeftArrow}, {Key::right, ImGuiKey_RightArrow},
            {Key::up, ImGuiKey_UpArrow}, {Key::down, ImGuiKey_DownArrow}, {Key::home, ImGuiKey_Home}, {Key::end, ImGuiKey_End},
            {Key::del, ImGuiKey_Delete}, {Key::backspace, ImGuiKey_Backspace}, {Key::enter, ImGuiKey_Enter}, {Key::escape, ImGuiKey_Escape},
            {Key::leftControl, ImGuiMod_Ctrl}, {Key::leftShift, ImGuiMod_Shift}};
        for (const auto& event : devices.events()) {
            const auto [kind, code] = event.control;
            if (event.type != Event::Type::control)
                continue;
            if (kind == Kind::mouse && Mouse(code) == Mouse::wheel)
                io.AddMouseWheelEvent(event.value.x, event.value.y);
            else if (kind == Kind::mouse && Mouse(code) >= Mouse::left && Mouse(code) <= Mouse::middle)
                io.AddMouseButtonEvent(int(code) - int(Mouse::left), event.value.x > 0);
            for (const auto& [key, theirs] : known)
                if (kind == Kind::key && Key(code) == key)
                    io.AddKeyEvent(theirs, event.value.x > 0);
        }
        devices.write(io.WantTextInput);
        for (const char letter : devices.typed())
            if (letter != '\b' && letter != '\n')
                io.AddInputCharactersUTF8(std::string(1, letter).c_str());
    }
    void start(const Frame& frame) {
        device = frame.device, format = frame.format;
#ifdef _WIN32
        D3D12_DESCRIPTOR_HEAP_DESC desc{D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, 64, D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE, 0};
        if (FAILED(frame.device->CreateDescriptorHeap(&desc, IID_PPV_ARGS(&heap))))
            throw std::runtime_error("The panels got no descriptors");
        for (UINT i = 0; i < 64; ++i)
            free.push_back(i);
        ImGui_ImplDX12_InitInfo info;
        info.Device = frame.device, info.CommandQueue = frame.queue, info.NumFramesInFlight = framesInFlight;
        info.RTVFormat = DXGI_FORMAT(frame.format), info.SrvDescriptorHeap = heap, info.UserData = this;
        info.SrvDescriptorAllocFn = [](ImGui_ImplDX12_InitInfo* its, D3D12_CPU_DESCRIPTOR_HANDLE* cpu, D3D12_GPU_DESCRIPTOR_HANDLE* gpu) {
            auto& self = *static_cast<Panels*>(its->UserData);
            const auto at = self.free.back() * UINT64(its->Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV));
            self.free.pop_back();
            cpu->ptr = self.heap->GetCPUDescriptorHandleForHeapStart().ptr + SIZE_T(at);
            gpu->ptr = self.heap->GetGPUDescriptorHandleForHeapStart().ptr + at;
        };
        info.SrvDescriptorFreeFn = [](ImGui_ImplDX12_InitInfo* its, D3D12_CPU_DESCRIPTOR_HANDLE cpu, D3D12_GPU_DESCRIPTOR_HANDLE) {
            auto& self = *static_cast<Panels*>(its->UserData);
            const auto step = its->Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
            self.free.push_back(UINT((cpu.ptr - self.heap->GetCPUDescriptorHandleForHeapStart().ptr) / step));
        };
        ImGui_ImplDX12_Init(&info);
        ImGui_ImplDX12_NewFrame();
#else
        ImGui_ImplWGPU_InitInfo info;
        info.Device = frame.device, info.NumFramesInFlight = framesInFlight;
        info.RenderTargetFormat = WGPUTextureFormat(frame.format);
        ImGui_ImplWGPU_Init(&info);
        ImGui_ImplWGPU_NewFrame();
#endif
    }
    void stop() {
        if (!device)
            return;
        if (begun)
            ImGui::EndFrame();
        begun = false, device = nullptr;
#ifdef _WIN32
        ImGui_ImplDX12_Shutdown();
        heap->Release();
        heap = nullptr, free.clear();
#else
        ImGui_ImplWGPU_Shutdown();
#endif
    }

    const void* device = nullptr;
    std::uint32_t format = 0;
    bool begun = false;
#ifdef _WIN32
    ID3D12DescriptorHeap* heap = nullptr;
    std::vector<UINT> free;
#endif
};
```

In CMakeLists.txt, after the line that starts with `add_executable(game`:

```cmake
set(imgui "${CMAKE_CURRENT_SOURCE_DIR}/third-party/imgui")
target_sources(game PRIVATE ${imgui}/imgui.cpp ${imgui}/imgui_draw.cpp ${imgui}/imgui_tables.cpp ${imgui}/imgui_widgets.cpp
    ${imgui}/imgui_demo.cpp ${imgui}/backends/$<IF:$<BOOL:${WIN32}>,imgui_impl_dx12.cpp,imgui_impl_wgpu.cpp>)
target_include_directories(game PRIVATE ${imgui} ${imgui}/backends)
```

In `main.cpp`, include `panels.hpp` after all other headers, and add `Panels panels;` to your game as its last member, so that it goes before the pipeline. In `draw`, after the line that starts with `auto effects =`:

```cpp
if (panels.begin(*host::devices, width, height, 1.f / 60)) {
    ImGui::SetNextWindowSize({300, 0}, ImGuiCond_FirstUseEver);
    ImGui::Begin("Guards");
    ImGui::SliderFloat("Sight", &sight, 0, 50);
    ImGui::End();
}
effects.lastPass = &panels;
```

Name the first parameter of `update` `asked` and start with this line, so that a click on a panel does not turn the camera:

```cpp
const auto input = panels.busy() ? host::Input{} : asked;
```

## Cost

Nothing without an object. With one, a render pass and what you draw in it. The [profiler](profiler.md) shows it as `Last pass`.

## Limits

- **It draws in the window only**, and not in a view into a render target.
- **The picture is finished.** There is no depth. For shapes in the world use [debug shapes](debug-draw.md), which also needs no library.
- **On an HDR display the format changes** during play, as `Frame::hdr` says. Dear ImGui then looks too bright or too dark, because it knows only the usual 8 bits.
- **On Windows your textures may still be read** for `framesInFlight` frames after you drew them.
- **The TypeScript package does not have it.** Put HTML over the canvas there.

## When it fails

- **Your `draw` throws.** `Pipeline::draw` throws the same error, and that frame is not sent. The window keeps its last picture until you draw again. In a browser it is empty for that frame, because a page cannot give back a canvas picture that it took. To avoid that, catch the error inside your `draw`. The frame is then shown without the rest of your panel.
- **The text is missing or the first frame is empty.** Dear ImGui needs one frame to start. `begin` is false until then.
- **`Attachment state ... is not compatible`, or a message about the render target format.** Your program was made for another format. Use `Frame::format`.
- **Windows stops at `near` or `far` in a header.** Another file includes `windows.h` too early. Include it last.
- **The game crashes at the end on Windows.** The panels must go before the pipeline.
- **A click also shoots.** Ask `busy()` before you ask your [actions](input.md) too.
