#pragma once
// Snow lying on a contour of any shape: a row of heights along its length.
// Pure geometry, no Hyprland or GL here. Coordinates are global logical px.
#include <algorithm>
#include <cmath>
#include <utility>
#include <vector>

class CCurvePile {
  public:
    static constexpr float COL = 5; // px between samples

    struct SPoint {
        float x, y, nx, ny; // surface point and outward normal (snow side)
    };
    struct SSpill {
        float x, y, h;
    };

    void build(const std::vector<std::pair<float, float>>& poly, float maxHeight, float hintX = 0, float hintY = 0) {
        m_max = maxHeight;
        m_p.clear();
        m_h.clear();
        if (poly.size() < 2)
            return;

        std::vector<float> acc(poly.size(), 0);
        for (size_t i = 1; i < poly.size(); ++i)
            acc[i] = acc[i - 1] + std::hypot(poly[i].first - poly[i - 1].first, poly[i].second - poly[i - 1].second);
        const float total = acc.back();
        if (total < COL * .5F)
            return;

        const size_t n = std::max<size_t>(2, static_cast<size_t>(std::round(total / COL)) + 1);
        m_p.resize(n);
        m_h.assign(n, 0);
        size_t seg = 1;
        for (size_t i = 0; i < n; ++i) {
            const float s = total * i / (n - 1);
            while (seg + 1 < poly.size() && acc[seg] < s)
                ++seg;
            const float len = acc[seg] - acc[seg - 1];
            const float t   = len > 0 ? std::clamp((s - acc[seg - 1]) / len, 0.F, 1.F) : 0.F;
            m_p[i]          = {poly[seg - 1].first + (poly[seg].first - poly[seg - 1].first) * t,
                               poly[seg - 1].second + (poly[seg].second - poly[seg - 1].second) * t, 0, -1};
        }
        for (int pass = 0; pass < 4; ++pass) {
            SPoint prev = m_p.front();
            for (size_t i = 1; i + 1 < n; ++i) {
                const SPoint cur = m_p[i];
                m_p[i].x         = (prev.x + 2 * cur.x + m_p[i + 1].x) / 4;
                m_p[i].y         = (prev.y + 2 * cur.y + m_p[i + 1].y) / 4;
                prev             = cur;
            }
        }
        // tangent from neighbours a few samples away; normal is the upward/left side of the left-to-right contour
        for (size_t i = 0; i < n; ++i) {
            const auto& a = m_p[std::max<size_t>(i, 3) - 3];
            const auto& b = m_p[std::min(i + 3, n - 1)];
            const float dx = b.x - a.x, dy = b.y - a.y, l = std::hypot(dx, dy);
            m_p[i].nx = l > 0 ? dy / l : 0;
            m_p[i].ny = l > 0 ? -dx / l : -1;
        }
        // keep the snow on the requested side even if a contour came in backwards
        float meanX = 0, meanY = 0;
        for (const auto& p : m_p) {
            meanX += p.nx;
            meanY += p.ny;
        }
        const bool flip = (hintX != 0 || hintY != 0) ? (meanX * hintX + meanY * hintY < 0) : (meanY > 0);
        if (flip)
            for (auto& p : m_p) {
                p.nx = -p.nx;
                p.ny = -p.ny;
            }
    }

