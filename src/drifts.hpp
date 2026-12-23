#pragma once
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/render/Context.hpp>

#include <array>
#include <vector>
#include <string>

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
    bool land(float x, float y0, float y1, float radius, float depth);
    // Settling flakes and airborne snow on this monitor, drawn like flakes.
    void lumps(PHLMONITOR monitor, int stage, std::vector<SInstance>& out);
    // Config shared by other snow surfaces.
    float maxHeight();
    float rate();
    bool enabled();
    std::string place(); // "window" or "screen"
    void  spawnLump(float x, float y, float height, int stage = 0);

    // Colour and opacity of lying snow, shared by all drift shaders.
    std::array<float, 4> snowColor();
    std::array<float, 3> shadeColor();
    float                ambient(); // how much snow takes the light of what lies under it

    void onPreWindows();
    void onPostWindow(Render::CRenderContext& ctx, PHLMONITOR monitor);
}
