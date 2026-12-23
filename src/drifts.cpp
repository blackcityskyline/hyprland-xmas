#include "drifts.hpp"
#include "pile.hpp"

#include <random>
#include <unordered_map>

#include <GLES3/gl32.h>

#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/desktop/state/WindowState.hpp>
#include <hyprland/src/desktop/view/window/Window.hpp>
#include <hyprland/src/desktop/view/window/WindowPresentation.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/WindowRenderPresentation.hpp>
#include <hyprland/src/render/pass/PassElement.hpp>
#include <hyprland/src/state/MonitorState.hpp>

using Render::GL::g_pHyprOpenGL;

namespace {

    struct {
        SP<Config::Values::CBoolValue>  enabled, shovel;
        SP<Config::Values::CFloatValue> max, rate;
    } g_cfg;

    struct SLedge {
        PHLWINDOWREF window;
        CPile        pile;
        CBox         box; // the window, global logical
        float        still   = 0;
        bool         visible = false;
        bool         dirty   = false;
        bool         drawn   = false; // in the frame being rendered
    };

    struct SLump {
        float x, y, vx, vy, radius, age;
        int   stage = 0;
    };

    // One stretch of a drift between two samples, monitor-independent: window-local logical px.
    struct SSegment {
        float x0, x1, base, h0, h1;
    };

    struct {
        GLuint                                  program = 0, vao = 0, vbo = 0;
        std::unordered_map<const void*, SLedge> ledges;
        std::vector<SLump>                      lumps;
        Vector2D                                cursor;
        std::mt19937                            rng{1224};
    } g;

    float random01() {
        return std::uniform_real_distribution<float>(0.F, 1.F)(g.rng);
    }

    CBox boxOf(PHLWINDOW w) {
        const auto pos  = w->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT) + w->presentation().renderPresentation().floatingOffset;
        const auto size = w->size(Desktop::View::IGeometric::GEOMETRIC_CURRENT);
        return {pos.x, pos.y, size.x, size.y};
    }

    // Where the drift of a ledge can be, for damage.
    CBox reachOf(const SLedge& l) {
        const float tall = l.pile.maxHeight() * 2 + 3;
        return {l.box.x - 2, l.box.y + l.box.h - tall, l.box.w + 4, tall + 2};
    }

    void drop(float x, float y, float height, int stage = 0) {
        if (g.lumps.size() >= 240)
            return;
        g.lumps.push_back({x, y, (random01() - 0.5F) * 50, random01() * 40, std::clamp(1.2F + height * 0.35F, 1.5F, 7.F), 0, stage});
    }

    void shed(SLedge& l) {
        if (l.pile.area() <= 0)
            return;
        g_pHyprRenderer->damageBox(reachOf(l));
        for (const auto& c : l.pile.shed())
            drop(l.box.x + c.x, l.box.y + l.box.h - c.height / 2, c.height);
    }

    void shovel(SLedge& l, const Vector2D& cursor) {
        const auto moved = cursor - g.cursor;
        if (std::abs(moved.x) < 0.5 || std::abs(moved.x) > 250)
            return;
        const float x = cursor.x - l.box.x, above = l.box.y + l.box.h - cursor.y;
        if (x < -10 || x > l.box.w + 10 || above < -8 || above > l.pile.maxHeight() * 2 + 6)
            return;
        const int   dir   = moved.x > 0 ? 1 : -1;
        const float level = std::max(above, 0.F);
        // step along the path, so that a quick swipe ploughs all of it
        const int   steps = std::max(1, static_cast<int>(std::abs(moved.x) / 8));
        const float area  = l.pile.area();
        float       spilled = 0;
        for (int i = 1; i <= steps; ++i)
            spilled += l.pile.plough(x - moved.x + moved.x * i / steps, level, dir);
        for (; spilled > 0; spilled -= 60)
            drop(l.box.x + (dir > 0 ? l.box.w : 0) + dir * random01() * 8, l.box.y + l.box.h - random01() * 8, std::min(spilled / 6, 10.F));
        if (area > 0)
            l.dirty = true;
    }

    class CDriftPassElement : public IPassElement {
      public:
        CDriftPassElement(const void* key) : m_key(key) {}

        std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
            const auto mon = ctx.m_data.pMonitor.lock();
            const auto it  = g.ledges.find(m_key);
            if (!mon || it == g.ledges.end())
                return {};
            const auto& l = it->second;
            const auto  w = l.window.lock();
            if (!w)
                return {};

            const float scale  = mon->m_scale;
            const auto  box    = boxOf(w);
            const auto  offset = w->presentation().renderPresentation().workspaceOffset;
            const float ox = (box.x - mon->m_position.x + offset.x) * scale, oy = (box.y - mon->m_position.y + offset.y) * scale;

            static std::vector<SSegment> segments;
            segments.clear();
            const auto& h = l.pile.samples();
            for (size_t i = 0; i + 1 < h.size(); ++i) {
                const float x0 = i * CPile::COL, x1 = std::min<float>((i + 1) * CPile::COL, box.w);
                if (x1 > x0 && (h[i] > 0.05F || h[i + 1] > 0.05F))
                    segments.push_back({x0, x1, static_cast<float>(box.h), h[i], h[i + 1]});
            }
            if (segments.empty())
                return {};

            GLint prevProgram = 0, prevVao = 0, prevBuffer = 0;
            glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
            glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuffer);

            g_pHyprOpenGL->blend(true);
            glUseProgram(g.program);
            glBindVertexArray(g.vao);
            glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
            glBufferData(GL_ARRAY_BUFFER, segments.size() * sizeof(SSegment), segments.data(), GL_STREAM_DRAW);
            glVertexAttribPointer(0, 3, GL_FLOAT, GL_FALSE, sizeof(SSegment), nullptr);
            glVertexAttribPointer(1, 2, GL_FLOAT, GL_FALSE, sizeof(SSegment), reinterpret_cast<void*>(offsetof(SSegment, h0)));
            glUniform2f(glGetUniformLocation(g.program, "uRes"), mon->m_pixelSize.x, mon->m_pixelSize.y);
            glUniform2f(glGetUniformLocation(g.program, "uOrigin"), ox, oy);
            glUniform1f(glGetUniformLocation(g.program, "uScale"), scale);

            // translucent pixels may only be drawn inside damage
            for (const auto& rect : ctx.m_data.damage.getRects()) {
                if (ox >= rect.x2 || ox + box.w * scale <= rect.x1 || oy + box.h * scale <= rect.y1 || oy >= rect.y2)
                    continue;
                g_pHyprOpenGL->scissor(ctx, &rect);
                glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, segments.size());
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
            return "CXmasDriftPassElement";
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

      private:
        const void* m_key;
    };
}

