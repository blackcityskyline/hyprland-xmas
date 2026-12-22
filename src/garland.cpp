#include "garland.hpp"
#include "garland_geom.hpp"

#include <array>
#include <chrono>

#include <GLES3/gl32.h>

#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/config/values/types/IntValue.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/WindowRenderPresentation.hpp>
#include <hyprland/src/render/pass/PassElement.hpp>

using Render::GL::g_pHyprOpenGL;

namespace {

    struct {
        SP<Config::Values::CBoolValue>  enabled;
        SP<Config::Values::CFloatValue> slack, density, glow;
        SP<Config::Values::CIntValue>   wire, seed, fps;
    } g_cfg;

    struct {
        GLuint                   program = 0, vao = 0, vbo = 0;
        Geom::CDrape             drape;
        std::vector<Geom::SPrim> prims;
        std::vector<CBox>        damaged; // what the last frame covered, global logical
        PHLWINDOWREF             window;
        CBox                     box; // window box the garland was drawn for
        std::array<float, 6>     params{};
        float                    litAt = 0, lastLights = -1, lastPhysics = 0;
        bool                     moving = false;
    } g;

    CBox windowBox(PHLWINDOW w) {
        const auto pres = w->presentation().renderPresentation();
        const auto pos  = w->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT) + pres.workspaceOffset + pres.floatingOffset;
        const auto size = w->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        return CBox{pos.x, pos.y, size.x, size.y};
    }

    // The garland follows the compositor's borders: no border, no garland.
    bool eligible(PHLWINDOW w) {
        return w && w->mapped() && !w->isHidden() && w->presentation().borderSize() > 0 &&
            Fullscreen::controller()->getFullscreenModes(w).internal != Fullscreen::FSMODE_FULLSCREEN;
    }

    // Covering boxes for the given primitives. The compositor redraws every surface once per
    // damage rect, so a few big boxes are far cheaper than many small ones.
    std::vector<CBox> cover(const Vector2D& origin, bool lightsOnly) {
        struct SBounds {
            float x1 = 1e9F, y1 = 1e9F, x2 = -1e9F, y2 = -1e9F;
        };
        std::vector<CBox> out;
        const auto        grow = [](SBounds& b, const Geom::SPrim& p) {
            const float r = p.radius + 2;
            b.x1          = std::min(b.x1, std::min(p.ax, p.bx) - r);
            b.y1          = std::min(b.y1, std::min(p.ay, p.by) - r);
            b.x2          = std::max(b.x2, std::max(p.ax, p.bx) + r);
            b.y2          = std::max(b.y2, std::max(p.ay, p.by) + r);
        };
        const auto push = [&](const SBounds& b) {
            if (b.x2 > b.x1)
                out.emplace_back(origin.x + b.x1, origin.y + b.y1, b.x2 - b.x1, b.y2 - b.y1);
        };

        if (lightsOnly) { // three boxes: along the top, down the left side, down the right side
            std::array<SBounds, 3> zones;
            for (const auto& p : g.prims) {
                const int kind = static_cast<int>(p.kind);
                if (kind == Geom::GLOW || kind == Geom::BULB)
                    grow(zones[p.ay < 90 ? 0 : p.ax < g.box.w / 2 ? 1 : 2], p);
            }
            for (const auto& zone : zones)
                push(zone);
            return out;
        }

        // The wire itself moved: follow it closely, this only happens while it swings.
        SBounds run;
        int     n = 0;
        for (const auto& p : g.prims) {
            grow(run, p);
            if (++n == 24) {
                push(run);
                run = {};
                n   = 0;
            }
        }
        push(run);
        return out;
    }

    void damage(const std::vector<CBox>& boxes) {
        for (const auto& box : boxes)
            g_pHyprRenderer->damageBox(box);
    }

    void drop() {
        damage(g.damaged);
        g.damaged.clear();
        g.prims.clear();
        g.window.reset();
        g.moving = false;
    }

    void pointAttributes(size_t first) {
        const auto base = first * sizeof(Geom::SPrim);
        const auto at   = [base](size_t off) { return reinterpret_cast<void*>(base + off); };
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(Geom::SPrim), at(offsetof(Geom::SPrim, ax)));
        glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(Geom::SPrim), at(offsetof(Geom::SPrim, radius)));
        glVertexAttribPointer(2, 4, GL_FLOAT, GL_FALSE, sizeof(Geom::SPrim), at(offsetof(Geom::SPrim, r)));
    }

    class CGarlandPassElement : public IPassElement {
      public:
        std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
            const auto mon = ctx.m_data.pMonitor.lock();
            const auto win = g.window.lock();
            if (!mon || !win || g.prims.empty())
                return {};

            const auto  live   = windowBox(win);
            const float scale  = mon->m_scale;
            const float ox     = (live.x - mon->m_position.x) * scale;
            const float oy     = (live.y - mon->m_position.y) * scale;

            // Same rule as the snow: translucent pixels may only be drawn inside damage.
            static std::vector<Geom::SPrim> instances;
            struct SBatch {
                pixman_box32_t rect;
                size_t         first, count;
            };
            static std::vector<SBatch> batches;
            instances.clear();
            batches.clear();

            for (const auto& rect : ctx.m_data.damage.getRects()) {
                const size_t first = instances.size();
                for (const auto& p : g.prims) {
                    const float r = p.radius + 1;
                    if (ox + (std::max(p.ax, p.bx) + r) * scale > rect.x1 && ox + (std::min(p.ax, p.bx) - r) * scale < rect.x2 &&
                        oy + (std::max(p.ay, p.by) + r) * scale > rect.y1 && oy + (std::min(p.ay, p.by) - r) * scale < rect.y2)
                        instances.push_back(p);
                }
                if (instances.size() > first)
                    batches.push_back({rect, first, instances.size() - first});
            }
            if (batches.empty())
                return {};

            GLint prevProgram = 0, prevVao = 0, prevBuffer = 0;
            glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
            glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuffer);

            g_pHyprOpenGL->blend(true);
            glUseProgram(g.program);
            glBindVertexArray(g.vao);
            glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
            glBufferData(GL_ARRAY_BUFFER, instances.size() * sizeof(Geom::SPrim), instances.data(), GL_STREAM_DRAW);
            glUniform2f(glGetUniformLocation(g.program, "uRes"), mon->m_pixelSize.x, mon->m_pixelSize.y);
            glUniform2f(glGetUniformLocation(g.program, "uOrigin"), ox, oy);
            glUniform1f(glGetUniformLocation(g.program, "uScale"), scale);

            for (const auto& batch : batches) {
                g_pHyprOpenGL->scissor(ctx, &batch.rect);
                pointAttributes(batch.first);
                glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, batch.count);
            }
            g_pHyprOpenGL->disableScissor();

            glBindVertexArray(prevVao);
            glBindBuffer(GL_ARRAY_BUFFER, prevBuffer);
            glUseProgram(prevProgram);
            return {};
        }

        bool needsLiveBlur(Render::CRenderContext&) override {
            return false;
        }
        bool needsPrecomputeBlur(Render::CRenderContext&) override {
            return false;
        }
        const char* passName() override {
            return "CXmasGarlandPassElement";
        }
        ePassElementType type() override {
            return EK_CUSTOM;
        }
        std::optional<CBox> boundingBox(Render::CRenderContext& ctx) override {
            const auto mon = ctx.m_data.pMonitor.lock();
            if (!mon)
                return std::nullopt;
            return CBox{{}, mon->m_size};
        }
    };
}

