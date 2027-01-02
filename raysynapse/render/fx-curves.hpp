#pragma once

#include <glm/glm.hpp>

#include <algorithm>
#include <array>
#include <cstdint>
#include <span>
#include <stdexcept>

namespace raysynapse::render::fx {

struct LifetimeKey {
    float time = 0.f; // Age divided by lifetime.
    float scale = 1.f;
    glm::vec4 color{1.f}; // Linear RGB, straight alpha.
};

struct Appearance {
    float radius;
    glm::vec4 color;
};

// Curves can also style unowned bursts or state from a different simulation.
class LifetimeCurve {
  public:
    static constexpr std::uint32_t maxKeys = 16;

    void set(std::span<const LifetimeKey> keys) {
        if (keys.size() > maxKeys)
            throw std::invalid_argument("fx.curve supports at most 16 keys");
        float previous = -1.f;
        for (const auto& k : keys) {
            if (!(k.time >= 0.f && k.time <= 1.f && k.time > previous))
                throw std::invalid_argument("fx.curve.time must increase strictly in [0,1]");
            if (!(k.scale >= 0.f && k.scale <= 1024.f))
                throw std::invalid_argument("fx.curve.scale must be in [0,1024]");
            if (!(glm::all(glm::greaterThanEqual(k.color, glm::vec4(0))) &&
                  glm::all(glm::lessThanEqual(k.color, glm::vec4(65504, 65504, 65504, 1)))))
                throw std::invalid_argument("fx.curve.color needs RGB in [0,65504], alpha in [0,1]");
            previous = k.time;
        }
        std::copy(keys.begin(), keys.end(), keys_.begin());
        count_ = static_cast<std::uint32_t>(keys.size());
    }

    [[nodiscard]] Appearance sample(float time, float radius = 1.f) const {
        if (!(time >= 0.f && time <= 1.f && radius >= 0.f && radius <= 100.f))
            throw std::invalid_argument(
                "fx.curve.sample requires age fraction in [0,1] and radius in [0,100] m");
        if (!count_)
            return {radius, glm::vec4(1)};
        const auto at = [radius](const LifetimeKey& k) { return Appearance{radius * k.scale, k.color}; };
        if (time <= keys_[0].time)
            return at(keys_[0]);
        for (std::uint32_t i = 1; i < count_; ++i) {
            const auto& a = keys_[i - 1];
            const auto& b = keys_[i];
            if (time <= b.time) {
                const float f = (time - a.time) / (b.time - a.time);
                return {radius * glm::mix(a.scale, b.scale, f), glm::mix(a.color, b.color, f)};
            }
        }
        return at(keys_[count_ - 1]);
    }

  private:
    std::array<LifetimeKey, maxKeys> keys_{};
    std::uint32_t count_ = 0;
};

} // namespace raysynapse::render::fx
