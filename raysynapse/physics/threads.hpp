#pragma once

namespace raysynapse::physics::detail {
bool goFirst(); // Raises the priority of the calling thread. Returns false when the system refuses.

// Raises the priority of the calling thread for its lifetime. The caller waits for the workers several times per step,
// so without this it would be scheduled behind other programs each time.
class First {
  public:
    explicit First(bool wanted);
    ~First();
    First(const First&) = delete;
    First& operator=(const First&) = delete;

  private:
    [[maybe_unused]] int was = 0; // Used on Windows only.
    [[maybe_unused]] bool raised = false;
};
} // namespace raysynapse::physics::detail
