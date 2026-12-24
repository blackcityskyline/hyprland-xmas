#pragma once
// A snowdrift along one ledge: a row of heights. No Hyprland here.
#include <algorithm>
#include <cmath>
#include <vector>

class CPile {
  public:
    static constexpr float COL = 4; // px between samples

    struct SChunk {
        float x, height;
    };

    // A new width starts an empty ledge.
    void shape(float width, float maxHeight) {
        const size_t n = static_cast<size_t>(std::max(width, 0.F) / COL) + 2;
        if (n != m_h.size())
            m_h.assign(n, 0);
        m_width = width;
        m_max   = maxHeight;
    }

    float height(float x) const {
        if (x < 0 || x > m_width || m_h.size() < 2)
            return 0;
        const float  t = x / COL;
        const size_t i = std::min(static_cast<size_t>(t), m_h.size() - 2);
        return m_h[i] + (m_h[i + 1] - m_h[i]) * (t - i);
    }

    // Snow of the given area (px²) comes to rest at x, spread softly around it.
    void deposit(float x, float area) {
        const float t = x / COL;
        const int   i = static_cast<int>(std::floor(t));
        const float f = t - i;
        // a [1 2 1] brush placed between the two nearest columns
        const float w[] = {1 - f, 2 - f, 1 + f, f};
        for (int k = 0; k < 4; ++k)
            raise((i - 1 + k) * COL, area * w[k] / 4 / COL, m_max);
    }

    // A rounded scoop at x whose bottom is `level` px above the ledge.
    // Takes out what stands higher and returns it, px².
    float dig(float x, float level, float radius = 14.F) {
        const float R   = std::max(radius, 1.F);
        float       cut = 0;
        for (size_t i = 0; i < m_h.size(); ++i) {
            const float dx = (i * COL - x) / R;
            if (std::abs(dx) > 1)
                continue;
            const float floor = level + dx * dx * 7 * (R / 14.F);
            if (m_h[i] <= floor)
                continue;
            const float take = (m_h[i] - floor) * 0.92F; // snow never comes off quite clean
            m_h[i] -= take;
            cut += take;
        }
        return cut * COL;
    }

    // Heaps `area` in front of a blade at x moving in `dir`.
    // Returns what rode over the end of the ledge, px².
    float push(float x, int dir, float area) {
        float       left  = area / COL;
        const float share = left / 4;
        for (int k = 0; left > 0.01F; ++k) {
            const float at = x + dir * (17 + k * COL);
            if (at < 0 || at > m_width)
                break;
            left -= raise(at, std::min(left, share), m_max * 1.8F);
        }
        return std::max(left, 0.F) * COL;
    }

    // Slopes steeper than snow can hold slide down, a little on every call.
    bool slump() {
        bool moved = false;
        m_leftward = !m_leftward; // alternate, or heaps creep to one side
        for (size_t n = 1; n < m_h.size(); ++n) {
            const size_t i = m_leftward ? m_h.size() - n : n;
            const float  d = m_h[i] - m_h[i - 1];
            if (std::abs(d) <= 2.2F)
                continue;
            const float move = std::copysign((std::abs(d) - 2.2F) * 0.3F, d);
            m_h[i] -= move;
            m_h[i - 1] += move;
            moved |= std::abs(move) > 0.03F;
        }
        return moved;
    }

    // Everything lets go at once.
    std::vector<SChunk> shed() {
        std::vector<SChunk> out;
        for (size_t i = 0; i + 2 < m_h.size(); i += 3) {
            const float h = (m_h[i] + m_h[i + 1] + m_h[i + 2]) / 3;
            if (h > 0.8F)
                out.push_back({(i + 1) * COL, h});
        }
        std::fill(m_h.begin(), m_h.end(), 0.F);
        return out;
    }

    float area() const {
        float a = 0;
        for (float h : m_h)
            a += h * COL;
        return a;
    }

    float maxHeight() const {
        return m_max;
    }
    const std::vector<float>& samples() const {
        return m_h;
    }

  private:
    // An uneven ceiling and rounded ends, so a full ledge doesn't turn into a plank.
    float raise(float x, float by, float limit) {
        if (x < 0 || x > m_width || by <= 0)
            return 0;
        const size_t i     = std::min(static_cast<size_t>(x / COL + 0.5F), m_h.size() - 1);
        const float  edge  = std::clamp(std::min<float>(i * COL, m_width - i * COL) / 26, 0.F, 1.F);
        const float  wavy  = 0.7F + 0.2F * std::sin(i * 0.17F + 1.3F) + 0.1F * std::sin(i * 0.53F);
        const float  cap   = limit * wavy * std::sqrt(edge);
        const float  taken = std::clamp(cap - m_h[i], 0.F, by);
        m_h[i] += taken;
        return taken;
    }

    std::vector<float> m_h;
    float              m_width = 0, m_max = 16;
    bool               m_leftward = false;
};