namespace Garland {

    void initConfig(HANDLE handle) {
        using namespace Config::Values;
        const auto add = [handle](SP<IValue> v) { HyprlandAPI::addConfigValueV2(handle, v); };
        add(g_cfg.enabled = makeShared<CBoolValue>("plugin:xmas:garland", "garland on the focused window", true));
        add(g_cfg.slack = makeShared<CFloatValue>("plugin:xmas:garland_slack", "wire slack", 0.5F, SFloatValueOptions{.min = 0.F, .max = 1.F}));
        add(g_cfg.density = makeShared<CFloatValue>("plugin:xmas:garland_density", "light density", 1.F, SFloatValueOptions{.min = 0.5F, .max = 1.8F}));
        add(g_cfg.glow = makeShared<CFloatValue>("plugin:xmas:garland_glow", "halo strength", 0.55F, SFloatValueOptions{.min = 0.F, .max = 1.F}));
        add(g_cfg.wire = makeShared<CIntValue>("plugin:xmas:garland_wire", "0 copper, 1 dark green", 0, SIntValueOptions{.min = 0, .max = 1}));
        add(g_cfg.seed = makeShared<CIntValue>("plugin:xmas:garland_seed", "rehang variant", 3, SIntValueOptions{.min = 0, .max = 9999}));
        add(g_cfg.fps = makeShared<CIntValue>("plugin:xmas:garland_fps", "light animation rate", 15, SIntValueOptions{.min = 5, .max = 60}));
    }

