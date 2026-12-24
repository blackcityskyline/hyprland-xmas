#include "drifts.hpp"
#include "shovel.hpp"
#include "glints.hpp"
#include "pile.hpp"
#include "smooth.hpp"

#include <random>
#include <unordered_map>

#include <GLES3/gl32.h>

#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/ColorValue.hpp>
#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/config/values/types/StringValue.hpp>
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
        SP<Config::Values::CStringValue> place;
        SP<Config::Values::CFloatValue> max, rate, opacity, ambient;
        SP<Config::Values::CColorValue> color, shade;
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

    // Airborne snow: powder thrown by the shovel, lumps that broke off.
    struct SGrain {
        float       x, y, vx, vy, radius, age, life;
        float       area;  // returns to its drift if it falls back onto it
        const void* ledge; // the drift it came from
        int         stage = 0; // which render stage draws it
        float       squash = 0; // 0 round, 1 a flat sliver
    };

    // A flake that has just touched down and is sinking into its drift.
    struct SSettling {
        const void* ledge;
        float       x; // window-local
        float       radius, depth, area, age;
    };

    constexpr float SETTLE = 1.0F; // s

    // One stretch of a drift between two samples, monitor-independent: window-local logical px.
    struct SSegment {
        float x0, x1, base, h0, h1;
    };

    struct {
        GLuint                                  program = 0, vao = 0, vbo = 0;
        std::unordered_map<const void*, SLedge> ledges;
        std::vector<SGrain>                     grains;
        std::vector<SSettling>                  settling;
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

    void grain(const void* ledge, float x, float y, float vx, float vy, float radius, float life, float area = 0, int stage = 0, float squash = 0) {
        if (g.grains.size() < 600)
            g.grains.push_back({x, y, vx, vy, radius, 0, life, area, ledge, stage, squash});
    }

    uint64_t glintId(const void* key) {
        return reinterpret_cast<uintptr_t>(key);
    }

    void shed(const void* key, SLedge& l) {
        Glints::forget(glintId(key));
        std::erase_if(g.settling, [key](const SSettling& f) { return f.ledge == key; });
        if (l.pile.area() <= 0)
            return;
        g_pHyprRenderer->damageBox(reachOf(l));
        const float base = l.box.y + l.box.h;
        for (const auto& c : l.pile.shed()) {
            const float x = l.box.x + c.x;
            if (c.height > 3) // a lump of uneven size, with its own powder
                grain(nullptr, x, base - c.height / 2, (random01() - 0.5F) * 40, random01() * 30, 1.3F + c.height * (0.15F + 0.2F * random01()), 1.5F);
            for (int i = 0; i < 1 + c.height / 3; ++i)
                grain(nullptr, x + (random01() - 0.5F) * 12, base - random01() * c.height, (random01() - 0.5F) * 60, -random01() * 35, 0.6F + random01(),
                      0.7F + random01() * 0.7F);
        }
    }

    // The cursor scoops: part of the snow heaps up ahead, part flies off as powder.
    void shovel(const void* key, SLedge& l, const Vector2D& cursor, float dt) {
        const auto moved = cursor - g.cursor;
        if (std::abs(moved.x) < 0.5 || std::abs(moved.x) > 250)
            return;
        const float scale = Shovel::scale();
        const float zone  = 14.F * scale;
        const float x = cursor.x - l.box.x, above = l.box.y + l.box.h - cursor.y;
        if (x < -zone || x > l.box.w + zone || above < -8 || above > l.pile.maxHeight() * 2 + 6 * scale)
            return;
        const int   dir   = moved.x > 0 ? 1 : -1;
        const float level = std::max(above, 0.F);
        const float speed = std::abs(moved.x) / std::max(dt, 0.001F);
        const float spray = std::clamp(speed / 1400, 0.2F, 0.7F); // a flick throws, a slow push ploughs
        const float base  = l.box.y + l.box.h;
        // step along the path, so that a quick swipe clears all of it
        const int steps = std::max(1, static_cast<int>(std::abs(moved.x) / 6));
        for (int i = 1; i <= steps; ++i) {
            const float at  = x - moved.x + moved.x * i / steps;
            const float cut = l.pile.dig(at, level, zone);
            if (cut <= 0)
                continue;
            Shovel::hit();
            l.dirty = true;
            Glints::forget(glintId(key), l.box.x + at, 18 * scale);

            const float spilled = l.pile.push(at, dir, cut * (1 - spray));
            for (float a = cut * spray; a > 0; a -= 6) {
                if (random01() * 6 > a)
                    break;
                grain(key, l.box.x + at + dir * random01() * 10, base - level - random01() * 7, dir * (15 + random01() * (60 + speed * 0.12F)),
                      -(20 + random01() * (50 + speed * 0.08F)), 0.6F + random01() * random01() * 1.6F, 1.6F, 6);
            }
            for (float a = spilled; a > 0; a -= 9) // over the edge
                grain(nullptr, l.box.x + (dir > 0 ? l.box.w : 0) + dir * random01() * 9, base - random01() * 9, dir * random01() * 35, random01() * 20,
                      0.7F + random01() * 1.7F, 1.1F);
        }
    }

    void flyGrains(float dt) {
        float      x1 = 1e9F, y1 = 1e9F, x2 = -1e9F, y2 = -1e9F;
        const auto seen = [&](const SGrain& p) {
            const float r = p.radius * 2.1F + 2;
            x1            = std::min(x1, p.x - r);
            y1            = std::min(y1, p.y - r);
            x2            = std::max(x2, p.x + r);
            y2            = std::max(y2, p.y + r);
        };
        const float drag = std::exp(-dt * 2.2F); // snow floats rather than drops
        std::erase_if(g.grains, [&](SGrain& p) {
            seen(p);
            p.vx *= drag;
            p.vy = p.vy * drag + (260 + p.radius * 90) * dt;
            p.x += p.vx * dt;
            p.y += p.vy * dt;
            p.age += dt;
            seen(p);
            if (p.ledge && p.vy > 0) { // powder that comes down on its own drift stays there
                const auto it = g.ledges.find(p.ledge);
                if (it != g.ledges.end()) {
                    auto&       l = it->second;
                    const float x = p.x - l.box.x;
                    if (x >= 0 && x <= l.box.w && p.y >= l.box.y + l.box.h - l.pile.height(x)) {
                        l.pile.deposit(x, p.area);
                        l.dirty = true;
                        return true;
                    }
                }
            }
            return p.age > p.life;
        });
        if (x2 > x1)
            g_pHyprRenderer->damageBox(CBox{x1, y1, x2 - x1, y2 - y1});
    }

    void settle(float dt) {
        std::erase_if(g.settling, [dt](SSettling& f) {
            const auto it = g.ledges.find(f.ledge);
            if (it == g.ledges.end())
                return true;
            auto& l = it->second;
            f.age += dt;
            l.pile.deposit(f.x, f.area * std::min(dt, SETTLE) / SETTLE);
            l.dirty = true;
            return f.age >= SETTLE;
        });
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
            const auto h = smoothed(l.pile.samples());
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
            const auto snow = Drifts::snowColor();
            const auto shade = Drifts::shadeColor();
            glUniform4fv(glGetUniformLocation(g.program, "uSnow"), 1, snow.data());
            glUniform3fv(glGetUniformLocation(g.program, "uShade"), 1, shade.data());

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
            Glints::draw(ctx, mon, glintId(m_key), offset);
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
        add(g_cfg.place = makeShared<CStringValue>("plugin:xmas:drift_place", "where drifts collect: window or screen", "window"));
        add(g_cfg.max = makeShared<CFloatValue>("plugin:xmas:drift_max", "tallest drift, px", 16.F, SFloatValueOptions{.min = 4.F, .max = 60.F}));
        add(g_cfg.rate = makeShared<CFloatValue>("plugin:xmas:drift_rate", "how fast drifts grow", 1.F, SFloatValueOptions{.min = 0.F, .max = 20.F}));
        add(g_cfg.shovel = makeShared<CBoolValue>("plugin:xmas:shovel", "the cursor shovels the drifts", true));
        add(g_cfg.color = makeShared<CColorValue>("plugin:xmas:drift_color", "lit side of lying snow", 0xFFDCE3EE));
        add(g_cfg.shade = makeShared<CColorValue>("plugin:xmas:drift_shade", "shaded side of lying snow", 0xFF9AAAC6));
        add(g_cfg.opacity = makeShared<CFloatValue>("plugin:xmas:drift_opacity", "how solid lying snow is", 0.86F, SFloatValueOptions{.min = 0.1F, .max = 1.F}));
        add(g_cfg.ambient = makeShared<CFloatValue>("plugin:xmas:drift_ambient", "how much snow takes the light under it", 0.5F, SFloatValueOptions{.min = 0.F, .max = 1.F}));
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
        g.grains.clear();
        g.settling.clear();
    }

    void clear() {
        if (g.ledges.empty() && g.grains.empty())
            return;
        g.ledges.clear();
        g.grains.clear();
        g.settling.clear();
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

        if (place() == "screen") {
            for (auto& [key, l] : g.ledges)
                shed(key, l);
            g.ledges.clear();
        } else {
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
                shed(w.get(), l);
                l.box   = box;
                l.still = 0;
            } else
                l.still += dt;
            l.pile.shape(box.w, g_cfg.max->value());
            if (g_cfg.shovel->value())
                shovel(w.get(), l, cursor, dt);
        }

        // a closed window drops its snow
        std::erase_if(g.ledges, [](auto& entry) {
            const auto w = entry.second.window.lock();
            if (w && w.get() == entry.first && w->mapped() && !w->isHidden())
                return false;
            shed(entry.first, entry.second);
            return true;
        });
        }

        g.cursor = cursor;

        settle(dt);
        flyGrains(dt);

        for (auto& [key, l] : g.ledges) {
            if (!l.visible)
                continue;
            const auto& ledge = l;
            Glints::sprinkle(glintId(key), ledge.box.w, dt, [&ledge](float& x, float& y) {
                const float at = random01() * ledge.box.w, h = ledge.pile.height(at);
                x              = ledge.box.x + at;
                y              = ledge.box.y + ledge.box.h - h * (0.35F + 0.5F * random01());
                return h > 2.5F;
            });
            l.dirty |= l.pile.slump(); // a fresh heap keeps crumbling for a moment
            if (l.dirty)
                g_pHyprRenderer->damageBox(reachOf(l));
            l.dirty = false;
        }
    }

    float maxHeight() {
        return g_cfg.max->value();
    }

    bool enabled() {
        return g_cfg.enabled && g_cfg.enabled->value();
    }

    std::string place() {
        return g_cfg.place && g_cfg.place->value() == "screen" ? "screen" : "window";
    }

    float rate() {
        return g_cfg.rate->value();
    }

    void spawnLump(float x, float y, float height, int stage) {
        const float h = std::clamp(height, 1.F, 10.F);
        // one solid chunk, flat and irregular, then powder of every size around it
        grain(nullptr, x, y, (random01() - 0.5F) * 30, random01() * 22, std::clamp(1.1F + h * 0.3F * (0.45F + random01()), 1.F, 4.6F),
              0.9F + random01() * 1.3F, 0, stage, 0.35F + random01() * 1.1F);
        const int powder = 2 + static_cast<int>(h * (0.6F + random01()));
        for (int i = 0; i < powder; ++i) {
            const float big = random01() * random01();
            grain(nullptr, x + (random01() - 0.5F) * (6.F + h * 2.F), y + (random01() - 0.5F) * 9.F, (random01() - 0.5F) * (30.F + 60.F * big),
                  -random01() * (18.F + 30.F * big), 0.35F + big * 1.9F + random01() * 0.5F, 0.45F + random01() * 1.1F, 0, stage,
                  random01() * random01() * 1.2F);
        }
    }

    std::array<float, 4> snowColor() {
        const auto v = static_cast<uint32_t>(g_cfg.color->value());
        return {((v >> 16) & 255) / 255.F, ((v >> 8) & 255) / 255.F, (v & 255) / 255.F, g_cfg.opacity->value()};
    }

    std::array<float, 3> shadeColor() {
        const auto v = static_cast<uint32_t>(g_cfg.shade->value());
        return {((v >> 16) & 255) / 255.F, ((v >> 8) & 255) / 255.F, (v & 255) / 255.F};
    }

    float ambient() {
        return g_cfg.ambient->value();
    }

    bool land(float x, float y0, float y1, float radius, float depth) {
        for (auto& [key, l] : g.ledges) {
            if (!l.visible || l.still < 0.5F || x < l.box.x || x > l.box.x + l.box.w)
                continue;
            const float top = l.box.y + l.box.h - l.pile.height(x - l.box.x);
            if (y0 >= top || y1 < top || random01() > 0.6F)
                continue;
            if (g.settling.size() < 200) // about as much snow as the flake itself holds
                g.settling.push_back({key, x - static_cast<float>(l.box.x), radius, depth, radius * radius * 2.5F * g_cfg.rate->value(), 0});
            return true;
        }
        return false;
    }

    void lumps(PHLMONITOR mon, int stage, std::vector<SInstance>& out) {
        const float scale = mon->m_scale;
        const auto  put   = [&](float x, float y, float radius, float depth, float squash) {
            out.push_back({static_cast<float>((x - mon->m_position.x) * scale), static_cast<float>((y - mon->m_position.y) * scale), radius * scale, depth, 0, -squash});
        };
        // settling flakes flatten out and sink into the surface
        for (const auto& f : g.settling) {
            if (stage != 0)
                break;
            const auto it = g.ledges.find(f.ledge);
            if (it == g.ledges.end() || !it->second.visible)
                continue;
            const auto& l = it->second;
            const float k = f.age / SETTLE;
            put(l.box.x + f.x, l.box.y + l.box.h - l.pile.height(f.x) - f.radius * (0.7F - 0.9F * k), f.radius * (1 - 0.25F * k), f.depth, std::max(k, 0.001F));
        }
        for (const auto& p : g.grains)
            if (p.stage == stage)
                put(p.x, p.y, p.radius * std::clamp((p.life - p.age) / 0.35F, 0.F, 1.F), 0.72F, p.squash);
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
