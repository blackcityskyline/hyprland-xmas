#include "garland.hpp"
#include "garland_geom.hpp"

#include <array>
#include <unordered_map>

#include <GLES3/gl32.h>

#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/ColorValue.hpp>
#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/config/values/types/IntValue.hpp>
#include <hyprland/src/desktop/state/FocusState.hpp>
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
        SP<Config::Values::CBoolValue>  enabled, borders, focus;
        SP<Config::Values::CColorValue> focusColor;
        SP<Config::Values::CFloatValue> glow;
        SP<Config::Values::CIntValue>   wire, seed, fps;
    } g_cfg;

    // The garland of one workspace.
    struct SGarland {
        PHLMONITORREF                monitor;
        std::vector<PHLWINDOWREF>    members;
        std::vector<Geom::SWindow>   windows; // where they are heading, monitor-local
        Geom::SPlan                  plan;
        std::vector<Geom::SPrim>     wire, lights;
        std::vector<CBox>            covered; // global logical
        std::array<float, 3>         params{};
        std::vector<int64_t>         keys; // strands that exist already
        float                        shown = 0, lastTick = 0, lastLights = -1;
        Geom::SRect                  focus{}, previousFocus{};
        float                        focusAt = -10;
        bool                         drawn   = false; // in the frame being rendered
        std::vector<const void*>     seen;
    };

    struct {
        GLuint                                    program = 0, vao = 0, vbo = 0;
        std::unordered_map<const void*, SGarland> spaces; // by workspace
        std::vector<std::pair<PHLWINDOWREF, int>> ids;    // order of opening
        int                                       nextId = 1;
    } g;

    int idOf(PHLWINDOW w) {
        std::erase_if(g.ids, [](const auto& e) { return e.first.expired(); });
        for (const auto& [ref, id] : g.ids)
            if (ref.lock() == w)
                return id;
        g.ids.emplace_back(w, g.nextId);
        return g.nextId++;
    }

    Vector2D offsetOf(PHLWINDOW w) {
        return w->presentation().renderPresentation().workspaceOffset;
    }

    // With garland_borders the garland follows the compositor's borders: no border, no wire.
    bool member(PHLWINDOW w, const void* space) {
        return w && w->mapped() && !w->isHidden() && !w->isFloating() && w->m_workspace.get() == space &&
            (!g_cfg.borders->value() || w->presentation().borderSize() > 0);
    }

    // Boxes around a run of primitives. The compositor redraws every surface once per damage
    // rect, so there are few of them, each long and thin along a gap.
    void cover(std::vector<CBox>& out, const std::vector<Geom::SPrim>& prims, const Vector2D& origin) {
        float      x1 = 1e9F, y1 = 1e9F, x2 = -1e9F, y2 = -1e9F;
        const auto push = [&] {
            if (x2 > x1)
                out.emplace_back(origin.x + x1, origin.y + y1, x2 - x1, y2 - y1);
            x1 = y1 = 1e9F;
            x2 = y2 = -1e9F;
        };
        for (const auto& p : prims) {
            const float r  = p.radius + 2;
            const float nx1 = std::min(x1, std::min(p.ax, p.bx) - r), ny1 = std::min(y1, std::min(p.ay, p.by) - r);
            const float nx2 = std::max(x2, std::max(p.ax, p.bx) + r), ny2 = std::max(y2, std::max(p.ay, p.by) + r);
            if (nx2 - nx1 > 110 && ny2 - ny1 > 110)
                push();
            x1 = std::min(x1, std::min(p.ax, p.bx) - r);
            y1 = std::min(y1, std::min(p.ay, p.by) - r);
            x2 = std::max(x2, std::max(p.ax, p.bx) + r);
            y2 = std::max(y2, std::max(p.ay, p.by) + r);
        }
        push();
    }

    void damage(const std::vector<CBox>& boxes) {
        for (const auto& box : boxes)
            g_pHyprRenderer->damageBox(box);
    }

    void drop(SGarland& s) {
        damage(s.covered);
        s.covered.clear();
        s.wire.clear();
        s.lights.clear();
        s.members.clear();
        s.windows.clear();
        s.keys.clear();
        s.plan  = {};
        s.shown = 0;
    }

    float touches(const Geom::SRect& w, float half, float x, float y) {
        if (w.w <= 0)
            return 0;
        const float dx = std::max({w.x - half - x, 0.F, x - (w.x + w.w + half)});
        const float dy = std::max({w.y - half - y, 0.F, y - (w.y + w.h + half)});
        return std::clamp(1.F - (std::hypot(dx, dy) - 3.F) / 24.F, 0.F, 1.F);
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
        CGarlandPassElement(const void* space) : m_space(space) {}

        std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
            const auto mon = ctx.m_data.pMonitor.lock();
            const auto it  = g.spaces.find(m_space);
            if (!mon || it == g.spaces.end())
                return {};
            const auto& s = it->second;

            // the workspace may be sliding
            Vector2D slide;
            for (const auto& ref : s.members)
                if (const auto w = ref.lock()) {
                    slide = offsetOf(w);
                    break;
                }
            const float scale = mon->m_scale;
            const float ox = slide.x * scale, oy = slide.y * scale;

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
                for (const auto* list : {&s.wire, &s.lights})
                    for (const auto& p : *list) {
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

      private:
        const void* m_space;
    };

    void add(Render::CRenderContext& ctx, const void* space, SGarland& s) {
        s.drawn = true;
        ctx.m_pass.add(makeUnique<CGarlandPassElement>(space));
    }

    // Returns the wanted delay until the next tick, ms.
    int tickMonitor(PHLMONITOR mon, float time) {
        const void* space = mon->m_activeWorkspace.get();
        if (!space || Fullscreen::controller()->hasFullscreen(mon))
            return 250;

        std::vector<std::pair<int, PHLWINDOW>> found;
        for (const auto& w : Desktop::windowState()->windows())
            if (member(w, space))
                found.emplace_back(idOf(w), w);
        std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

        auto& s   = g.spaces[space];
        s.monitor = mon;
        if (found.empty()) {
            if (!s.covered.empty())
                drop(s);
            return 250;
        }

        std::vector<Geom::SWindow> windows;
        s.members.clear();
        for (const auto& [id, w] : found) {
            const auto pos  = w->position(Desktop::View::IGeometric::GEOMETRIC_GOAL) - mon->m_position;
            const auto size = w->size(Desktop::View::IGeometric::GEOMETRIC_GOAL);
            windows.push_back({{static_cast<float>(pos.x), static_cast<float>(pos.y), static_cast<float>(size.x), static_cast<float>(size.y)}, id});
            s.members.emplace_back(w);
        }

        const std::array<float, 3> params{static_cast<float>(g_cfg.wire->value()), static_cast<float>(g_cfg.seed->value()), g_cfg.glow->value()};
        const bool                 moved = windows.size() != s.windows.size() ||
            !std::equal(windows.begin(), windows.end(), s.windows.begin(), [](const Geom::SWindow& a, const Geom::SWindow& b) {
                return a.id == b.id && std::abs(a.r.x - b.r.x) < 1 && std::abs(a.r.y - b.r.y) < 1 && std::abs(a.r.w - b.r.w) < 1 && std::abs(a.r.h - b.r.h) < 1;
            });
        const bool rebuild = moved || params != s.params;

        if (rebuild) {
            s.windows = windows;
            s.params  = params;
            s.plan    = Geom::CPlanter(s.windows, mon->m_size.x, mon->m_size.y, g_cfg.seed->value()).plant();
            // the wire that was already there stays lit, new branches grow out of it
            std::vector<int64_t> keys;
            for (const auto& st : s.plan.strands) {
                if (std::find(s.keys.begin(), s.keys.end(), st.key) == s.keys.end())
                    s.shown = std::min(s.shown, st.s0);
                keys.push_back(st.key);
            }
            s.keys = std::move(keys);
        }

        const float dt      = std::clamp(time - s.lastTick, 0.F, 0.1F);
        s.lastTick          = time;
        const bool growing  = s.shown < s.plan.total;
        if (growing)
            s.shown = std::min(s.plan.total, s.shown + std::max(420.F, (s.plan.total - s.shown) * 1.6F) * dt);

        const auto  active = Desktop::focusState()->window();
        Geom::SRect focus{};
        if (g_cfg.focus->value())
            for (size_t i = 0; i < found.size(); ++i)
                if (found[i].second == active)
                    focus = windows[i].r;
        // focus may sit on another monitor or a floating window: then nothing here is tinted
        if (std::abs(focus.x - s.focus.x) > 0.5F || std::abs(focus.y - s.focus.y) > 0.5F || std::abs(focus.w - s.focus.w) > 0.5F || std::abs(focus.h - s.focus.h) > 0.5F) {
            s.previousFocus = s.focus;
            s.focus         = focus;
            s.focusAt       = time;
        }
        const float fade   = std::clamp((time - s.focusAt) / 0.35F, 0.F, 1.F);
        const bool  fading = fade < 1;

        const float fps     = growing || fading ? 30.F : static_cast<float>(g_cfg.fps->value());
        const bool  reshape = rebuild || growing;

        if (reshape || time - s.lastLights >= 1.F / fps - 0.004F) {
            s.lastLights = time;
            const auto  argb  = static_cast<unsigned>(g_cfg.focusColor->value());
            const float half  = s.plan.half;
            Geom::emitLights(s.lights, s.plan, time, s.shown, g_cfg.glow->value(), g_cfg.wire->value(), Geom::hex(argb), [&](float x, float y) {
                const float now = touches(s.focus, half, x, y);
                return fading ? touches(s.previousFocus, half, x, y) * (1 - fade) + now * fade : now;
            });
            const Vector2D origin = mon->m_position + offsetOf(found.front().second);
            if (reshape) { // the wire is rebuilt only when it changes
                damage(s.covered);
                Geom::emitWire(s.wire, s.plan, s.windows, s.shown, g_cfg.wire->value());
                s.covered.clear();
                cover(s.covered, s.wire, origin);
                cover(s.covered, s.lights, origin);
                damage(s.covered);
            } else {
                static std::vector<CBox> boxes;
                boxes.clear();
                cover(boxes, s.lights, origin);
                damage(boxes);
            }
        }
        return static_cast<int>(1000.F / fps);
    }
}

