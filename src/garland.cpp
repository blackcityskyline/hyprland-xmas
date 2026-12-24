#include "garland.hpp"
#include "garland_geom.hpp"

#include <array>
#include <unordered_map>

#include <GLES3/gl32.h>

#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/ColorValue.hpp>
#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/config/values/types/IntValue.hpp>
#include <hyprland/src/config/values/types/StringValue.hpp>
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
        SP<Config::Values::CBoolValue>   enabled, borders, focus, floating, scenes;
        std::array<SP<Config::Values::CColorValue>, Score::MAX_TONES> color, focusColor;
        SP<Config::Values::CStringValue> style;
        SP<Config::Values::CFloatValue>  glow, dim, wireShade, size, drop;
        SP<Config::Values::CIntValue>    wire, seed, fps, colors;
    } g_cfg;

    struct SFocus {
        Geom::SRect r{};        // the focused window, plan coords; empty if it is not part of this garland
        bool        any = false; // some window has focus
    };

    // The garland of one workspace's tiled windows, or of one floating window.
    struct SGarland {
        PHLMONITORREF              monitor;
        std::vector<PHLWINDOWREF>  members;
        std::vector<Geom::SWindow> windows; // where they are heading, plan coords
        Geom::SPlan                plan;
        Geom::CGrowth              growth;
        std::vector<Geom::SPrim>   wire, lights;
        std::vector<CBox>          covered; // global logical
        std::array<float, 7>       params{};
        Vector2D                   at;      // global position of the plan's origin
        SFocus                     focus, previousFocus;
        float                      lastTick = 0, lastLights = -1, focusAt = -10;
        bool                       floating = false;
        bool                       fading   = false;
        bool                       drawn    = false; // in the frame being rendered
        std::vector<const void*>   seen;
    };

    constexpr float FLOAT_MARGIN = 40; // where a floating window sits inside its own plan

    int styleId() {
        return Score::styleFrom(g_cfg.style->value());
    }

    struct {
        GLuint                                    program = 0, vao = 0, vbo = 0;
        std::unordered_map<const void*, SGarland> spaces; // by workspace, or by window if floating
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

    // Where the plan's origin is right now, apart from a sliding workspace.
    Vector2D planOrigin(const SGarland& s) {
        if (!s.floating)
            return {};
        const auto w   = s.members.empty() ? nullptr : s.members.front().lock();
        const auto mon = s.monitor.lock();
        if (!w || !mon)
            return {};
        return w->position(Desktop::View::IGeometric::GEOMETRIC_CURRENT) - mon->m_position + w->presentation().renderPresentation().floatingOffset -
            Vector2D{FLOAT_MARGIN, FLOAT_MARGIN};
    }

    // With garland_borders the garland follows the compositor's borders: no border, no wire.
    bool member(PHLWINDOW w, const void* space) {
        return w && w->mapped() && !w->isHidden() && w->m_workspace.get() == space &&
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
        s.plan = {};
        s.growth.clear();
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
            const float    scale = mon->m_scale;
            const Vector2D shift = slide + planOrigin(s);
            const float    ox = shift.x * scale, oy = shift.y * scale;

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

    // Brings one garland up to date. Returns the wanted delay until the next tick, ms.
    int update(SGarland& s, const Geom::SPlan* replanned, const SFocus& focus, float time) {
        const auto mon = s.monitor.lock();
        if (!mon || s.members.empty())
            return 250;
        const bool rebuild = replanned != nullptr;
        if (rebuild) {
            s.plan = *replanned;
            s.growth.sync(s.plan); // wire already up stays up, only new branches grow
        }

        const float dt     = std::clamp(time - s.lastTick, 0.F, 0.1F);
        s.lastTick         = time;
        const bool growing = s.growth.step(s.plan, dt);

        const auto differs = [](const SFocus& a, const SFocus& b) {
            return a.any != b.any || std::abs(a.r.x - b.r.x) > 0.5F || std::abs(a.r.y - b.r.y) > 0.5F || std::abs(a.r.w - b.r.w) > 0.5F || std::abs(a.r.h - b.r.h) > 0.5F;
        };
        if (differs(focus, s.focus)) {
            s.previousFocus = s.focus;
            s.focus         = focus;
            s.focusAt       = time;
        }
        // the new colours run out along the wire from the newly focused window
        constexpr float FADE = 0.35F, SPEED = 1800.F, FARTHEST = 0.6F;
        const bool  fading    = time - s.focusAt < FADE + FARTHEST;
        const bool  wasFading = s.fading;
        s.fading              = fading;

        const float    fps    = growing || fading ? 30.F : static_cast<float>(g_cfg.fps->value());
        const Vector2D origin = mon->m_position + offsetOf(s.members.front().lock()) + planOrigin(s);
        const bool     moved  = std::abs(origin.x - s.at.x) > 0.5 || std::abs(origin.y - s.at.y) > 0.5;
        const bool     rewire = rebuild || growing || fading || wasFading || moved;

        if (rewire || time - s.lastLights >= 1.F / fps - 0.004F) {
            s.lastLights      = time;
            s.at              = origin;
            const auto  rgb = [](const SP<Config::Values::CColorValue>& v) { return Geom::hex(static_cast<unsigned>(v->value())); };
            const int   style = styleId();
            const auto& own   = Score::styleOf(style);
            // a colour left unset (no alpha) comes from the style
            const auto pick = [&](const SP<Config::Values::CColorValue>& v, uint32_t fallback) {
                const auto set = static_cast<uint32_t>(v->value());
                return Geom::hex(set >> 24 ? set : fallback);
            };
            Geom::SPalette palette;
            palette.count = static_cast<int>(g_cfg.colors->value());
            for (int i = 0; i < Score::MAX_TONES; ++i) {
                palette.base[i]    = pick(g_cfg.color[i], own.lamps[i]);
                palette.focused[i] = pick(g_cfg.focusColor[i], own.focus[i]);
            }
            const float half  = s.plan.half;
            const float dim   = g_cfg.dim->value();
            const auto  look  = [&](const SFocus& f, float x, float y) {
                const float w = touches(f.r, half, x, y);
                return Geom::STint{w, f.any ? 1 - dim * (1 - w) : 1};
            };
            const auto tint = [&](float x, float y) {
                auto now = look(s.focus, x, y);
                if (fading) {
                    const auto& from = s.focus.r.w > 0 ? s.focus.r : s.previousFocus.r;
                    const float away = std::hypot(x - (from.x + from.w / 2), y - (from.y + from.h / 2)) - std::min(from.w, from.h) / 2;
                    const float fade = std::clamp((time - s.focusAt - std::clamp(away / SPEED, 0.F, FARTHEST)) / FADE, 0.F, 1.F);
                    const auto before = look(s.previousFocus, x, y);
                    now               = {before.focus * (1 - fade) + now.focus * fade, before.bright * (1 - fade) + now.bright * fade};
                }
                return now;
            };
            Geom::SWire wire{palette.base[0], palette.focused[0], g_cfg.wireShade->value()};
            const int   mode = g_cfg.wire->value();
            if (mode == 1)
                wire.idle = Geom::hex(0x6FA882);
            else if (mode < 0 && own.wire) { // the style's own wire, a touch of the focus colour near the window
                wire.idle    = Geom::hex(own.wire);
                wire.focused = Geom::mix(wire.idle, palette.focused[0], 0.6F);
                wire.level   = std::min(1.F, wire.level * 1.5F);
            }
            const uint32_t show = g_cfg.scenes->value() ? static_cast<uint32_t>(g_cfg.seed->value()) + 1 : 0;
            Geom::emitLights(s.lights, s.plan, time, g_cfg.glow->value(), wire, palette, tint, style, show);
            if (rewire) { // the wire is rebuilt only when it changes
                damage(s.covered);
                Geom::emitWire(s.wire, s.plan, s.windows, wire, tint);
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
        // a floating window may be dragged at any moment: look often, redraw only on change
        return static_cast<int>(1000.F / (s.floating ? std::max(fps, 30.F) : fps));
    }

    // A change in any of these rehangs the garland.
    std::array<float, 7> planParams() {
        return {static_cast<float>(g_cfg.wire->value()), static_cast<float>(g_cfg.seed->value()), g_cfg.glow->value(),
                static_cast<float>(styleId()), static_cast<float>(g_cfg.colors->value()), g_cfg.size->value(), g_cfg.drop->value()};
    }

    Score::SRules rules() {
        return {styleId(), static_cast<int>(g_cfg.colors->value()), g_cfg.size->value(), g_cfg.drop->value()};
    }

    bool same(const std::vector<Geom::SWindow>& a, const std::vector<Geom::SWindow>& b) {
        return a.size() == b.size() && std::equal(a.begin(), a.end(), b.begin(), [](const Geom::SWindow& x, const Geom::SWindow& y) {
            return x.id == y.id && std::abs(x.r.x - y.r.x) < 1 && std::abs(x.r.y - y.r.y) < 1 && std::abs(x.r.w - y.r.w) < 1 && std::abs(x.r.h - y.r.h) < 1;
        });
    }

    int tickMonitor(PHLMONITOR mon, float time) {
        const void* space = mon->m_activeWorkspace.get();
        if (!space || Fullscreen::controller()->hasFullscreen(mon))
            return 250;

        std::vector<std::pair<int, PHLWINDOW>> tiled, floating;
        for (const auto& w : Desktop::windowState()->windows())
            if (member(w, space))
                (w->isFloating() ? floating : tiled).emplace_back(idOf(w), w);
        std::sort(tiled.begin(), tiled.end(), [](const auto& a, const auto& b) { return a.first < b.first; });

        const auto active   = Desktop::focusState()->window();
        const bool anyFocus = g_cfg.focus->value() && active;
        const auto params   = planParams();
        const int  seed     = g_cfg.seed->value();
        int        ms       = 250;

        {
            auto& s   = g.spaces[space];
            s.monitor = mon;
            if (tiled.empty()) {
                if (!s.covered.empty())
                    drop(s);
            } else {
                std::vector<Geom::SWindow> windows;
                SFocus                     focus{{}, anyFocus};
                s.members.clear();
                for (const auto& [id, w] : tiled) {
                    const auto pos  = w->position(Desktop::View::IGeometric::GEOMETRIC_GOAL) - mon->m_position;
                    const auto size = w->size(Desktop::View::IGeometric::GEOMETRIC_GOAL);
                    windows.push_back({{static_cast<float>(pos.x), static_cast<float>(pos.y), static_cast<float>(size.x), static_cast<float>(size.y)}, id});
                    s.members.emplace_back(w);
                    if (anyFocus && w == active)
                        focus.r = windows.back().r;
                }
                const bool  rebuild = !same(windows, s.windows) || params != s.params;
                Geom::SPlan plan;
                if (rebuild) {
                    s.windows = windows;
                    s.params  = params;
                    plan      = Geom::CPlanter(s.windows, mon->m_size.x, mon->m_size.y, seed, -1, rules()).plant();
                }
                ms = std::min(ms, update(s, rebuild ? &plan : nullptr, focus, time));
            }
        }

        if (!g_cfg.floating->value())
            return ms;

        for (const auto& [id, w] : floating) {
            auto& s    = g.spaces[w.get()];
            s.floating = true;
            s.monitor  = mon;
            s.members  = {PHLWINDOWREF{w}};
            // planned around the window itself, so that moving it needs no replanning
            const auto                       size = w->size(Desktop::View::IGeometric::GEOMETRIC_GOAL);
            const std::vector<Geom::SWindow> windows{{{FLOAT_MARGIN, FLOAT_MARGIN, static_cast<float>(size.x), static_cast<float>(size.y)}, id}};
            const bool                       rebuild = !same(windows, s.windows) || params != s.params;
            Geom::SPlan                      plan;
            if (rebuild) {
                s.windows = windows;
                s.params  = params;
                plan      = Geom::CPlanter(s.windows, size.x + 2 * FLOAT_MARGIN, size.y + 2 * FLOAT_MARGIN, seed, 4, rules()).plant();
            }
            const SFocus focus{anyFocus && w == active ? windows.front().r : Geom::SRect{}, anyFocus};
            ms = std::min(ms, update(s, rebuild ? &plan : nullptr, focus, time));
        }
        return ms;
    }

    // Floating garlands go away with their window, or once it is tiled again.
    void prune() {
        std::erase_if(g.spaces, [](auto& entry) {
            auto& s = entry.second;
            if (!s.floating)
                return false;
            const auto w    = s.members.empty() ? nullptr : s.members.front().lock();
            const bool gone = !w || w.get() != entry.first || !w->mapped() || !w->isFloating() || !g_cfg.floating->value() ||
                (g_cfg.borders->value() && w->presentation().borderSize() <= 0);
            if (gone)
                damage(s.covered);
            return gone;
        });
    }
}

namespace Garland {

    void initConfig(HANDLE handle) {
        using namespace Config::Values;
        const auto add = [handle](SP<IValue> v) { HyprlandAPI::addConfigValueV2(handle, v); };
        add(g_cfg.enabled = makeShared<CBoolValue>("plugin:xmas:garland", "one garland over the tiled windows", true));
        add(g_cfg.borders = makeShared<CBoolValue>("plugin:xmas:garland_borders", "only around windows that have borders", true));
        add(g_cfg.focus = makeShared<CBoolValue>("plugin:xmas:garland_focus", "tint the lights touching the focused window", true));
        add(g_cfg.style = makeShared<CStringValue>("plugin:xmas:garland_style", "thread, spruce, frost, baubles or lanterns", "thread"));
        add(g_cfg.colors = makeShared<CIntValue>("plugin:xmas:garland_colors", "how many colours are in use", 4, SIntValueOptions{.min = 1, .max = Score::MAX_TONES}));
        // the names live as long as the plugin: the values keep pointers to them
        static const char* const lamp[]  = {"plugin:xmas:garland_color", "plugin:xmas:garland_color_2", "plugin:xmas:garland_color_3", "plugin:xmas:garland_color_4"};
        static const char* const focus[] = {"plugin:xmas:garland_focus_color", "plugin:xmas:garland_focus_color_2", "plugin:xmas:garland_focus_color_3",
                                            "plugin:xmas:garland_focus_color_4"};
        for (int i = 0; i < Score::MAX_TONES; ++i) {
            add(g_cfg.color[i] = makeShared<CColorValue>(lamp[i], "lamp colour, unset: from the style", 0x00000000));
            add(g_cfg.focusColor[i] = makeShared<CColorValue>(focus[i], "lamp colour at the focused window, unset: from the style", 0x00000000));
        }
        add(g_cfg.size = makeShared<CFloatValue>("plugin:xmas:garland_size", "size of what hangs", 1.F, SFloatValueOptions{.min = 0.5F, .max = 1.6F}));
        add(g_cfg.drop = makeShared<CFloatValue>("plugin:xmas:garland_drop", "length of the threads", 1.F, SFloatValueOptions{.min = 0.F, .max = 2.F}));
        add(g_cfg.scenes = makeShared<CBoolValue>("plugin:xmas:garland_scenes", "changing light scenes", true));
        add(g_cfg.dim = makeShared<CFloatValue>("plugin:xmas:garland_focus_dim", "how much lamps away from focus dim", 0.25F, SFloatValueOptions{.min = 0.F, .max = 1.F}));
        add(g_cfg.floating = makeShared<CBoolValue>("plugin:xmas:garland_floating", "floating windows get their own garland", true));
        add(g_cfg.glow = makeShared<CFloatValue>("plugin:xmas:garland_glow", "halo strength", 0.55F, SFloatValueOptions{.min = 0.F, .max = 1.F}));
        add(g_cfg.wire = makeShared<CIntValue>("plugin:xmas:garland_wire", "-1 from the style, 0 the hue of the lamps, 1 green", -1, SIntValueOptions{.min = -1, .max = 1}));
        add(g_cfg.wireShade = makeShared<CFloatValue>("plugin:xmas:garland_wire_shade", "wire brightness relative to its lamps", 0.4F, SFloatValueOptions{.min = 0.05F, .max = 1.F}));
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
        prune();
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
        // a floating window carries its own garland, right above it
        if (const auto own = g.spaces.find(w.get()); own != g.spaces.end() && own->second.floating) {
            auto& f = own->second;
            if (!f.drawn && !f.wire.empty() && f.monitor.lock() == monitor)
                add(ctx, own->first, f);
            return;
        }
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
