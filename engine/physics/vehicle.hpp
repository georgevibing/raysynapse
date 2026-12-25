#pragma once
// Cars, trucks, motorcycles, tanks and trailers: a body that rolls on springs, with an engine, gears and brakes.
//
//     engine::physics::VehicleSettings s;
//     s.axle({.at = {.8f, .35f, 1.4f}, .steer = .6f});  // The left front wheel. The right one mirrors it.
//     s.axle({.at = {.8f, .35f, -1.3f}, .drive = 1, .hold = 1});
//     engine::physics::Vehicle car(world, body, s);     // `body` is any moving body: a hull of the model.
//
//     car.drive(throttle, steer);                       // -1 to 1. Back brakes first, and then reverses.
//     for (int i = 0; i < 4; ++i)
//         stage.move(wheels[i], car.wheel(i).pose.matrix());
//
// The front of a vehicle is +z of its body, up is +y and its left is +x, as in a glTF file.

#include "physics.hpp"

#include <vector>

namespace engine::physics {
struct Wheel {
    glm::vec3 at{0};      // The middle of the wheel when the vehicle stands, as the body sees it.
    float radius = .35f, width = .22f;
    float steer = 0;      // Radians it turns to each side. Below 0 it turns the other way, as rear wheels do.
    float drive = 0;      // Its part of the engine. 1 and 1 share it evenly. 0 only rolls.
    float brake = 1;      // Factor. 1 can just make it slide.
    float hold = 0;       // The same for the handbrake.
    float grip = 1;       // Factor. 1 holds as much as the wheel carries, on a ground with the usual friction of .6.
    float travel = .25f;  // Metres it moves up and down.
    float spring = 1.7f;  // Bounces a second. Lower is softer.
    float damping = .5f;  // 0 bounces on, 1 not at all.
    float rake = 0;       // Radians that a fork leans back.
};
struct VehicleSettings {
    enum class Type : std::uint8_t {
        car,    // Two or more wheels side by side. Trucks, buggies and trailers too.
        bike,   // One behind the other. It leans into curves and does not fall over.
        tracks, // Wheels with an x above 0 are in the left track, the others in the right one. It turns on the spot.
    };
    Type type = Type::car;
    std::vector<Wheel> wheels{};
    // Adds this wheel and its mirror image on the other side.
    VehicleSettings& axle(const Wheel& left) {
        wheels.push_back(left);
        wheels.push_back(left);
        wheels.back().at.x = -left.at.x;
        return *this;
    }
    float torque = 0;        // Newton metres at best. 0 fits the weight: 100 km/h in about eight seconds.
    float idle = 1000, most = 6500; // Turns a minute.
    std::vector<float> gears{2.66f, 1.78f, 1.3f, 1, .74f};
    float reverse = 2.9f, axleRatio = 3.42f;
    float shift = .3f;       // Seconds between two gears.
    float drag = .4f;        // Of the air. Newtons at one metre a second, and with its square. It decides the top speed.
    float down = 0;          // The same downwards. Wings press a race car onto the road.
    float sway = 1;          // How much the wheels of an axle hold each other level. 0 leans more in curves.
    float steering = 5;      // How fast the wheels turn: whole ways in a second.
    bool help = true;        // Turns less at speed, and keeps wheels from spinning and locking.
    float lean = .8f;        // Radians a bike leans at most.
    float tilt = 3.15f;      // Radians it can tip over at most. Above half a turn it can lie on its roof.
    Layers roads{};          // What the wheels stand on. They roll through the rest, as through people who lie there.
    std::optional<glm::vec3> centre{}; // Of the weight, as the body sees it. Without it, low between the wheels.
};

class Vehicle {
  public:
    // The body must be a moving one, and goes on being yours. Weight, layer and contacts are its own. Throws
    // std::invalid_argument for wheels that cannot be.
    Vehicle(World& world, Body body, const VehicleSettings& settings);
    ~Vehicle(); // Before or after the world. The body stays.
    Vehicle(Vehicle&&) noexcept;
    Vehicle& operator=(Vehicle&&) noexcept;

    // What the driver does. It stays until you say something else.
    // `throttle` and `steer` go from -1 to 1, and 1 steers to the right. The others from 0 to 1.
    void drive(float throttle, float steer, float brake = 0, float handbrake = 0);
    // 1 is the first gear, 0 idles and -1 is reverse. From then on you shift. Nothing gives the gearbox back.
    void gear(std::optional<int> gear);

    struct WheelState {
        Pose pose;            // To draw, in the world. The axis of the wheel is x. Glides between steps.
        bool touches = false; // Something is below it.
        glm::vec3 at{0}, normal{0, 1, 0}; // There.
        Body ground{};
        Id material{};        // Of the ground, for sound and dust.
        float slip = 0;       // How much it spins or locks: 0 rolls, 1 slides. Tracks have none.
        float slide = 0;      // Radians between where it points and where it goes.
        float load = 0;       // Newtons it carries.
        float spin = 0;       // Radians a second.
    };
    [[nodiscard]] unsigned wheels() const;
    [[nodiscard]] WheelState wheel(unsigned index) const; // An empty one past the last.
    [[nodiscard]] float speed() const;  // Metres a second, forwards.
    [[nodiscard]] float turns() const;  // Of the engine in a minute, for its sound.
    [[nodiscard]] int gear() const;
    [[nodiscard]] float throttle() const; // What the engine gets, after help.
    [[nodiscard]] bool grounded() const;  // At least one wheel touches.
    [[nodiscard]] bool toppled() const;   // Lies on its side or roof and hardly moves.
    void right();                         // Puts it on its wheels where it is.
    [[nodiscard]] Body body() const;
    [[nodiscard]] const VehicleSettings& settings() const;
    void settings(const VehicleSettings& settings); // At any time, with the same number of wheels.
    // Its wheels, green while they roll and red while they slide, what each one carries, and speed, gear and engine in words.
    void draw(render::DebugDraw& draws, const Picture& picture = {}) const;

  private:
    struct Rig;
    std::unique_ptr<Rig> rig;
};
} // namespace engine::physics