namespace Garland {

    void initConfig(HANDLE handle) {
        using namespace Config::Values;
        const auto add = [handle](SP<IValue> v) { HyprlandAPI::addConfigValueV2(handle, v); };
        add(g_cfg.enabled = makeShared<CBoolValue>("plugin:xmas:garland", "one garland over the tiled windows", true));
        add(g_cfg.borders = makeShared<CBoolValue>("plugin:xmas:garland_borders", "only around windows that have borders", true));
        add(g_cfg.focus = makeShared<CBoolValue>("plugin:xmas:garland_focus", "tint the lights touching the focused window", true));
        add(g_cfg.focusColor = makeShared<CColorValue>("plugin:xmas:garland_focus_color", "tint of the focused window", 0xFF7FC8FF));
        add(g_cfg.glow = makeShared<CFloatValue>("plugin:xmas:garland_glow", "halo strength", 0.55F, SFloatValueOptions{.min = 0.F, .max = 1.F}));
        add(g_cfg.wire = makeShared<CIntValue>("plugin:xmas:garland_wire", "0 copper, 1 dark green", 0, SIntValueOptions{.min = 0, .max = 1}));
        add(g_cfg.seed = makeShared<CIntValue>("plugin:xmas:garland_seed", "rehang variant", 4, SIntValueOptions{.min = 0, .max = 9999}));
        add(g_cfg.fps = makeShared<CIntValue>("plugin:xmas:garland_fps", "light animation rate", 10, SIntValueOptions{.min = 5, .max = 60}));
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
        g.spaces.clear();
        g.ids.clear();
    }

