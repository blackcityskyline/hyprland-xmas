#pragma once
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/render/Context.hpp>

#include <cstdint>
#include <functional>

// Points of light catching on lying snow. They live for under a second, and only
// their own few pixels are repainted.
namespace Glints {
    void initConfig(HANDLE handle);
    void initGL(GLuint program);
    void exitGL();

    // Now and then light a point on `length` px of snow. `sample` picks a global
    // logical point inside the snow, or returns false if it hit a bare spot.
    void sprinkle(uint64_t owner, float length, float dt, const std::function<bool(float& x, float& y)>& sample);
    void step(float dt);
    // The snow under them is gone: all of an owner's, or those within `radius` of x.
    void forget(uint64_t owner);
    void forget(uint64_t owner, float x, float radius);
    void clear();

    // Call from the owner's pass element, after its snow. `offset` is the workspace slide, logical.
    void draw(Render::CRenderContext& ctx, PHLMONITOR monitor, uint64_t owner, const Vector2D& offset = {});
}
