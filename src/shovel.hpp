#pragma once
// One cursor shovel shared by every snow surface: after three seconds of
// continuous scooping the capture zone starts growing every second, no cap.
#include <algorithm>
#include <cmath>

namespace Shovel {
    struct SState {
        float lastX = 0, lastY = 0;
        bool  init = false;
        float run = 0, quiet = 0, scale = 1;
        bool  removed = false;
    };

    inline SState& state() {
        static SState s;
        return s;
    }

    inline void update(float x, float y, float dt) {
        auto& s = state();
        if (!s.init) {
            s.init  = true;
            s.lastX = x;
            s.lastY = y;
            s.removed = false;
            return;
        }
        const float dx = x - s.lastX;
        s.lastX = x;
        s.lastY = y;
        const bool moving = std::abs(dx) > 0.5F && std::abs(dx) < 250.F;
        if (!moving || !s.removed) {
            s.quiet += dt;
            if (s.quiet >= 0.20F) {
                s.run   = 0.F;
                s.scale = 1.F;
            }
        } else {
            s.quiet = 0.F;
            s.run += dt;
            const float over = s.run - 3.F;
            s.scale = over > 0.F ? 1.F + over : 1.F;
        }
        s.removed = false;
    }

    inline void hit() {
        state().removed = true;
    }

    inline float scale() {
        return state().scale;
    }

    inline void reset() {
        auto& s = state();
        s.init = false;
        s.run = s.quiet = 0.F;
        s.scale = 1.F;
        s.removed = false;
    }
}
