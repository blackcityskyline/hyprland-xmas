#include <algorithm>
#include <chrono>
#include <cmath>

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

extern "C" {
#include <lua.h>
}

using Render::GL::g_pHyprOpenGL;

namespace {

    HANDLE g_handle = nullptr;

    struct {
        SP<Config::Values::CBoolValue>  enabled, snow, pauseFullscreen;
        SP<Config::Values::CFloatValue> density, size, speed, wind, cursorWind, cursorPush;
        SP<Config::Values::CIntValue>   fps;
    } g_cfg;

    struct {
        bool                                  hidden = false; // toggled at runtime
        GLuint                                program = 0, vao = 0;
        std::chrono::steady_clock::time_point start, last;
        float                                 drift = 0.F, gust = 0.F;
        double                                lastCursorX = 0;
        SP<CEventLoopTimer>                   timer;
        CHyprSignalListener                   stage;
        SP<IPC::Socket1::SCommand>            command;
    } g_state;

    const char* VERT = R"GLSL(#version 300 es
void main() {
    vec2 p = vec2((gl_VertexID << 1) & 2, gl_VertexID & 2);
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

    const char* FRAG =
#include "snow.frag"
        ;

    bool active() {
        return !g_state.hidden && g_cfg.enabled->value() && g_cfg.snow->value();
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

    void initGL() {
        g_pHyprOpenGL->makeEGLCurrent();
        const GLuint vs = compile(GL_VERTEX_SHADER, VERT);
        const GLuint fs = compile(GL_FRAGMENT_SHADER, FRAG);
        g_state.program = glCreateProgram();
        glAttachShader(g_state.program, vs);
        glAttachShader(g_state.program, fs);
        glLinkProgram(g_state.program);
        glDeleteShader(vs);
        glDeleteShader(fs);
        GLint ok = 0;
        glGetProgramiv(g_state.program, GL_LINK_STATUS, &ok);
        if (!ok)
            throw std::runtime_error("[xmas] shader link failed");
        glGenVertexArrays(1, &g_state.vao);
    }

    void uniform(const char* name, float v) {
        glUniform1f(glGetUniformLocation(g_state.program, name), v);
    }

    class CSnowPassElement : public IPassElement {
      public:
        std::vector<UP<IPassElement>> draw(Render::CRenderContext& ctx) override {
            const auto mon = ctx.m_data.pMonitor.lock();
            if (!mon)
                return {};

            // Hyprland caches the bound program, so put back whatever was there.
            GLint prevProgram = 0, prevVao = 0;
            glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
            glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);

            g_pHyprOpenGL->blend(true);
            glUseProgram(g_state.program);
            glBindVertexArray(g_state.vao);

            const auto  cursor = (g_pInputManager->getMouseCoordsInternal() - mon->m_position) * mon->m_scale;
            const float time   = std::chrono::duration<float>(std::chrono::steady_clock::now() - g_state.start).count();

            glUniform2f(glGetUniformLocation(g_state.program, "uRes"), mon->m_pixelSize.x, mon->m_pixelSize.y);
            glUniform2f(glGetUniformLocation(g_state.program, "uCursor"), cursor.x, cursor.y);
            uniform("uTime", time);
            uniform("uDrift", g_state.drift * mon->m_scale);
            uniform("uDensity", g_cfg.density->value());
            uniform("uSize", g_cfg.size->value());
            uniform("uSpeed", g_cfg.speed->value());
            uniform("uPush", g_cfg.cursorPush->value() * mon->m_scale);
            uniform("uScale", mon->m_scale);

            // Only touch damaged pixels, otherwise translucent flakes would stack up.
            for (const auto& rect : ctx.m_data.damage.getRects()) {
                g_pHyprOpenGL->scissor(ctx, &rect);
                glDrawArrays(GL_TRIANGLES, 0, 3);
            }
            g_pHyprOpenGL->disableScissor();

            glBindVertexArray(prevVao);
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
    void stepWind() {
        const auto  now = std::chrono::steady_clock::now();
        const float dt  = std::min(std::chrono::duration<float>(now - g_state.last).count(), 0.1F);
        g_state.last    = now;

        const double x      = g_pInputManager->getMouseCoordsInternal().x;
        const float  moved  = static_cast<float>(x - g_state.lastCursorX);
        g_state.lastCursorX = x;

        g_state.gust = std::clamp(g_state.gust + moved * g_cfg.cursorWind->value(), -600.F, 600.F);
        g_state.gust *= std::exp(-dt * 1.5F);
        g_state.drift += (g_cfg.wind->value() + g_state.gust) * dt;
    }

    void onTick(SP<CEventLoopTimer> self, void*) {
        if (active()) {
            stepWind();
            damageAll();
        }
        // Idle slowly while hidden, so config changes are still picked up.
        const int ms = active() ? 1000 / static_cast<int>(g_cfg.fps->value()) : 500;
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
        addValue(g_cfg.density = makeShared<CFloatValue>("plugin:xmas:density", "snow density", 0.45F, SFloatValueOptions{.min = 0.F, .max = 1.F}));
        addValue(g_cfg.size = makeShared<CFloatValue>("plugin:xmas:size", "flake size", 1.F, SFloatValueOptions{.min = 0.3F, .max = 3.F}));
        addValue(g_cfg.speed = makeShared<CFloatValue>("plugin:xmas:speed", "fall speed", 1.F, SFloatValueOptions{.min = 0.F, .max = 4.F}));
        addValue(g_cfg.wind = makeShared<CFloatValue>("plugin:xmas:wind", "constant wind, px/s", 12.F, SFloatValueOptions{.min = -300.F, .max = 300.F}));
        addValue(g_cfg.cursorWind = makeShared<CFloatValue>("plugin:xmas:cursor_wind", "cursor gust strength", 1.F, SFloatValueOptions{.min = 0.F, .max = 10.F}));
        addValue(g_cfg.cursorPush = makeShared<CFloatValue>("plugin:xmas:cursor_push", "cursor push radius, px", 90.F, SFloatValueOptions{.min = 0.F, .max = 400.F}));
        addValue(g_cfg.fps = makeShared<CIntValue>("plugin:xmas:fps", "animation frame rate", 60, SIntValueOptions{.min = 10, .max = 240}));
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
    initGL();

    g_state.start = g_state.last = std::chrono::steady_clock::now();
    g_state.lastCursorX          = g_pInputManager->getMouseCoordsInternal().x;

    g_state.stage = Event::bus()->m_events.render.stage.listen([](Event::SRenderStageEvent event) {
        if (event.stage != RENDER_POST_WINDOWS || !event.context || !event.monitor || !visibleOn(event.monitor))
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

    return {"xmas", "New Year effects", "blackcityskyline", "0.1"};
}

APICALL EXPORT void PLUGIN_EXIT() {
    g_state.stage.reset();
    g_pEventLoopManager->removeTimer(g_state.timer);
    g_state.timer.reset();
    HyprlandAPI::unregisterHyprCtlCommand(g_handle, g_state.command);

    g_pHyprOpenGL->makeEGLCurrent();
    glDeleteProgram(g_state.program);
    glDeleteVertexArrays(1, &g_state.vao);
    damageAll();
}
