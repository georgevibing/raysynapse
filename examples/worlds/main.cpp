// SPDX-License-Identifier: MIT
// The player of the front page worlds. It owns the window or canvas, the clock, free flight, smoke
// runs and captures. What a world shows is in its own folder. See world.hpp.
#include "world.hpp"
#include "worlds.inc"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <iostream>
#include <optional>
#include <span>
#include <utility>

#ifdef __EMSCRIPTEN__
#include <emscripten/emscripten.h>
#else
#include <windows.h>
#include <windowsx.h>
#endif

namespace host {
namespace fs = std::filesystem;
using namespace raysynapse;
using worlds::Pose, worlds::Tier, worlds::View;
constexpr unsigned minExtent = 16, maxExtent = 8192, maxSmoke = 100000;
constexpr std::array<std::string_view, 3> tierNames{"low", "medium", "high"};

void checkExtent(unsigned width, unsigned height) {
  if (width < minExtent || height < minExtent || width > maxExtent || height > maxExtent)
    throw std::invalid_argument("Choose a size from 16 to 8192 pixels per side. Received " + std::to_string(width) + "x" +
                                std::to_string(height));
}
double wrap(double t) {
  t = std::fmod(t, worlds::loop);
  return t < 0 ? t + worlds::loop : t;
}
std::string jsonText(std::string_view text) {
  std::string out = "\"";
  for (const char c : text) {
    if (c == '"' || c == '\\')
      out += '\\';
    out += static_cast<unsigned char>(c) < 32 ? ' ' : c;
  }
  return out + '"';
}
Tier readTier(std::string_view name) {
  const auto found = std::ranges::find(tierNames, name);
  if (found == tierNames.end())
    throw std::invalid_argument("Use low, medium or high for the quality. Received " + std::string(name));
  return Tier(found - tierNames.begin());
}

// One world on one device.
class Player {
  std::string id;
  gpu::Config config;
  std::unique_ptr<worlds::World> world;
  std::unique_ptr<gpu::Pipeline> pipeline; // Declared after the world that it draws, so it is destroyed first.
  Tier level;
  double shown = -1;
  Pose last;
  unsigned width = 0, height = 0;
  std::uint64_t drawn = 0, cuts = 0;

