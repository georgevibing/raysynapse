#pragma once

namespace engine::physics::detail {
bool goFirst(); // This thread runs before those of other programs from now on. False where the system does not let it.

// The same for the thread that asks for a step, and only until it is done. Raised threads alone are not enough: a step
// waits for them several times, and each time its caller would queue behind whatever else runs.
class First {
  public:
    explicit First(bool wanted);
    ~First();
    First(const First&) = delete;
    First& operator=(const First&) = delete;

  private:
    [[maybe_unused]] int was = 0; // Only Windows uses these.
    [[maybe_unused]] bool raised = false;
};
} // namespace engine::physics::detail
