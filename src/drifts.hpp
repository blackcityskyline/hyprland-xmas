#pragma once
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/render/Context.hpp>

#include <vector>

#include "flake.hpp"

// Snow lying on the lower edges of windows.
namespace Drifts {
    void initConfig(HANDLE handle);
    void initGL(GLuint program);
    void exitGL();

    // Shed, shovel and let the lumps fall. `cursor` is global.
    void step(float dt, const Vector2D& cursor);
    void clear();
    // A flake moved from y0 to y1 (global). True if it came to rest on a drift.
    bool land(float x, float y0, float y1, float radius);
    // Falling lumps on this monitor, drawn like flakes.
    void lumps(PHLMONITOR monitor, int stage, std::vector<SInstance>& out);
    // Config shared by other snow surfaces.
    float maxHeight();
    float rate();
    void  spawnLump(float x, float y, float height, int stage = 0);

    void onPreWindows();
    void onPostWindow(Render::CRenderContext& ctx, PHLMONITOR monitor);
}