  void open() {
    pipeline.reset();
    auto quality = world->quality(level);
    if (level == Tier::high && quality.sunCascades)
      quality.sunPoolMiB = render::shadows::SUN_POOL_MIB;
    pipeline = std::make_unique<gpu::Pipeline>(world->scene(), config, quality);
    if (!world->select(*pipeline, level))
      throw std::runtime_error("The world refuses the quality it asked for");
    shown = -1;
  }

public:
  Player(std::string_view name, gpu::Config c, const fs::path &content, Tier tier)
      : id(name), config(std::move(c)), level(tier) {
    const auto found = std::ranges::find(entries, name, [](const Entry &e) { return std::string_view(e.id); });
    if (found == std::end(entries)) {
      std::string known;
      for (const auto &e : entries)
        known += std::string(known.empty() ? "" : ", ") + e.id;
      throw std::invalid_argument("Unknown world " + id + ". This player has " + known);
    }
    world = found->make(worlds::Content(content / id));
    // Every level makes a new pipeline. Unpacked once here, the textures do not hold up a change in play.
    gpu::prepareSceneTextures(world->scene(), gpu::compressionSupport(config));
    open();
  }
  [[nodiscard]] worlds::World &get() { return *world; }
  [[nodiscard]] Tier tier() const { return level; }
  void select(Tier tier) {
    if (tier == level)
      return;
    level = tier;
    if (!world->select(*pipeline, level))
      open();
    shown = -1; // Another tier gives a different picture.
  }
  // Without a pose the camera follows the route.
  void frame(double t, float seconds, unsigned w, unsigned h, const std::optional<Pose> &pose, std::string_view variant = {}) {
    checkExtent(w, h);
    t = wrap(t);
    const float aspect = float(w) / float(h);
    const Pose at = pose ? *pose : world->shot(t, aspect, variant);
    View view;
    view.time = t;
    view.seconds = std::clamp(seconds, 0.f, .1f);
    view.width = w, view.height = h;
    view.tier = level;
    const double step = std::abs(std::remainder(t - shown, worlds::loop));
    // The end of the loop meets its start, so only real jumps begin again: scrubbing, a new camera, another level.
    view.cut = shown < 0 || step > .3 || glm::distance(at.eye, last.eye) > 3 || std::abs(at.fov - last.fov) > 8 ||
               glm::dot(glm::normalize(at.target - at.eye), glm::normalize(last.target - last.eye)) < .7f;
    view.still = shown >= 0 && step < 1e-9;
    view.camera = {at.eye, glm::normalize(at.target - at.eye), glm::radians(at.fov), aspect, .08f, 900.f};
    view.film = at.film.has_value();
    if (at.film) {
      view.camera = at.film->view(aspect, .08f, 900.f);
      view.blur = at.film->blur(float(h), aspect, view.seconds);
      // A film reports its cuts. Apart from those only a jump in time counts as one.
      view.cut = shown < 0 || step > .3 || !last.film || at.shot != last.shot;
    }
    if (w != width || h != height)
      pipeline->resize(w, h);
    world->draw(*pipeline, view);
    shown = t, last = at, width = w, height = h;
    ++drawn, cuts += view.cut;
  }
#ifndef __EMSCRIPTEN__
  void capture(const fs::path &file) { pipeline->capture(file); }
#endif
  [[nodiscard]] std::string adapter() const { return pipeline->adapter(); }
  [[nodiscard]] unsigned compiling() const { return pipeline->compiling(); }
  [[nodiscard]] std::string status() const {
    char numbers[160];
    std::snprintf(numbers, sizeof numbers, ",\"time\":%.4f,\"width\":%u,\"height\":%u,\"frames\":%llu,\"cuts\":%llu", std::max(0., shown), width,
                  height, static_cast<unsigned long long>(drawn), static_cast<unsigned long long>(cuts));
    return "{\"world\":" + jsonText(id) + ",\"quality\":" + jsonText(tierNames[unsigned(level)]) + numbers +
           ",\"adapter\":" + jsonText(adapter()) + ",\"textures\":" + jsonText(pipeline->textureStats().uploadedFormats()) +
           world->state() + "}";
  }
};
} // namespace host

#ifdef __EMSCRIPTEN__
// Every call returns -1 on failure and leaves the message in worldFailure().
namespace {
std::unique_ptr<host::Player> player;
std::string failure, text;

template <class Body> int guarded(Body &&body) {
  try {
    body();
    return 0;
  } catch (const std::exception &e) {
    failure = e.what();
  } catch (...) {
    failure = "Unknown failure";
  }
  std::cerr << failure << '\n';
  return -1;
}
host::Player &active() {
  if (!player)
    throw std::logic_error("Start the world before drawing frames");
  return *player;
}
} // namespace

extern "C" {
// Room for the numbers that the page and the world exchange. Eight doubles.
EMSCRIPTEN_KEEPALIVE double *numbersWorld() {
  static std::array<double, 8> numbers{};
  return numbers.data();
}
EMSCRIPTEN_KEEPALIVE int startWorld(const char *id, const char *canvas, unsigned width, unsigned height, unsigned tier) {
  player.reset();
  failure.clear();
  return guarded([&] {
    host::checkExtent(width, height);
    raysynapse::gpu::Config config{.width = width, .height = height, .shaderDirectory = "/shaders"};
    config.canvas = canvas;
    player = std::make_unique<host::Player>(id, config, "/content", host::Tier(std::min(tier, 2u)));
  });
}
// pose holds eye, target and the field of view, or is null on the guided route.
EMSCRIPTEN_KEEPALIVE int drawWorld(double t, double seconds, unsigned width, unsigned height, const double *pose, const char *variant) {
  return guarded([&] {
    std::optional<host::Pose> at;
    if (pose)
      at = host::Pose{{pose[0], pose[1], pose[2]}, {pose[3], pose[4], pose[5]}, float(pose[6]), 4};
    active().frame(t, float(seconds), width, height, at, variant ? variant : "");
  });
}
// Writes eye, target, field of view and speed.
EMSCRIPTEN_KEEPALIVE int cameraWorld(double t, double aspect, const char *variant, double *out) {
  return guarded([&] {
    const auto p = active().get().shot(host::wrap(t), float(aspect), variant ? variant : "");
    const float fov = p.film ? glm::degrees(p.film->view(float(aspect)).fovY) : p.fov;
    const std::array<double, 8> values{p.eye.x, p.eye.y, p.eye.z, p.target.x, p.target.y, p.target.z, fov, p.speed};
    std::ranges::copy(values, out);
  });
}
EMSCRIPTEN_KEEPALIVE int selectWorld(unsigned tier) {
  return guarded([&] { active().select(host::Tier(std::min(tier, 2u))); });
}
// Programs that the browser still compiles in the background. The page draws when this is zero.
EMSCRIPTEN_KEEPALIVE unsigned preparingWorld() { return player ? player->compiling() : 0; }
EMSCRIPTEN_KEEPALIVE const char *statusWorld() {
  text = "{}";
  (void)guarded([&] { text = active().status(); });
  return text.c_str();
}
EMSCRIPTEN_KEEPALIVE const char *failureWorld() { return failure.c_str(); }
EMSCRIPTEN_KEEPALIVE void stopWorld() { player.reset(); }
}