    void initGL(GLuint program) {
        g.program     = program;
        GLint prevVao = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGenVertexArrays(1, &g.vao);
        glGenBuffers(1, &g.vbo);
        glBindVertexArray(g.vao);
        for (GLuint i = 0; i < 3; ++i) {
            glEnableVertexAttribArray(i);
            glVertexAttribDivisor(i, 1);
        }
        glBindVertexArray(prevVao);
    }

    void exitGL() {
        glDeleteProgram(g.program);
        glDeleteVertexArrays(1, &g.vao);
        glDeleteBuffers(1, &g.vbo);
    }

    int tick(float time, bool enabled) {
        const auto win = Desktop::focusState()->window();
        if (!enabled || !g_cfg.enabled->value() || !eligible(win)) {
            if (!g.damaged.empty())
                drop();
            return 250;
        }

        const auto                 box = windowBox(win);
        const std::array<float, 6> params{g_cfg.slack->value(), g_cfg.density->value(), g_cfg.glow->value(),
                                          static_cast<float>(g_cfg.wire->value()), static_cast<float>(g_cfg.seed->value()), 1.F};

        const bool focusChanged = g.window.lock() != win;
        const bool resized      = std::abs(box.w - g.box.w) > 0.5 || std::abs(box.h - g.box.h) > 0.5;
        const bool moved        = std::abs(box.x - g.box.x) > 0.5 || std::abs(box.y - g.box.y) > 0.5;
        const bool rebuild      = focusChanged || resized || params != g.params;

        if (rebuild) {
            const Geom::SParams p{static_cast<float>(box.w), static_cast<float>(box.h), params[0], params[1], params[2],
                                  static_cast<int>(params[3]), static_cast<int>(params[4])};
            g.drape.build(p, focusChanged);
            if (focusChanged) {
                g.litAt  = time;
                g.moving = true;
            }
            g.lastPhysics = time;
        }
        g.window = win;
        g.box    = box;
        g.params = params;

        if (g.moving && time - g.lastPhysics >= 1.F / 30.F) {
            g.lastPhysics = time;
            g.moving      = g.drape.step() > 0.08F;
        }

        const bool  igniting = time - g.litAt < g.drape.igniteSeconds();
        const float fps      = g.moving || igniting ? 30.F : static_cast<float>(g_cfg.fps->value());
        const bool  shifted  = rebuild || moved || g.moving;

        if (shifted || time - g.lastLights >= 1.F / fps - 0.004F) {
            g.lastLights = time;
            g.drape.emit(g.prims, time, time - g.litAt);
            const Vector2D origin{box.x, box.y};
            if (shifted) {
                damage(g.damaged);
                g.damaged = cover(origin, false);
                damage(g.damaged);
            } else
                damage(cover(origin, true)); // the wire is still, only the lights change
        }
        return static_cast<int>(1000.F / fps);
    }

    void onPostWindow(Render::CRenderContext& ctx, PHLMONITOR monitor, float time) {
        const auto win = g.window.lock();
        if (!monitor || !win || g.prims.empty() || ctx.m_data.currentWindow.lock() != win || !eligible(win))
            return;
        ctx.m_pass.add(makeUnique<CGarlandPassElement>());
    }
}