    int tick(float time, bool enabled) {
        if (!enabled || !g_cfg.enabled->value()) {
            for (auto& [space, s] : g.spaces)
                if (!s.covered.empty())
                    drop(s);
            return 250;
        }
        int ms = 250;
        for (const auto& mon : State::monitorState()->monitors())
            ms = std::min(ms, tickMonitor(mon, time));
        return ms;
    }

    void onPreWindows() {
        for (auto& [space, s] : g.spaces) {
            s.drawn = false;
            s.seen.clear();
        }
    }

    void onPostWindow(Render::CRenderContext& ctx, PHLMONITOR monitor) {
        const auto w = ctx.m_data.currentWindow.lock();
        if (!monitor || !w || Fullscreen::controller()->hasFullscreen(monitor))
            return;
        const auto it = g.spaces.find(w->m_workspace.get());
        if (it == g.spaces.end())
            return;
        auto& s = it->second;
        if (s.drawn || s.wire.empty() || s.monitor.lock() != monitor)
            return;
        const auto is = [&](const PHLWINDOWREF& ref) { return ref.lock() == w; };
        if (std::none_of(s.members.begin(), s.members.end(), is) || std::find(s.seen.begin(), s.seen.end(), w.get()) != s.seen.end())
            return;
        s.seen.push_back(w.get());
        if (s.seen.size() >= s.members.size())
            add(ctx, it->first, s);
    }

    // A member that was not rendered this frame must not take the whole garland with it.
    void onPostWindows(Render::CRenderContext& ctx, PHLMONITOR monitor) {
        if (!monitor)
            return;
        const auto it = g.spaces.find(monitor->m_activeWorkspace.get());
        if (it == g.spaces.end())
            return;
        auto& s = it->second;
        if (!s.drawn && !s.wire.empty() && !s.seen.empty() && !Fullscreen::controller()->hasFullscreen(monitor))
            add(ctx, it->first, s);
    }
}