#else
namespace host {
using Clock = std::chrono::steady_clock;

constexpr std::string_view usage = R"(The front page worlds on Direct3D 12

  worlds.exe [options]

  --world ID        Which world. Default is the first one
  --time SECONDS    Where in the 18 second loop to start or to capture
  --size WxH        Window or picture size. Default 1280x720
  --quality NAME    low, medium or high. Default high
  --variant NAME    Another camera of this world
  --pose X,Y,Z,X,Y,Z,FOV  Look from the first point to the second
  --capture FILE    Save the frame at --time as PNG and exit
  --settle N        Frames drawn before a capture. Default 48
  --still           Let the time stand while a capture settles
  --sequence FOLDER Save numbered PNG frames, with --fps N, --from A and --to B
  --smoke N         Draw N frames of 1/60 s, print a JSON status and exit
  --author FOLDER   Prepare files of this world for the build
  --no-vsync        Present without waiting for the display
  --debug           Enable the Direct3D 12 debug layer
  --help            Show this text

  In the window: Space pauses, Left and Right scrub, 1 2 3 choose the quality.
  Backtick enters or leaves free flight: WASD, Q, E and dragging. Escape quits
)";

std::string narrow(std::wstring_view value) {
  const int count = WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0, nullptr, nullptr);
  std::string out(std::size_t(std::max(count, 0)), '\0');
  if (count > 0)
    WideCharToMultiByte(CP_UTF8, 0, value.data(), int(value.size()), out.data(), count, nullptr, nullptr);
  return out;
}
std::wstring widen(std::string_view value) {
  const int count = MultiByteToWideChar(CP_UTF8, 0, value.data(), int(value.size()), nullptr, 0);
  std::wstring out(std::size_t(std::max(count, 0)), L'\0');
  if (count > 0)
    MultiByteToWideChar(CP_UTF8, 0, value.data(), int(value.size()), out.data(), count);
  return out;
}
fs::path directory() {
  std::wstring buffer(32768, L'\0');
  buffer.resize(GetModuleFileNameW(nullptr, buffer.data(), DWORD(buffer.size())));
  auto path = fs::path(buffer).parent_path();
  if (!fs::is_directory(path / "shaders"))
    throw std::runtime_error("Missing the shaders folder beside worlds.exe. Build the target worlds again");
  return path;
}

