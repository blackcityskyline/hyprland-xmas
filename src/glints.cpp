#include "glints.hpp"

#include <algorithm>
#include <cmath>
#include <random>
#include <vector>

#include <GLES3/gl32.h>

#include <hyprland/src/config/values/types/FloatValue.hpp>
#include <hyprland/src/output/Monitor.hpp>
#include <hyprland/src/render/OpenGL.hpp>
#include <hyprland/src/render/Renderer.hpp>

using Render::GL::g_pHyprOpenGL;

namespace {

    struct SGlint {
        uint64_t owner;
        float    x, y; // global logical
        float    size, tint, age, life;
    };

    struct SInst {
        float x, y, half, shine, tint;
    };

    struct {
        SP<Config::Values::CFloatValue> amount;
        GLuint                          program = 0, vao = 0, vbo = 0;
        std::vector<SGlint>             glints;
    } g;

    float random01() {
        static std::mt19937 rng{std::random_device{}()};
        return std::uniform_real_distribution<float>{0.F, 1.F}(rng);
    }

    void damage(const SGlint& p) {
        g_pHyprRenderer->damageBox(CBox{p.x - p.size - 1, p.y - p.size - 1, p.size * 2 + 2, p.size * 2 + 2});
    }
}

namespace Glints {

    void initConfig(HANDLE handle) {
        using namespace Config::Values;
        g.amount = makeShared<CFloatValue>("plugin:xmas:glint", "sparkles on lying snow", 1.F, SFloatValueOptions{.min = 0.F, .max = 5.F});
        HyprlandAPI::addConfigValueV2(handle, g.amount);
    }

    void initGL(GLuint program) {
        g.program     = program;
        GLint prevVao = 0, prevBuffer = 0;
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuffer);
        glGenVertexArrays(1, &g.vao);
        glGenBuffers(1, &g.vbo);
        glBindVertexArray(g.vao);
        glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
        glEnableVertexAttribArray(0);
        glVertexAttribPointer(0, 4, GL_FLOAT, GL_FALSE, sizeof(SInst), nullptr);
        glVertexAttribDivisor(0, 1);
        glEnableVertexAttribArray(1);
        glVertexAttribPointer(1, 1, GL_FLOAT, GL_FALSE, sizeof(SInst), reinterpret_cast<void*>(offsetof(SInst, tint)));
        glVertexAttribDivisor(1, 1);
        glBindVertexArray(prevVao);
        glBindBuffer(GL_ARRAY_BUFFER, prevBuffer);
    }

    void exitGL() {
        glDeleteProgram(g.program);
        glDeleteVertexArrays(1, &g.vao);
        glDeleteBuffers(1, &g.vbo);
        g.program = 0;
        g.vao = g.vbo = 0;
        g.glints.clear();
    }

    void sprinkle(uint64_t owner, float length, float dt, const std::function<bool(float& x, float& y)>& sample) {
        // about 1.8 a second on every 100 px of snow
        float expected = g.amount->value() * 0.018F * length * dt;
        while (expected > 0 && g.glints.size() < 80) {
            if (random01() < std::min(expected, 1.F)) {
                float x = 0, y = 0;
                if (sample(x, y)) {
                    const float big = random01();
                    g.glints.push_back({owner, x, y, 4.F + 6.F * big * big, random01(), 0, 0.45F + 0.7F * random01()});
                }
            }
            expected -= 1;
        }
    }

    void step(float dt) {
        std::erase_if(g.glints, [dt](SGlint& p) {
            p.age += dt;
            damage(p);
            return p.age >= p.life;
        });
    }

    void forget(uint64_t owner) {
        std::erase_if(g.glints, [owner](const SGlint& p) {
            if (p.owner != owner)
                return false;
            damage(p);
            return true;
        });
    }

    void forget(uint64_t owner, float x, float radius) {
        std::erase_if(g.glints, [=](const SGlint& p) {
            if (p.owner != owner || std::abs(p.x - x) > radius)
                return false;
            damage(p);
            return true;
        });
    }

    void clear() {
        for (const auto& p : g.glints)
            damage(p);
        g.glints.clear();
    }

    void draw(Render::CRenderContext& ctx, PHLMONITOR mon, uint64_t owner, const Vector2D& offset) {
        if (!mon || !g.program)
            return;
        static std::vector<SInst> inst;
        inst.clear();
        const float scale = mon->m_scale;
        for (const auto& p : g.glints) {
            if (p.owner != owner)
                continue;
            const float t     = std::clamp(p.age / p.life, 0.F, 1.F);
            const float swell = std::sin(t * 3.14159265F);
            // the colour drifts while the point is lit
            inst.push_back({static_cast<float>((p.x - mon->m_position.x + offset.x) * scale), static_cast<float>((p.y - mon->m_position.y + offset.y) * scale),
                            p.size * scale, swell * swell, std::fmod(p.tint + t * 0.6F, 1.F)});
        }
        if (inst.empty())
            return;

        GLint prevProgram = 0, prevVao = 0, prevBuffer = 0;
        glGetIntegerv(GL_CURRENT_PROGRAM, &prevProgram);
        glGetIntegerv(GL_VERTEX_ARRAY_BINDING, &prevVao);
        glGetIntegerv(GL_ARRAY_BUFFER_BINDING, &prevBuffer);

        g_pHyprOpenGL->blend(true);
        glUseProgram(g.program);
        glBindVertexArray(g.vao);
        glBindBuffer(GL_ARRAY_BUFFER, g.vbo);
        glBufferData(GL_ARRAY_BUFFER, inst.size() * sizeof(SInst), inst.data(), GL_STREAM_DRAW);
        glUniform2f(glGetUniformLocation(g.program, "uRes"), mon->m_pixelSize.x, mon->m_pixelSize.y);
        for (const auto& rect : ctx.m_data.damage.getRects()) {
            g_pHyprOpenGL->scissor(ctx, &rect);
            glDrawArraysInstanced(GL_TRIANGLE_STRIP, 0, 4, inst.size());
        }
        g_pHyprOpenGL->disableScissor();

        glBindVertexArray(prevVao);
        glBindBuffer(GL_ARRAY_BUFFER, prevBuffer);
        glUseProgram(prevProgram);
    }
}
