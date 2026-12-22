#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <random>
#include <unordered_map>
#include <vector>

#include <GLES3/gl32.h>

#include <hyprland/src/SharedDefs.hpp>
#include <hyprland/src/plugins/PluginAPI.hpp>
#include <hyprland/src/config/values/types/BoolValue.hpp>
#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/config/values/types/IntValue.hpp>
#include <hyprland/src/event/EventBus.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopManager.hpp>
#include <hyprland/src/managers/eventLoop/EventLoopTimer.hpp>
#include <hyprland/src/managers/fullscreen/FullscreenController.hpp>
#include <hyprland/src/managers/input/InputManager.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/render/Context.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>
#include <hyprland/src/render/pass/PassElement.hpp>
#include <hyprland/src/state/MonitorState.hpp>

#include "garland.hpp"

extern "C" {
#include <lua.h>
}

using Render::GL::g_pHyprOpenGL;

namespace {

    HANDLE g_handle = nullptr;

    struct {
        SP<Config::Values::CBoolValue>  enabled, snow, pauseFullscreen, fullRedraw;
        SP<Config::Values::CFloatValue> density, size, speed, wind, cursorWind, cursorPush;
        SP<Config::Values::CIntValue>   fps, idleTimeout;
    } g_cfg;

    // What the GPU gets per flake, in monitor pixels.
    struct SInstance {
        float x, y, radius, depth, angle;
    };

    // Simulation state, in monitor-local logical coordinates.
    struct SFlake {
        float     x, y, depth, variance, phase;
        CBox      box; // area covered by the last drawn position
        SInstance drawn;
    };

    std::unordered_map<int64_t, std::vector<SFlake>> g_flakes; // by monitor id

    struct {
        bool                                  hidden = false; // toggled at runtime
        GLuint                                program = 0, vao = 0, vbo = 0;
        std::chrono::steady_clock::time_point start, last;
        float                                 windSpeed = 0.F, gust = 0.F;
        double                                lastCursorX = 0;
        std::chrono::steady_clock::time_point lastInput;
        float                                 snowClock = 0.F; // stands still while the snow does
        bool                                  resting = false;
        std::array<CHyprSignalListener, 4>    input;
        SP<CEventLoopTimer>                   timer;
        CHyprSignalListener                   stage;
        SP<IPC::Socket1::SCommand>            command;
    } g_state;

    const char* VERT =
#include "flake.vert"
        ;

    const char* FRAG =
#include "flake.frag"
        ;

    const char* PRIM_VERT =
#include "prim.vert"
        ;

    const char* PRIM_FRAG =
#include "prim.frag"
        ;

    float random01() {
        static std::mt19937 rng{std::random_device{}()};
        return std::uniform_real_distribution<float>{0.F, 1.F}(rng);
    }

    bool master() {
        return !g_state.hidden && g_cfg.enabled->value();
    }

    bool active() {
        return master() && g_cfg.snow->value();
    }

    bool visibleOn(PHLMONITOR mon) {
        return active() && !(g_cfg.pauseFullscreen->value() && Fullscreen::controller()->hasFullscreen(mon));
    }

    GLuint compile(GLenum type, const char* src) {
        const GLuint s = glCreateShader(type);
        glShaderSource(s, 1, &src, nullptr);
        glCompileShader(s);
        GLint ok = 0;
        glGetShaderiv(s, GL_COMPILE_STATUS, &ok);
        if (!ok) {
            char log[1024] = {};
            glGetShaderInfoLog(s, sizeof(log), nullptr, log);
            glDeleteShader(s);
            throw std::runtime_error(std::string{"[xmas] shader: "} + log);
        }
        return s;
    }

    GLuint link(const char* vertex, const char* fragment) {
        const GLuint vs      = compile(GL_VERTEX_SHADER, vertex);
        const GLuint fs      = compile(GL_FRAGMENT_SHADER, fragment);
        const GLuint program = glCreateProgram();
        glAttachShader(program, vs);
        glAttachShader(program, fs);
        glLinkProgram(program);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint ok = 0;
        glGetProgramiv(program, GL_LINK_STATUS, &ok);
        if (!ok)
            throw std::runtime_error("[xmas] shader link failed");
        return program;
    }