struct Options {
  std::string world = entries[0].id, variant;
  fs::path capture, sequence, author;
  double time = 0, from = 0, to = worlds::loop, fps = 30;
  unsigned width = 1280, height = 720, smoke = 0, settle = 48;
  Tier tier = Tier::high;
  std::optional<Pose> pose;
  bool vsync = true, debug = false, help = false, still = false;
};
double number(std::string_view text, std::string_view option, double least, double most) {
  double value = 0;
  const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
  if (error != std::errc{} || end != text.data() + text.size() || !(value >= least && value <= most))
    throw std::invalid_argument("Use a number from " + std::to_string(least) + " to " + std::to_string(most) + " after " +
                                std::string(option) + ". Received " + std::string(text));
  return value;
}
Options parse(std::span<const std::wstring> args) {
  Options out;
  for (std::size_t i = 0; i < args.size(); ++i) {
    const auto arg = narrow(args[i]);
    const auto next = [&]() -> const std::wstring & {
      if (++i >= args.size())
        throw std::invalid_argument("Missing value after " + arg);
      return args[i];
    };
    const auto count = [&](double least, double most) { return number(narrow(next()), arg, least, most); };
    if (arg == "--help" || arg == "-h" || arg == "/?") out.help = true;
    else if (arg == "--world") out.world = narrow(next());
    else if (arg == "--variant") out.variant = narrow(next());
    else if (arg == "--time") out.time = count(0, worlds::loop);
    else if (arg == "--quality") out.tier = readTier(narrow(next()));
    else if (arg == "--capture") out.capture = next();
    else if (arg == "--settle") out.settle = unsigned(count(1, 1000));
    else if (arg == "--still") out.still = true;
    else if (arg == "--sequence") out.sequence = next();
    else if (arg == "--fps") out.fps = count(1, 240);
    else if (arg == "--from") out.from = count(0, worlds::loop);
    else if (arg == "--to") out.to = count(0, worlds::loop);
    else if (arg == "--smoke") out.smoke = unsigned(count(1, maxSmoke));
    else if (arg == "--author") out.author = next();
    else if (arg == "--no-vsync") out.vsync = false;
    else if (arg == "--debug") out.debug = true;
    else if (arg == "--size") {
      const auto value = narrow(next());
      const auto x = value.find_first_of("xX");
      if (x == std::string::npos)
        throw std::invalid_argument("Use --size WIDTHxHEIGHT, for example 1280x720");
      out.width = unsigned(number(std::string_view(value).substr(0, x), arg, minExtent, maxExtent));
      out.height = unsigned(number(std::string_view(value).substr(x + 1), arg, minExtent, maxExtent));
    } else if (arg == "--pose") {
      const auto value = narrow(next()) + ',';
      std::array<float, 7> v{};
      std::size_t n = 0;
      for (std::size_t at = 0, end; n < v.size() && (end = value.find(',', at)) != std::string::npos; at = end + 1)
        v[n++] = float(number(std::string_view(value).substr(at, end - at), arg, -1000, 1000));
      if (n != v.size())
        throw std::invalid_argument("Use --pose with seven numbers: eye, target and field of view");
      out.pose = Pose{{v[0], v[1], v[2]}, {v[3], v[4], v[5]}, v[6], 4};
    } else
      throw std::invalid_argument("Unknown option " + arg + ". Run worlds.exe --help");
  }
  return out;
}
gpu::Config configure(const Options &o, void *window) {
  gpu::Config config{.width = o.width, .height = o.height, .shaderDirectory = directory() / "shaders", .window = window};
  config.vsync = o.vsync;
  config.debug = o.debug;
  return config;
}

