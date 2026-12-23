#pragma once
// A snowdrift along one ledge: a row of heights. No Hyprland here.
#include <algorithm>
#include <cmath>
#include <vector>

class CPile {
  public:
    static constexpr float COL = 5; // px between samples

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

    // Snow of the given area (px²) lands at x.
    void deposit(float x, float area) {
        static constexpr float W[] = {1, 3, 4, 3, 1};
        for (int k = -2; k <= 2; ++k)
            raise(x + k * COL, area * W[k + 2] / 12 / COL, m_max);
        relax();
    }

    // A blade at x, `level` px above the ledge, moving in `dir`: what stands higher is pushed ahead.
    // Returns the height·px pushed over the end of the ledge.
    float plough(float x, float level, int dir) {
        float cut = 0;
        for (size_t i = 0; i < m_h.size(); ++i)
            if (std::abs(i * COL - x) <= 10 && m_h[i] > level) {
                cut += m_h[i] - level;
                m_h[i] = level;
            }
        if (cut <= 0)
            return 0;
        // the heap ahead of the blade: what a column can't hold rides on, and off the end
        const float share = cut / 6;
        for (int k = 0; cut > 0.01F; ++k) {
            const float at = x + dir * (14 + k * COL);
            if (at < 0 || at > m_width)
                break;
            cut -= raise(at, std::min(cut, share), m_max * 2);
        }
        const float spilled = std::max(cut, 0.F);
        relax(); // the heap slumps into a rounded shape
        relax();
        return spilled * COL;
    }

    // Everything lets go at once.
    std::vector<SChunk> shed() {
        std::vector<SChunk> out;
        for (size_t i = 0; i + 2 < m_h.size(); i += 3) {
            const float h = (m_h[i] + m_h[i + 1] + m_h[i + 2]) / 3;
            if (h > 1.2F)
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

    float width() const {
        return m_width;
    }
    float maxHeight() const {
        return m_max;
    }
    const std::vector<float>& samples() const {
        return m_h;
    }

  private:
    // Nothing piles up right at the rounded corners.
    float raise(float x, float by, float limit) {
        if (x < 0 || x > m_width)
            return 0;
        const size_t i   = std::min(static_cast<size_t>(x / COL + 0.5F), m_h.size() - 1);
        // an uneven ceiling and rounded ends, so a full ledge doesn't turn into a plank
        const float  edge = std::clamp(std::min<float>(i * COL, m_width - i * COL) / 26, 0.F, 1.F);
        const float  wavy = 0.7F + 0.2F * std::sin(i * 0.21F + 1.3F) + 0.1F * std::sin(i * 0.67F);
        const float  cap  = limit * wavy * std::sqrt(edge);
        const float taken = std::clamp(cap - m_h[i], 0.F, by);
        m_h[i] += taken;
        return taken;
    }

    // Slopes steeper than snow can hold slide down.
    void relax() {
        for (int pass = 0; pass < 2; ++pass)
            for (size_t i = 1; i < m_h.size(); ++i) {
                const float d = m_h[i] - m_h[i - 1];
                if (std::abs(d) > 2) {
                    const float move = std::copysign((std::abs(d) - 2) / 2, d);
                    m_h[i] -= move;
                    m_h[i - 1] += move;
                }
            }
    }

    std::vector<float> m_h;
    float              m_width = 0, m_max = 16;
};