    bool valid() const {
        return m_p.size() >= 2;
    }
    bool empty() const {
        for (float h : m_h)
            if (h > 0.05F)
                return false;
        return true;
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
    const std::vector<SPoint>& points() const {
        return m_p;
    }
    const std::vector<float>& heights() const {
        return m_h;
    }

    // A flake moved from y0 to y1 at x. True if it settled on this contour.
    bool land(float x, float y0, float y1, float radius, float rate, std::vector<SSpill>& spills, int* hitIndex = nullptr) {
        int   best = -1;
        float bestDx = 1e9F;
        const float reach = std::max(COL, radius) * 1.4F;
        for (size_t i = 0; i < m_p.size(); ++i) {
            const auto& p = m_p[i];
            if (p.ny > -0.08F || std::abs(p.x - x) > reach)
                continue;
            const float top = p.y + p.ny * m_h[i];
            if (y0 >= top || y1 < top)
                continue;
            const float dx = std::abs(p.x - x);
            if (dx < bestDx) {
                bestDx = dx;
                best   = static_cast<int>(i);
            }
        }
        if (best < 0)
            return false;
        if (hitIndex)
            *hitIndex = best;
        if (hitIndex)
            *hitIndex = best;

        // about as much snow as the flake holds, laid down wide and soft
        static constexpr float W[] = {1, 3, 5, 7, 5, 3, 1};
        const float area = radius * radius * 2.5F * rate;
        for (int k = -3; k <= 3; ++k) {
            const int i = best + k;
            if (i >= 0 && i < static_cast<int>(m_h.size()))
                m_h[i] += area * W[k + 3] / 25 / COL;
        }
        relax(spills);
        return true;
    }

    // A blade at x, `cursorY` above the contour: scoops a rounded hollow.
    bool shovel(float x, float cursorY, std::vector<SSpill>& spills, float radius = 14.F) {
        bool any = false;
        const float R = std::max(radius, 1.F);
        for (size_t i = 0; i < m_p.size(); ++i) {
            const auto& p = m_p[i];
            const float dx = (p.x - x) / R;
            if (std::abs(dx) > 1)
                continue;
            const float above = p.y - cursorY;
            if (above < -8 || above > m_max * 2 + 6)
                continue;
            const float level = std::max(above, 0.F) + dx * dx * 7 * (R / 14.F);
            if (m_h[i] <= level)
                continue;
            const float cut = (m_h[i] - level) * 0.92F; // never comes off quite clean
            m_h[i] -= cut;
            any = true;
            spills.push_back({p.x, p.y + p.ny * level, cut});
        }
        if (any)
            relax(spills);
        return any;
    }

    // Snow above the angle of repose flows downhill; what the rounded surface can't hold spills.
    void relax(std::vector<SSpill>& spills) {
        const size_t n = m_h.size();
        if (n < 2)
            return;
        for (int pass = 0; pass < 3; ++pass) {
            for (size_t i = 0; i + 1 < n; ++i) {
                const auto& a = m_p[i];
                const auto& b = m_p[i + 1];
                const float ds = std::max(std::hypot(b.x - a.x, b.y - a.y), 0.01F);
                const float qa = a.y + a.ny * m_h[i];
                const float qb = b.y + b.ny * m_h[i + 1];
                const float d  = qb - qa; // > 0: b is lower on screen
                const float lim = 0.9F * ds;
                if (std::abs(d) <= lim)
                    continue;
                const float k = std::max(0.25F, -(a.ny + b.ny));
                float       move = (std::abs(d) - lim) / k;
                if (d > 0) {
                    move = std::min(move, m_h[i]);
                    m_h[i] -= move;
                    m_h[i + 1] += move;
                } else {
                    move = std::min(move, m_h[i + 1]);
                    m_h[i + 1] -= move;
                    m_h[i] += move;
                }
            }
            for (size_t i = 0; i < n; ++i) {
                // thins out towards the ends of the contour
                const float ends = std::clamp(std::min(i, n - 1 - i) * COL / 24, 0.F, 1.F);
                const float cap  = m_max * std::clamp(-m_p[i].ny, 0.F, 1.F) * std::sqrt(ends);
                if (m_h[i] <= cap + 0.01F)
                    continue;
                const float excess = m_h[i] - cap;
                m_h[i]             = cap;
                if (excess > 0.15F)
                    spills.push_back({m_p[i].x + m_p[i].nx * cap, m_p[i].y + m_p[i].ny * cap, excess});
            }
        }
    }

    // Drops the whole heap and returns what was on it.
    void shed(std::vector<SSpill>& spills) {
        for (size_t i = 0; i < m_h.size(); ++i)
            if (m_h[i] > 0.15F)
                spills.push_back({m_p[i].x, m_p[i].y + m_p[i].ny * m_h[i], m_h[i]});
        std::fill(m_h.begin(), m_h.end(), 0.F);
    }

  private:
    std::vector<SPoint> m_p;
    std::vector<float>  m_h;
    float               m_max = 16;
};
