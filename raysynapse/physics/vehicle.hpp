#pragma once
// Wheeled and tracked vehicles: suspension, engine, gearbox and brakes on a dynamic body.
//
//     raysynapse::physics::VehicleSettings s;
//     s.axle({.at = {.8f, .35f, 1.4f}, .steer = .6f});  // Front left wheel, mirrored to the right.
//     s.axle({.at = {.8f, .35f, -1.3f}, .drive = 1, .hold = 1});
//     raysynapse::physics::Vehicle car(world, body, s);     // `body` is any moving body: a hull of the model.
//
//     car.drive(throttle, steer);                       // -1 to 1. Negative throttle brakes first, then reverses.
//     for (int i = 0; i < 4; ++i)
//         stage.move(wheels[i], car.wheel(i).pose.matrix());
//
// The front of a vehicle is +z of its body, up is +y and its left is +x, as in a glTF file.

#include "physics.hpp"

#include <vector>

namespace raysynapse::physics {
struct Wheel {
    glm::vec3 at{0};      // Centre of the wheel at rest, in the space of the body.
    float radius = .35f, width = .22f;
    float steer = 0;      // Maximum steering angle, radians. Negative values steer in the opposite direction, for rear wheels.
    float drive = 0;      // Share of the engine torque, relative to the other wheels. 0 is not driven.
    float brake = 1;      // Factor on the brake torque. 1 is just enough to lock the wheel.
    float hold = 0;       // The same for the handbrake.
    float grip = 1;       // Factor on the tyre friction. 1 is a friction coefficient of about 1 on ground with the default friction of 0.6.
    float travel = .25f;  // Suspension travel, m.
    float spring = 1.7f;  // Natural frequency of the suspension, Hz.
    float damping = .5f;  // Damping ratio of the suspension. 1 is critically damped.
    float rake = 0;       // Rake of a fork, radians. Positive values lean its top backwards.
};
struct VehicleSettings {
    enum class Type : std::uint8_t {
        car,    // Two or more wheels side by side. Also for trucks and trailers.
        bike,   // Wheels in one line. A controller leans and balances it.
        tracks, // Wheels with x above 0 belong to the left track, the others to the right one. Can turn in place.
    };
    Type type = Type::car;
    std::vector<Wheel> wheels{};
    // Adds a wheel and its mirror image at -x.
    VehicleSettings& axle(const Wheel& left) {
        wheels.push_back(left);
        wheels.push_back(left);
        wheels.back().at.x = -left.at.x;
        return *this;
    }
    float torque = 0;        // Maximum engine torque, N m. 0 derives it from the weight.
    float idle = 1000, most = 6500; // Engine speeds, revolutions per minute.
    std::vector<float> gears{2.66f, 1.78f, 1.3f, 1, .74f};
    float reverse = 2.9f, axleRatio = 3.42f;
    float shift = .3f;       // Time to change gears, s.
    float drag = .4f;        // Aerodynamic drag, N / (m/s)^2. Limits the top speed.
    float down = 0;          // Downforce, N / (m/s)^2.
    float sway = 1;          // Factor on the stiffness of the anti-roll bars. 0 disables them.
    float steering = 5;      // Rate of the steering input, full deflections per second.
    bool help = true;        // Driving aids: reduces the steering angle at speed and limits wheel spin and locking.
    float lean = .8f;        // Maximum lean angle of a bike, radians.
    float tilt = 3.15f;      // Maximum pitch and roll angle, radians. Values from pi do not limit it.
    Layers roads{};          // Layers that support the wheels. Wheels pass through all others.
    std::optional<glm::vec3> centre{}; // Centre of mass in the space of the body. The default is low between the wheels.
};

class Vehicle {
  public:
    // The body must be Motion::moving and stays owned by the caller, with its own mass, layer and contacts. Throws
    // std::invalid_argument for invalid wheels.
    Vehicle(World& world, Body body, const VehicleSettings& settings);
    ~Vehicle(); // May run before or after the destructor of the world. The body is not removed.
    Vehicle(Vehicle&&) noexcept;
    Vehicle& operator=(Vehicle&&) noexcept;

    // Driver input. It stays until the next call.
    // `throttle` and `steer` range from -1 to 1, with positive steering to the right. The others range from 0 to 1.
    void drive(float throttle, float steer, float brake = 0, float handbrake = 0);
    // Selects a gear: 1 is the first, 0 is neutral, -1 is reverse. An empty value returns to automatic shifting.
    void gear(std::optional<int> gear);

    struct WheelState {
        Pose pose;            // Pose for drawing in world space, interpolated between steps. The axis of the wheel is x.
        bool touches = false; // The wheel has ground contact.
        glm::vec3 at{0}, normal{0, 1, 0}; // Contact point and normal.
        Body ground{};
        Id material{};        // Material of the ground.
        float slip = 0;       // Longitudinal slip: 0 rolls, 1 slides. Always 0 for tracks.
        float slide = 0;      // Slip angle, radians. Always 0 for tracks.
        float load = 0;       // Suspension force, N.
        float spin = 0;       // Angular velocity, rad/s.
    };
    [[nodiscard]] unsigned wheels() const;
    [[nodiscard]] WheelState wheel(unsigned index) const; // Default values for an index out of range.
    [[nodiscard]] float speed() const;  // Forward speed, m/s.
    [[nodiscard]] float turns() const;  // Engine speed, revolutions per minute.
    [[nodiscard]] int gear() const;
    [[nodiscard]] float throttle() const; // Engine input after the driving aids.
    [[nodiscard]] bool grounded() const;  // At least one wheel has ground contact.
    [[nodiscard]] bool toppled() const;   // Lies on its side or roof with little motion.
    void right();                         // Turns the vehicle upright at its current position.
    [[nodiscard]] Body body() const;
    [[nodiscard]] const VehicleSettings& settings() const;
    void settings(const VehicleSettings& settings); // Can be called at any time. The number of wheels must not change.
    // Draws the wheels (green rolling, red sliding), their loads, and speed, gear and engine speed as text.
    void draw(render::DebugDraw& draws, const Picture& picture = {}) const;

  private:
    struct Rig;
    std::unique_ptr<Rig> rig;
};
} // namespace raysynapse::physics