// Draws up to a given time, for effects that accumulate over frames.
void settle(Player &player, const Options &o, double t) {
  for (unsigned i = o.settle; i-- > 0;)
    player.frame(o.still ? t : t - i / 60., o.still ? 0 : 1.f / 60, o.width, o.height, o.pose, o.variant);
}
int offscreen(const Options &o) {
  Player player(o.world, configure(o, nullptr), directory() / "content", o.tier);
  std::cerr << "Adapter " << player.adapter() << '\n';
  if (!o.author.empty()) {
    fs::create_directories(o.author);
    player.get().author(o.author);
    return 0;
  }
  if (o.smoke) {
    // The first frames build pipelines and fill histories, so they count apart.
    const unsigned warm = std::min(60u, o.smoke / 2);
    auto begin = Clock::now();
    double slowest = 0;
    for (unsigned i = 0; i < o.smoke; ++i) {
      if (i == warm)
        begin = Clock::now();
      const auto start = Clock::now();
      player.frame(o.time + i / 60., 1.f / 60, o.width, o.height, o.pose, o.variant);
      if (i >= warm)
        slowest = std::max(slowest, std::chrono::duration<double, std::milli>(Clock::now() - start).count());
    }
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - begin).count() / std::max(1u, o.smoke - warm);
    if (!o.capture.empty())
      player.capture(o.capture);
    std::cout << "{\"smoke\":" << o.smoke << ",\"meanFrameMs\":" << ms << ",\"slowestMs\":" << slowest
              << ",\"state\":" << player.status() << "}\n";
    return 0;
  }
  if (!o.capture.empty()) {
    if (o.capture.has_parent_path())
      fs::create_directories(o.capture.parent_path());
    settle(player, o, o.time);
    player.capture(o.capture);
    std::cout << player.status() << '\n';
    return 0;
  }
  if (o.to <= o.from)
    throw std::invalid_argument("--to must be later than --from");
  fs::create_directories(o.sequence);
  settle(player, o, o.from);
  const unsigned total = unsigned(std::lround((o.to - o.from) * o.fps));
  // Frames between the pictures keep the motion of every history at about 60 steps a second.
  const unsigned between = std::max(1u, unsigned(std::lround(60 / o.fps)));
  for (unsigned i = 0; i < total; ++i) {
    for (unsigned k = i ? 1 : between; k <= between; ++k)
      player.frame(o.from + (double(i) - 1 + double(k) / between) / o.fps, float(1 / o.fps / between), o.width, o.height, o.pose, o.variant);
    char name[24];
    std::snprintf(name, sizeof name, "%05u.png", i);
    player.capture(o.sequence / name);
  }
  std::cout << player.status() << '\n';
  return 0;
}

struct Window {
  HWND handle = nullptr;
  std::array<bool, 256> held{};
  std::vector<unsigned> pressed;
  glm::vec2 look{0};
  POINT last{};
  bool drag = false, closing = false;
};
LRESULT CALLBACK events(HWND handle, UINT message, WPARAM key, LPARAM data) {
  auto *w = reinterpret_cast<Window *>(GetWindowLongPtrW(handle, GWLP_USERDATA));
  if (!w)
    return DefWindowProcW(handle, message, key, data);
  const POINT at{GET_X_LPARAM(data), GET_Y_LPARAM(data)};
  switch (message) {
  case WM_CLOSE: // Only set a flag. The device has to be destroyed before its window.
    w->closing = true;
    return 0;
  case WM_KEYDOWN:
    w->held[key & 255] = true;
    if (!(data & (LPARAM(1) << 30)))
      w->pressed.push_back(unsigned(key));
    return 0;
  case WM_KEYUP:
    w->held[key & 255] = false;
    return 0;
  case WM_LBUTTONDOWN:
    SetCapture(handle);
    w->drag = true, w->last = at;
    return 0;
  case WM_LBUTTONUP:
    ReleaseCapture();
    return 0;
  case WM_CAPTURECHANGED:
    w->drag = false;
    return 0;
  case WM_MOUSEMOVE:
    if (w->drag)
      w->look += glm::vec2(at.x - w->last.x, at.y - w->last.y) * .003f;
    w->last = at;
    return 0;
  case WM_KILLFOCUS:
    w->held.fill(false);
    return 0;
  case WM_ERASEBKGND:
    return 1;
  }
  return DefWindowProcW(handle, message, key, data);
}