    void initGL() {
        g_pHyprOpenGL->makeEGLCurrent();
        g_state.program = link(VERT, FRAG);
        Garland::initGL(link(PRIM_VERT, PRIM_FRAG));
        GLint prevVao = 0, prevBuffer = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuffer);
        glGenVertexArrays(1, &g_state.vao);
        glGenBuffers(1, &g_state.vbo);
        glBindVertexArray(g_state.vao);
        for (GLuint i = 0; i < 2; ++i) {
            glEnableVertexAttribArray(i);
            glVertexAttribDivisor(i, 1);
        }
        glBindVertexArray(prevVao);
        glBindBuffer(GL_ARRAY_BUFFER, prevBuffer);
    }

    void pointAttributes(size_t first) {
        const auto base = first * sizeof(SInstance);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(SInstance), reinterpret_cast<void*>(base));
        glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, sizeof(SInstance), reinterpret_cast<void*>(base + offsetof(SInstance, angle)));
    }

    class CSnowPassElement : public IPassElement {
      public:
        std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
            const auto mon = ctx.m_data.pMonitor.lock();
            if (!mon)
                return {};

            const auto it = g_flakes.find(mon->m_id);
            if (it == g_flakes.end())
                return {};

            // Draw only inside damaged rects, otherwise translucent flakes would stack up.
            // Group the flakes by rect so that empty rects cost no draw call.
            static std::vector<SInstance> instances;
            struct SBatch {
                pixman_box32_t rect;
                size_t         first, count;
            };
            static std::vector<SBatch> batches;
            instances.clear();
            batches.clear();

            for (const auto& rect : ctx.m_data.damage.getRects()) {
                const size_t first = instances.size();
                for (const auto& f : it->second) {
                    const auto& d    = f.drawn;
                    const float half = d.radius * 2.1F + 1.F;
                    if (d.x + half > rect.x1 && d.x - half < rect.x2 && d.y + half > rect.y1 && d.y - half < rect.y2)
                        instances.push_back(d);
                }
                if (instances.size() > first)
                    batches.push_back({rect, first, instances.size() - first});
            }
            if (batches.empty())
                return {};

            // Hyprland caches GL bindings, so put back whatever was there.
            GLint prevProgram = 0, prevVao = 0, prevBuffer = 0;
            glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
            glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuffer);

            g_pHyprOpenGL->blend(true);
            glUseProgram(g_state.program);
            glBindVertexArray(g_state.vao);
            glBindBuffer(GL_ARRAY_BUFFER, g_state.vbo);
            glBufferData(GL_ARRAY_BUFFER, instances.size() * sizeof(SInstance), instances.data(), GL_STREAM_DRAW);
            glUniform2f(glGetUniformLocation(g_state.program, "uRes"), mon->m_pixelSize.x, mon->m_pixelSize.y);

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
            return "CXmasSnowPassElement";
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

    void damageAll() {
        for (const auto& mon : State::monitorState()->monitors())
            g_pHyprRenderer->damageMonitor(mon);
    }

    // Wind = constant breeze + gusts from horizontal cursor movement.
    void stepWind(float dt) {
        const double x      = g_pInputManager->getMouseCoordsInternal().x;
        const float  moved  = static_cast<float>(x - g_state.lastCursorX);
        g_state.lastCursorX = x;

        g_state.gust = std::clamp(g_state.gust + moved * g_cfg.cursorWind->value(), -600.F, 600.F);
        g_state.gust *= std::exp(-dt * 1.5F);
        g_state.windSpeed = g_cfg.wind->value() + g_state.gust;
    }

    SFlake spawn(float x, float y) {
        const float depth = random01();
        return SFlake{.x = x, .y = y, .depth = depth, .variance = random01(), .phase = random01() * 6.28F, .box = {}, .drawn = {}};
    }

    // Moves every flake and damages just the pixels it left and entered.
    void stepFlakes(PHLMONITOR mon, float dt, float time) {
        const float  w     = mon->m_size.x, h = mon->m_size.y;
        const float  scale = mon->m_scale;
        auto&        flakes = g_flakes[mon->m_id];

        const size_t want = static_cast<size_t>(g_cfg.density->value() * w * h / 5000.F);
        while (flakes.size() > want) {
            g_pHyprRenderer->damageBox(flakes.back().box);
            flakes.pop_back();
        }
        while (flakes.size() < want)
            flakes.push_back(spawn(random01() * w, random01() * h));

        const auto  cursor = g_pInputManager->getMouseCoordsInternal() - mon->m_position;
        const float push   = g_cfg.cursorPush->value();
        const float speed  = g_cfg.speed->value();

        // Many small rects cost CPU (the compositor redraws every surface once per rect),
        // one full rect costs GPU. Which is cheaper depends on the machine.
        const bool full = g_cfg.fullRedraw->value();

        for (auto& f : flakes) {
            const float radius = (1.1F + 3.1F * f.depth) * (0.7F + 0.6F * f.variance) * g_cfg.size->value();

            f.y += (22.F + 48.F * f.depth) * speed * dt;
            f.x += g_state.windSpeed * (0.35F + 0.65F * f.depth) * dt;
            f.x = std::fmod(f.x + w, w);
            if (f.y > h + 12.F)
            {
                const CBox old = f.box;
                f              = spawn(random01() * w, -12.F);
                f.box          = old;
            }

            float x = f.x + std::sin(time * (0.4F + f.variance) + f.phase) * (6.F + 14.F * f.depth);
            float y = f.y;

            if (push > 0.F) { // flakes bend around the cursor
                const float dx = x - cursor.x, dy = y - cursor.y;
                const float len = std::hypot(dx, dy);
                if (len < push && len > 0.01F) {
                    const float k = 1.F - len / push;
                    x += dx / len * k * k * push * 0.45F;
                    y += dy / len * k * k * push * 0.45F;
                }
            }

            const float half = radius * 2.1F + 2.F;
            const CBox  box  = {mon->m_position.x + x - half, mon->m_position.y + y - half, half * 2, half * 2};

            // One rect for a small step, two after a jump (respawn or wrap).
            if (full)
                ; // damaged once, below
            else if (std::abs(box.x - f.box.x) < 24 && std::abs(box.y - f.box.y) < 24) {
                const double x1 = std::min(box.x, f.box.x), y1 = std::min(box.y, f.box.y);
                g_pHyprRenderer->damageBox(CBox{x1, y1, std::max(box.x + box.w, f.box.x + f.box.w) - x1, std::max(box.y + box.h, f.box.y + f.box.h) - y1});
            } else {
                g_pHyprRenderer->damageBox(f.box);
                g_pHyprRenderer->damageBox(box);
            }

            f.box   = box;
            f.drawn = {x * scale, y * scale, radius * scale, f.depth, time * (f.variance - 0.5F) * 0.8F + f.phase};
        }

        if (full)
            g_pHyprRenderer->damageMonitor(mon);
    }

    // 1 while someone is around, easing to 0 over three seconds after the idle timeout.
    float liveliness(std::chrono::steady_clock::time_point now) {
        const auto timeout = static_cast<float>(g_cfg.idleTimeout->value());
        if (timeout <= 0)
            return 1.F;
        const float idle = std::chrono::duration<float>(now - g_state.lastInput).count();
        return std::clamp((timeout + 3.F - idle) / 3.F, 0.F, 1.F);
    }

    void onInput() {
        g_state.lastInput = std::chrono::steady_clock::now();
        if (g_state.resting && g_state.timer) {
            g_state.resting = false;
            g_state.timer->updateTimeout(std::chrono::milliseconds(1));
        }
    }

    void onTick(SP<CEventLoopTimer> self, void*) {
        const auto  now  = std::chrono::steady_clock::now();
        const float time = std::chrono::duration<float>(now - g_state.start).count();
        const int   snowStep = 1000 / static_cast<int>(g_cfg.fps->value());

        const float pace = liveliness(now);
        g_state.resting  = pace <= 0.F;
        const bool snowing = active() && !g_state.resting;

        if (snowing) {
            const float dt = std::chrono::duration<float>(now - g_state.last).count();
            // The timer may run faster for the garland; snow keeps its own rate.
            if (dt * 1000 >= snowStep - 4) {
                g_state.last = now;
                const float step = std::min(dt, 0.1F) * pace;
                stepWind(step);
                g_state.snowClock += step;
                for (const auto& mon : State::monitorState()->monitors()) {
                    if (visibleOn(mon))
                        stepFlakes(mon, step, g_state.snowClock);
                }
            }
        }

        const int garlandStep = Garland::tick(time, master(), !g_state.resting);
        const int ms          = std::min(snowing ? snowStep : 250, garlandStep);
        self->updateTimeout(std::chrono::milliseconds(ms));
    }

    void toggle() {
        g_state.hidden = !g_state.hidden;
        damageAll();
    }

    int luaToggle(lua_State*) {
        toggle();
        return 0;
    }

    void addValue(SP<Config::Values::IValue> v) {
        HyprlandAPI::addConfigValueV2(g_handle, v);
    }

    void initConfig() {
        using namespace Config::Values;
        addValue(g_cfg.enabled = makeShared<CBoolValue>("plugin:xmas:enabled", "master switch", true));
        addValue(g_cfg.snow = makeShared<CBoolValue>("plugin:xmas:snow", "falling snow", true));
        addValue(g_cfg.pauseFullscreen = makeShared<CBoolValue>("plugin:xmas:pause_fullscreen", "hide under fullscreen windows", true));
        addValue(g_cfg.fullRedraw = makeShared<CBoolValue>("plugin:xmas:full_redraw", "redraw the whole screen: less CPU, more GPU", true));
        addValue(g_cfg.idleTimeout = makeShared<CIntValue>("plugin:xmas:idle_timeout", "seconds without input before the animation stops, 0 never", 60, SIntValueOptions{.min = 0, .max = 3600}));
        addValue(g_cfg.density = makeShared<CFloatValue>("plugin:xmas:density", "snow density", 0.45F, SFloatValueOptions{.min = 0.F, .max = 1.F}));
        addValue(g_cfg.size = makeShared<CFloatValue>("plugin:xmas:size", "flake size", 1.F, SFloatValueOptions{.min = 0.3F, .max = 3.F}));
        addValue(g_cfg.speed = makeShared<CFloatValue>("plugin:xmas:speed", "fall speed", 1.F, SFloatValueOptions{.min = 0.F, .max = 4.F}));
        addValue(g_cfg.wind = makeShared<CFloatValue>("plugin:xmas:wind", "constant wind, px/s", 12.F, SFloatValueOptions{.min = -300.F, .max = 300.F}));
        addValue(g_cfg.cursorWind = makeShared<CFloatValue>("plugin:xmas:cursor_wind", "cursor gust strength", 1.F, SFloatValueOptions{.min = 0.F, .max = 10.F}));
        addValue(g_cfg.cursorPush = makeShared<CFloatValue>("plugin:xmas:cursor_push", "cursor push radius, px", 90.F, SFloatValueOptions{.min = 0.F, .max = 400.F}));
        addValue(g_cfg.fps = makeShared<CIntValue>("plugin:xmas:fps", "animation frame rate", 30, SIntValueOptions{.min = 10, .max = 240}));
    }
}

