#pragma once
// Notices the cursor being swirled in circles. No Hyprland here.
#include <algorithm>
#include <cmath>

class CSpin {
  public:
    // Feed the cursor position every tick. Returns the current boost, 0..1.
    float update(float x, float y, float dt, float turnsNeeded) {
        constexpr float PI = 3.14159265F;
        const float     dx = x - m_x, dy = y - m_y;
        m_calm += dt;
        if (std::hypot(dx, dy) >= 6) {
            const float heading = std::atan2(dy, dx);
            if (m_moving) {
                const float delta = std::remainder(heading - m_heading, 2 * PI);
                if (std::abs(delta) < 2.6F) { // a U-turn is a shake, not a circle
                    m_turned += delta;
                    if (std::abs(delta) > 0.12F && delta * m_turned > 0)
                        m_calm = 0;
                }
            }
            m_heading = heading;
            m_moving  = true;
            m_x       = x;
            m_y       = y;
            m_still   = 0;
        } else
            m_still += dt;

        // stopped, went straight or turned back: start counting anew
        if (m_still > 0.3F || m_calm > 0.5F) {
            m_turned  = 0;
            m_engaged = false;
            m_calm    = 0;
            if (m_still > 0.3F)
                m_moving = false;
        }
        if (std::abs(m_turned) >= turnsNeeded * 2 * PI)
            m_engaged = true;

        if (m_engaged)
            m_boost += (1 - m_boost) * (1 - std::exp(-dt / 1.2F));
        else
            m_boost *= std::exp(-dt / 1.8F);
        return m_boost;
    }

  private:
    float m_x = 0, m_y = 0, m_heading = 0, m_turned = 0, m_still = 0, m_calm = 0, m_boost = 0;
    bool  m_moving = false, m_engaged = false;
};
