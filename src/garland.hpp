#pragma once
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/render/Context.hpp>

// One garland over the tiled windows of a workspace.
namespace Garland {
    void initConfig(HANDLE handle);
    void initGL(GLuint program);
    void exitGL();

    // Advance animation and damage what changed. Returns ms until the next tick is wanted.
    int  tick(float time, bool enabled);
    // Render hooks: the garland goes right above the last tiled window, below popups and floating ones.
    void onPreWindows();
    void onPostWindow(Render::CRenderContext& ctx, PHLMONITOR monitor);
    void onPostWindows(Render::CRenderContext& ctx, PHLMONITOR monitor);
}
