# Tune values while playing

Name a few values, change them in the running game and keep what you like in a file. See [the console](../console.md).

```cpp
#include <raysynapse/render/console.hpp>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

struct Tuning {
    float jump = 4.5f, gravity = 9.81f;
    bool ghosts = true;

    raysynapse::render::Log log;
    raysynapse::render::Console console;

    explicit Tuning(const std::filesystem::path& file) {
        console.add("jump", jump, "Metres a second at the start", {0, 20});
        console.add("gravity", gravity, "Metres a second, each second", {0, 40});
        console.add("ghosts", ghosts, "Lets them out at night");
        console.command("keep", "Writes what has changed to a file", [this, file](raysynapse::render::Console::Words) {
            std::ofstream(file) << console.changes();
            return std::string("Kept");
        });
        log.start(), console.start();
        // What was kept last time.
        std::ifstream kept(file);
        const std::string lines(std::istreambuf_iterator<char>(kept), {});
        bool good = true;
        const auto answer = console.run(lines, &good);
        if (!good)
            raysynapse::render::writeLog(raysynapse::render::LogLevel::warning, "tuning", answer);
    }
};
```

## What you should see

`jump 6` changes the next jump. After `keep`, the file has the line `jump 6`, and the game starts with it. Copy good values into the code and delete the file.

## Likely mistakes

- **The value has no effect**: the game copied it at the start. Read the variable where it is used.
- **An old file complains**: a setting got another name. The log says which.
- **Nothing is kept in a browser**: its files go when the page closes. Use the [settings](../saving.md) there.