namespace Drifts {

    void initConfig(HANDLE handle) {
        using namespace Config::Values;
        const auto add = [handle](SP<IValue> v) { HyprlandAPI::addConfigValueV2(handle, v); };
        add(g_cfg.enabled = makeShared<CBoolValue>("plugin:xmas:drifts", "snow piles up on the lower edges of windows", true));
        add(g_cfg.max = makeShared<CFloatValue>("plugin:xmas:drift_max", "tallest drift, px", 16.F, SFloatValueOptions{.min = 4.F, .max = 60.F}));
        add(g_cfg.rate = makeShared<CFloatValue>("plugin:xmas:drift_rate", "how fast drifts grow", 1.F, SFloatValueOptions{.min = 0.F, .max = 20.F}));
        add(g_cfg.shovel = makeShared<CBoolValue>("plugin:xmas:shovel", "the cursor shovels the drifts", true));
    }

    void initGL(GLuint program) {
        g.program     = program;
        GLint prevVao = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGenVertexArrays(1, &g.vao);
        glGenBuffers(1, &g.vbo);
        glBindVertexArray(g.vao);
        for (GLuint i = 0; i < 2; ++i) {
            glEnableVertexAttribArray(i);
            glVertexAttribDivisor(i, 1);
        }
        glBindVertexArray(prevVao);
    }

    void exitGL() {
        glDeleteProgram(g.program);
        glDeleteVertexArrays(1, &g.vao);
        glDeleteBuffers(1, &g.vbo);
        g.ledges.clear();
        g.lumps.clear();
    }

    void clear() {
        if (g.ledges.empty() && g.lumps.empty())
            return;
        g.ledges.clear();
        g.lumps.clear();
        for (const auto& mon : State::monitorState()->monitors())
            g_pHyprRenderer->damageMonitor(mon);
    }

