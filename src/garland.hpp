#pragma once
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/render/Context.hpp>

// Drape garland hung on the focused window.
namespace Garland {
    void initConfig(HANDLE handle);
    void initGL(GLuint program);
    void exitGL();

    // Advance animation and damage what changed. Returns ms until the next tick is wanted.
    int  tick(float time, bool enabled, bool awake);
    // Called right after each window is rendered.
    void onPostWindow(Render::CRenderContext& ctx, PHLMONITOR monitor, float time);
}