int show(const Options &o) {
  Window window;
  WNDCLASSW type{};
  type.hInstance = GetModuleHandleW(nullptr);
  type.lpfnWndProc = events;
  type.lpszClassName = L"RaySynapseWorlds";
  type.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  if (!RegisterClassW(&type))
    throw std::runtime_error("Cannot register the window class");
  RECT rect{0, 0, LONG(o.width), LONG(o.height)};
  AdjustWindowRect(&rect, WS_OVERLAPPEDWINDOW, FALSE);
  window.handle = CreateWindowW(type.lpszClassName, L"RaySynapse", WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT,
                                rect.right - rect.left, rect.bottom - rect.top, nullptr, nullptr, type.hInstance, nullptr);
  if (!window.handle)
    throw std::runtime_error("Cannot create the window");
  SetWindowLongPtrW(window.handle, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(&window));
  struct Guard { // Declared before the player, so the device is destroyed first.
    HWND handle;
    ~Guard() {
      SetWindowLongPtrW(handle, GWLP_USERDATA, 0);
      DestroyWindow(handle);
    }
  } guard{window.handle};
  Player player(o.world, configure(o, window.handle), directory() / "content", o.tier);
  ShowWindow(window.handle, SW_SHOW);

  double t = o.time;
  bool paused = false, flying = false;
  Pose pose;
  float yaw = 0, pitch = 0;
  auto previous = Clock::now(), rated = previous;
  unsigned frames = 0;
  while (!window.closing) {
    MSG message{};
    while (PeekMessageW(&message, nullptr, 0, 0, PM_REMOVE)) {
      TranslateMessage(&message);
      DispatchMessageW(&message);
    }
    GetClientRect(window.handle, &rect);
    const auto width = unsigned(std::clamp(rect.right, 0L, LONG(maxExtent))), height = unsigned(std::clamp(rect.bottom, 0L, LONG(maxExtent)));
    const auto now = Clock::now();
    const float dt = std::min(.1f, std::chrono::duration<float>(now - previous).count());
    previous = now;
    if (IsIconic(window.handle) || width < minExtent || height < minExtent) {
      WaitMessage();
      continue;
    }
    for (const unsigned key : std::exchange(window.pressed, {})) {
      if (key == VK_ESCAPE) window.closing = true;
      else if (key == VK_SPACE) paused = !paused;
      else if (key == 'R') t = 0;
      else if (key >= '1' && key <= '3') player.select(Tier(key - '1'));
      else if (key == VK_OEM_3 && (flying = !flying)) {
        pose = player.get().shot(wrap(t), float(width) / float(height), o.variant);
        const auto way = glm::normalize(pose.target - pose.eye);
        yaw = std::atan2(way.x, -way.z), pitch = std::asin(way.y);
      }
    }
    const auto axis = [&](int plus, int minus) { return float(window.held[plus]) - float(window.held[minus]); };
    float seconds = paused ? 0.f : dt;
    if (const float scrub = axis(VK_RIGHT, VK_LEFT); scrub != 0)
      seconds = 2 * scrub * dt;
    t = wrap(t + seconds);
    yaw += window.look.x, pitch = std::clamp(pitch - window.look.y, -1.54f, 1.54f);
    window.look = {0, 0};
    if (flying) {
      const glm::vec3 way(std::sin(yaw) * std::cos(pitch), std::sin(pitch), -std::cos(yaw) * std::cos(pitch));
      const float step = pose.speed * dt * (window.held[VK_SHIFT] ? 3.f : 1.f);
      pose.eye += step * (way * axis('W', 'S') + glm::vec3(std::cos(yaw), 0, std::sin(yaw)) * axis('D', 'A') + glm::vec3(0, axis('E', 'Q'), 0));
      pose.target = pose.eye + way;
    }
    player.frame(t, seconds, width, height, flying ? std::optional(pose) : o.pose, o.variant);
    ++frames;
    if (const double elapsed = std::chrono::duration<double>(now - rated).count(); elapsed >= .5) {
      char title[160];
      std::snprintf(title, sizeof title, "%s  |  %.2f s  |  %s  |  %.0f fps", o.world.c_str(), t,
                    tierNames[unsigned(player.tier())].data(), frames / elapsed);
      SetWindowTextW(window.handle, widen(title).c_str());
      frames = 0, rated = now;
    }
  }
  return 0;
}
} // namespace host

int wmain(int argc, wchar_t **argv) {
  bool interactive = false;
  try {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    const std::vector<std::wstring> args(argv + std::min(argc, 1), argv + argc);
    const auto options = host::parse(args);
    if (options.help) {
      std::cout << host::usage;
      return 0;
    }
    interactive = !options.smoke && options.capture.empty() && options.sequence.empty() && options.author.empty();
    return interactive ? host::show(options) : host::offscreen(options);
  } catch (const std::exception &e) {
    std::cerr << e.what() << '\n';
    if (interactive)
      MessageBoxW(nullptr, (host::widen(e.what()) + L"\n\nRun worlds.exe --help for options.").c_str(), L"RaySynapse", MB_OK | MB_ICONERROR);
    return 1;
  }
}
#endif