    void step(float dt, const Vector2D& cursor) {
        if (!g_cfg.enabled->value()) {
            clear();
            return;
        }

        for (auto& [key, l] : g.ledges)
            l.visible = false;

        for (const auto& w : Desktop::windowState()->windows()) {
            if (!w || !w->mapped() || w->isHidden())
                continue;
            bool shown = false;
            for (const auto& mon : State::monitorState()->monitors())
                shown |= mon->m_activeWorkspace == w->m_workspace && !Fullscreen::controller()->hasFullscreen(mon);

            auto&      l     = g.ledges[w.get()];
            const bool fresh = l.window.lock() != w;
            const auto box   = boxOf(w);
            if (fresh) {
                l        = {};
                l.window = w;
                l.box    = box;
            }
            l.visible = shown;
            if (!shown)
                continue; // the snow waits there until the workspace comes back

            if (std::abs(box.x - l.box.x) > 4 || std::abs(box.y - l.box.y) > 4 || std::abs(box.w - l.box.w) > 4 || std::abs(box.h - l.box.h) > 4) {
                shed(l);
                l.box   = box;
                l.still = 0;
            } else
                l.still += dt;
            l.pile.shape(box.w, g_cfg.max->value());
            if (g_cfg.shovel->value())
                shovel(l, cursor);
            if (l.dirty)
                g_pHyprRenderer->damageBox(reachOf(l));
            l.dirty = false;
        }

        // a closed window drops its snow
        std::erase_if(g.ledges, [](auto& entry) {
            const auto w = entry.second.window.lock();
            if (w && w.get() == entry.first && w->mapped() && !w->isHidden())
                return false;
            shed(entry.second);
            return true;
        });

        g.cursor = cursor;

        for (auto& p : g.lumps) {
            const float was = p.y;
            p.vy += 700 * dt;
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            p.age += dt;
            const float r = p.radius * 2.1F + 2;
            g_pHyprRenderer->damageBox(CBox{p.x - r - std::abs(p.vx) * dt, was - r, 2 * (r + std::abs(p.vx) * dt), p.y - was + 2 * r});
        }
        std::erase_if(g.lumps, [](const SLump& p) { return p.age > 1.4F; });
    }

    float maxHeight() {
        return g_cfg.max->value();
    }

    float rate() {
        return g_cfg.rate->value();
    }

    void spawnLump(float x, float y, float height, int stage) {
        drop(x, y, height, stage);
    }

    bool land(float x, float y0, float y1, float radius) {
        for (auto& [key, l] : g.ledges) {
            if (!l.visible || l.still < 0.5F || x < l.box.x || x > l.box.x + l.box.w)
                continue;
            const float top = l.box.y + l.box.h - l.pile.height(x - l.box.x);
            if (y0 >= top || y1 < top || random01() > 0.5F)
                continue;
            l.pile.deposit(x - l.box.x, radius * radius * 6 * g_cfg.rate->value());
            l.dirty = true;
            return true;
        }
        return false;
    }

    void lumps(PHLMONITOR mon, int stage, std::vector<SInstance>& out) {
        const float scale = mon->m_scale;
        for (const auto& p : g.lumps) {
            if (p.stage != stage)
                continue;
            const float fade = std::clamp((1.4F - p.age) / 0.4F, 0.F, 1.F);
            out.push_back({static_cast<float>((p.x - mon->m_position.x) * scale), static_cast<float>((p.y - mon->m_position.y) * scale), p.radius * fade * scale, 0.75F, 0, 0});
        }
    }

    void onPreWindows() {
        for (auto& [key, l] : g.ledges)
            l.drawn = false;
    }

    void onPostWindow(Render::CRenderContext& ctx, PHLMONITOR monitor) {
        const auto w = ctx.m_data.currentWindow.lock();
        if (!monitor || !w)
            return;
        const auto it = g.ledges.find(w.get());
        if (it == g.ledges.end() || it->second.drawn || !it->second.visible || it->second.pile.area() <= 0)
            return;
        it->second.drawn = true;
        ctx.m_pass.add(makeUnique<CDriftPassElement>(it->first));
    }
}