APICALL EXPORT std::string PLUGIN_API_VERSION() {
    return HYPRLAND_API_VERSION;
}

APICALL EXPORT PLUGIN_DESCRIPTION_INFO PLUGIN_INIT(HANDLE handle) {
    g_handle = handle;

    if (std::string{__hyprland_api_get_hash()} != std::string{__hyprland_api_get_client_hash()}) {
        HyprlandAPI::addNotification(handle, "[xmas] built for another Hyprland version, rebuild it", CHyprColor{1.0, 0.2, 0.2, 1.0}, 8000);
        throw std::runtime_error("[xmas] version mismatch");
    }

    initConfig();
    Garland::initConfig(handle);
    initGL();

    g_state.start = g_state.last = g_state.lastInput = std::chrono::steady_clock::now();

    auto& input      = Event::bus()->m_events.input;
    g_state.input[0] = input.mouse.move.listen([](Vector2D, Event::SCallbackInfo&) { onInput(); });
    g_state.input[1] = input.mouse.button.listen([](IPointer::SButtonEvent, Event::SCallbackInfo&) { onInput(); });
    g_state.input[2] = input.mouse.axis.listen([](IPointer::SAxisEvent, Event::SCallbackInfo&) { onInput(); });
    g_state.input[3] = input.keyboard.key.listen([](const IKeyboard::SKeyEvent&, Event::SCallbackInfo&) { onInput(); });
    g_state.lastCursorX          = g_pInputManager->getMouseCoordsInternal().x;

    g_state.stage = Event::bus()->m_events.render.stage.listen([](Event::SRenderStageEvent event) {
        if (!event.context || !event.monitor)
            return;
        if (event.stage == RENDER_POST_WINDOW && master()) {
            const float time = std::chrono::duration<float>(std::chrono::steady_clock::now() - g_state.start).count();
            Garland::onPostWindow(event.context->get(), event.monitor, time);
        }
        if (event.stage != RENDER_POST_WINDOWS || !visibleOn(event.monitor))
            return;
        event.context->get().m_pass.add(makeUnique<CSnowPassElement>());
    });

    g_state.timer = makeShared<CEventLoopTimer>(std::chrono::milliseconds(16), onTick, nullptr);
    g_pEventLoopManager->addTimer(g_state.timer);

    g_state.command = HyprlandAPI::registerHyprCtlCommand(handle,
                                                          IPC::Socket1::SCommand{
                                                              .name    = "xmas",
                                                              .match   = IPC::Socket1::COMMAND_MATCH_PREFIX,
                                                              .handler = [](const IPC::Socket1::SRequest& req) -> IPC::Socket1::SResponse {
                                                                  if (!req.command.ends_with("toggle"))
                                                                      return {"usage: hyprctl xmas toggle"};
                                                                  toggle();
                                                                  return {"ok"};
                                                              },
                                                          });
    HyprlandAPI::addLuaFunction(handle, "xmas", "toggle", luaToggle);

    return {"xmas", "New Year effects", "blackcityskyline", "0.2"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    g_state.stage.reset();
    for (auto& listener : g_state.input)
        listener.reset();
    g_pEventLoopManager->removeTimer(g_state.timer);
    g_state.timer.reset();
    HyprlandAPI::unregisterHyprCtlCommand(g_handle, g_state.command);

    g_pHyprOpenGL->makeEGLCurrent();
    Garland::exitGL();
    glDeleteProgram(g_state.program);
    glDeleteVertexArrays(1, &g_state.vao);
    glDeleteBuffers(1, &g_state.vbo);
    g_flakes.clear();
    damageAll();
}
