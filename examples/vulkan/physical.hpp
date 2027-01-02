// SPDX-License-Identifier: MIT
#pragma once

#include "../model-viewer/scene_view.hpp"
#include <raysynapse/device/pipeline.hpp>

#ifndef VULKAN_OFFSCREEN
#include <SDL3/SDL.h>
#ifdef __ANDROID__
#include "thermal.hpp"
#endif
#endif

namespace cosmos {
namespace gpu = raysynapse::gpu;
namespace render = raysynapse::render;

class Physical {
  public:
    Physical(const render::Scene& scene, bool low)
        : bounds(model_viewer::computeModelBounds(scene)), requestedLow(low) {}

    gpu::Quality quality() {
        const auto first = profile();
        return {.shadowResolution = first.shadowResolution,
                .photometric = true,
                .virtualGeometry = 0,
                .occlusionCulling = false,
                .alternateRaster = first == standard ? economy : standard};
    }

    void draw(gpu::Pipeline& pipeline, const gpu::Config& config) {
        const auto aspect = float(config.width) / float(config.height);
#ifndef VULKAN_OFFSCREEN
        const auto start = SDL_GetTicksNS();
        const float seconds = previous ? float(start - previous) * 1e-9f : 0.f;
        previous = start;
        const auto* held = SDL_GetKeyboardState(nullptr);
        camera.stepNative(seconds, bounds, float(held[SDL_SCANCODE_D]) - held[SDL_SCANCODE_A],
                          float(held[SDL_SCANCODE_E]) - held[SDL_SCANCODE_Q],
                          float(held[SDL_SCANCODE_W]) - held[SDL_SCANCODE_S] + travel,
                          held[SDL_SCANCODE_LSHIFT], held[SDL_SCANCODE_LCTRL]);
        const auto desired = profile();
        if (desired != pipeline.rasterProfile()) {
            if (!pipeline.selectRaster(desired))
                throw std::runtime_error("The requested Vulkan raster profile was not prepared");
            SDL_Log("Pocket Cosmos shadow side %u, thermal limit %s", desired.shadowResolution,
                    thermalLow ? "active" : "inactive");
        }
#endif
        const auto light = model_viewer::computeLightSetup(bounds, camera.lightAzimuth);
        const auto sun = model_viewer::computeShadowSetup(bounds, pipeline.rasterProfile().shadowResolution);
        gpu::Lighting lighting;
        lighting.clear = light.clear;
        lighting.ambient = light.ambient;
        lighting.exposure = light.exposure;
        lighting.direction = light.direction;
        lighting.radiance = light.radiance;
        lighting.pointPosition = light.pointPosition;
        lighting.pointIntensity = light.pointIntensity;
        gpu::Effects effects;
        effects.center = sun.center;
        effects.extent = sun.extent;
        effects.bias = sun.bias;
        effects.penumbra = sun.penumbra;
        effects.indirect = effects.reflections = effects.feedback = effects.bounceRadius = 0.f;
        effects.samples = 1;
        pipeline.draw({.camera = camera.currentNativePerspective(bounds, aspect),
                       .width = config.width,
                       .height = config.height},
                      lighting, effects);
#ifndef VULKAN_OFFSCREEN
        const auto budget = 1'000'000'000ull / (desired == economy ? 30u : 60u);
        const auto elapsed = SDL_GetTicksNS() - start;
        if (elapsed < budget)
            SDL_DelayNS(budget - elapsed);
#endif
    }

#ifndef VULKAN_OFFSCREEN
    void clearInput() {
        travel = 0;
        finger = 0;
        previous = 0;
    }

    void input(const SDL_Event& event, float aspect) {
        if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
            switch (event.key.scancode) {
            case SDL_SCANCODE_GRAVE:
                camera.toggleNativeFlight(bounds, aspect);
                break;
            case SDL_SCANCODE_R:
                camera.resetAll();
                break;
            case SDL_SCANCODE_1:
                requestedLow = true;
                break;
            case SDL_SCANCODE_2:
                requestedLow = false;
                break;
            default:
                break;
            }
        } else if (event.type == SDL_EVENT_MOUSE_MOTION && event.motion.which != SDL_TOUCH_MOUSEID) {
            if (event.motion.state & SDL_BUTTON_LMASK)
                drag(event.motion.xrel, event.motion.yrel);
            if (event.motion.state & SDL_BUTTON_RMASK)
                camera.dragLight(event.motion.xrel);
        } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
            camera.adjustZoom(event.wheel.y);
        } else if (event.type == SDL_EVENT_FINGER_DOWN && !finger) {
            finger = event.tfinger.fingerID;
            edge = event.tfinger.x > .8f;
            origin = event.tfinger.y;
            if (event.tfinger.x < .12f && origin < .12f)
                camera.toggleNativeFlight(bounds, aspect);
        } else if (event.type == SDL_EVENT_FINGER_MOTION && finger == event.tfinger.fingerID) {
            if (!edge)
                drag(event.tfinger.dx * 720.f, event.tfinger.dy * 720.f);
            else if (camera.isFlying())
                travel = std::clamp((origin - event.tfinger.y) * 5.f, -1.f, 1.f);
            else
                camera.adjustZoom(-event.tfinger.dy * 10.f);
        } else if (((event.type == SDL_EVENT_FINGER_UP || event.type == SDL_EVENT_FINGER_CANCELED) &&
                    finger == event.tfinger.fingerID) ||
                   event.type == SDL_EVENT_WINDOW_FOCUS_LOST) {
            clearInput();
        }
    }
#endif

  private:
    static constexpr gpu::RasterProfile standard{1, 512}, economy{1, 256};
    model_viewer::ModelBounds bounds;
    model_viewer::CameraController camera;
    bool requestedLow{}, thermalLow{};
#ifndef VULKAN_OFFSCREEN
    Uint64 previous{};
    SDL_FingerID finger{};
    bool edge{};
    float origin{}, travel{};
    void drag(float x, float y) {
        if (camera.isFlying())
            camera.lookFlight(x, y);
        else
            camera.orbitDrag(x, y);
    }
#ifdef __ANDROID__
    Thermal thermal;
#endif
#endif
    gpu::RasterProfile profile() {
#ifdef __ANDROID__
        thermalLow = thermal.limited();
#endif
        return requestedLow || thermalLow ? economy : standard;
    }
};
} // namespace cosmos
