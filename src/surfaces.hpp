#pragma once
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/render/Context.hpp>

#include <hyprland/src/SharedDefs.hpp>

// Snow on wallpaper foreground contours and (optionally) Wayland layers.
namespace Surfaces {
    void initConfig(HANDLE handle);
    void initGL(GLuint program, GLuint patchProgram, GLuint filmProgram);
    void exitGL();

    void step(float dt, const Vector2D& cursor);
    void clear();
    bool land(float x, float y0, float y1, float radius);
    void onStage(eRenderStage stage, Render::CRenderContext& ctx, PHLMONITOR monitor);
}
