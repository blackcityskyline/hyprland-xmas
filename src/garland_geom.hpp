#pragma once
// Drape garland: pure geometry and simulation, no Hyprland or GL here.
// Coordinates are logical px relative to the window's top-left corner.
#include <algorithm>
#include <cmath>
#include <vector>

namespace Geom {

    enum eKind : int { LINE = 0, GLOW = 1, BULB = 2 };

    struct SPrim {
        float ax, ay, bx, by;   // segment ends (a == b for a dot)
        float radius, kind;
        float r, g, b, a;
    };

    struct SParams {
        float w = 800, h = 600;
        float slack = 0.5F, density = 1.F, glow = 0.55F;
        int   wire = 0, seed = 3; // wire: 0 copper, 1 dark green
    };

    struct SPoint {
        float x, y, z; // z < 0: behind the window
    };

    struct SColor {
        float r, g, b;
    };

    inline SColor hex(unsigned v) {
        return {((v >> 16) & 255) / 255.F, ((v >> 8) & 255) / 255.F, (v & 255) / 255.F};
    }

    class CDrape {
      public:
        void build(const SParams& p, bool swing) {
            m_p = p;
            m_ropes.clear();
            const float w = p.w, h = p.h, sl = p.slack;
            const SPoint p0{-5, 12, 0}, p1{w * (0.24F + rnd(1) * 0.14F), -3, 0}, p2{w * (0.68F + rnd(2) * 0.12F), -6, 0}, p3{w + 4, 5, 0};
            m_pins = {p0, p1, p2, p3};
            // z = 1 on an anchor marks a free end
            m_ropes.push_back(rope(m_pins, {0.02F + sl * 0.11F * rnd(3), 0.005F + sl * 0.04F, 0.02F + sl * 0.1F * rnd(4)}));
            m_ropes.push_back(rope({p3, {w + 9, h * (0.42F + rnd(5) * 0.2F), 0}, {w - 2, h * (0.62F + rnd(6) * 0.18F), 1}}, {sl * 0.07F, 0.03F}));
            m_ropes.push_back(rope({p0, {-9, h * (0.16F + rnd(7) * 0.2F), 1}}, {0.05F}));
            for (int i = 0; i < 160; ++i)
                for (auto& r : m_ropes)
                    stepRope(r);
            if (swing)
                for (auto& r : m_ropes)
                    for (auto& n : r)
                        if (!n.pin) {
                            n.px = n.x - (rnd(1) - 0.5F) * 5.F;
                            n.py = n.y + 4.F;
                        }
            layBulbs();
        }

        // One 30 Hz physics step. Returns the fastest node movement in px.
        float step() {
            float fastest = 0;
            for (auto& r : m_ropes)
                fastest = std::max(fastest, stepRope(r));
            return fastest;
        }

        // Fill `out` for time `t`; `lit` is seconds since the current was switched on.
        void emit(std::vector<SPrim>& out, float t, float lit) const {
            out.clear();
            std::vector<std::vector<SPoint>> views;
            for (size_t i = 0; i < m_ropes.size(); ++i)
                views.push_back(shape(i));

            const SColor dark  = hex(m_p.wire ? 0x1C3326 : 0x5D4029);
            const SColor light = hex(m_p.wire ? 0x46684F : 0xB98A55);

            for (const bool behind : {true, false})
                for (const auto& v : views)
                    strand(out, v, behind, dark, light);

            for (const auto& b : m_bulbs)
                bulb(out, views[b.rope], b, t, lit, light);

            const SColor shine = hex(m_p.wire ? 0x84A68C : 0xE8C592);
            for (const auto& pin : m_pins) {
                dot(out, pin.x, pin.y, 3.4F, dark, 1);
                dot(out, pin.x - 1, pin.y - 1, 1.1F, shine, 1);
            }
        }

        float igniteSeconds() const {
            return (m_length + 60.F) / 900.F;
        }

      private:
        struct SNode {
            float x, y, px, py, rest;
            bool  pin;
        };
        struct SBulb {
            size_t rope, i;
            float  side, tilt, len, tone, s, phase;
        };

        SParams                         m_p;
        std::vector<SPoint>             m_pins;
        std::vector<std::vector<SNode>> m_ropes;
        std::vector<SBulb>              m_bulbs;
        float                           m_length = 0;

        float rnd(float i) const {
            const double v = std::sin((i + m_p.seed * 17.31) * 127.1 + 3.7) * 43758.5453;
            return static_cast<float>(v - std::floor(v));
        }

        static std::vector<SNode> rope(const std::vector<SPoint>& pts, const std::vector<float>& slack) {
            std::vector<SNode> nodes;
            for (size_t k = 0; k + 1 < pts.size(); ++k) {
                const auto  a = pts[k], b = pts[k + 1];
                const bool  free = b.z > 0;
                const float len  = std::hypot(b.x - a.x, b.y - a.y) * (1 + slack[k]);
                const int   m    = std::max(2, static_cast<int>(std::lround(len / 7.F)));
                for (int i = k ? 1 : 0; i <= m; ++i) {
                    const float u = static_cast<float>(i) / m;
                    const float x = a.x + (b.x - a.x) * u;
                    const float y = a.y + (b.y - a.y) * u + (free ? 0 : std::sin(3.14159F * u) * len * 0.06F);
                    nodes.push_back({x, y, x, y, len / m, (i == 0 && !k) || (i == m && !free)});
                }
            }
            return nodes;
        }

        static float stepRope(std::vector<SNode>& r) {
            float fastest = 0;
            for (auto& n : r) {
                if (n.pin)
                    continue;
                const float vx = (n.x - n.px) * 0.965F, vy = (n.y - n.py) * 0.965F;
                n.px = n.x;
                n.py = n.y;
                n.x += vx;
                n.y += vy + 0.35F;
            }
            for (int it = 0; it < 22; ++it)
                for (size_t i = 1; i < r.size(); ++i) {
                    auto&       a  = r[i - 1];
                    auto&       b  = r[i];
                    const float dx = b.x - a.x, dy = b.y - a.y;
                    const float d  = std::max(std::hypot(dx, dy), 0.001F);
                    const float k  = (d - b.rest) / d;
                    const float wa = a.pin ? 0 : 1, wb = b.pin ? 0 : 1, sum = std::max(wa + wb, 1.F);
                    a.x += dx * k * wa / sum;
                    a.y += dy * k * wa / sum;
                    b.x -= dx * k * wb / sum;
                    b.y -= dy * k * wb / sum;
                }
            for (const auto& n : r)
                if (!n.pin)
                    fastest = std::max(fastest, std::hypot(n.x - n.px, n.y - n.py));
            return fastest;
        }

        // The chain plus the places where it turns around the window edge or curls into a loop.
        std::vector<SPoint> shape(size_t ri) const {
            std::vector<SPoint> out;
            for (const auto& n : m_ropes[ri])
                out.push_back({n.x, n.y, 1});
            const size_t loopPin = rnd(12) > 0.5F ? 1 : 2;
            if (ri == 0) {
                for (size_t k = 1; k <= 2; ++k) { // a turn over the top edge at the other pin
                    if (k == loopPin)
                        continue;
                    for (auto& p : out) {
                        const float u = (p.x - m_pins[k].x) / 46.F;
                        if (std::abs(u) >= 1 || p.y >= 26)
                            continue;
                        const float a = (u + 1) * 3.14159F;
                        p.y -= std::sin(a) * 11 * (1 - u * u * 0.4F);
                        p.z = std::cos(a) > 0 || std::abs(u) > 0.8F ? 1 : -1;
                    }
                }
                size_t at   = 0;
                float  best = 1e9F;
                for (size_t i = 0; i < out.size(); ++i) {
                    const float d = std::hypot(out[i].x - m_pins[loopPin].x, out[i].y - m_pins[loopPin].y);
                    if (d < best) {
                        best = d;
                        at   = i;
                    }
                }
                const SPoint        c = out[at];
                std::vector<SPoint> loop;
                for (int i = 1; i <= 18; ++i) {
                    const float a = i / 18.F * 6.28318F, sz = 1 + 0.25F * std::sin(a / 2);
                    loop.push_back({c.x + std::sin(a) * 13 * sz + std::sin(a / 2) * 4, c.y + (1 - std::cos(a)) * 15 * sz, 1});
                }
                out.insert(out.begin() + at + 1, loop.begin(), loop.end());
                return out;
            }
            const float edge = ri == 1 ? m_p.w : 0; // tails wind around the side edges
            float       d    = 0;
            const auto  src  = out;
            for (size_t i = 0; i < out.size(); ++i) {
                if (i)
                    d += std::hypot(src[i].x - src[i - 1].x, src[i].y - src[i - 1].y);
                const float ph = d / 17.F + rnd(ri) * 6, k = std::min(1.F, d / 30.F);
                out[i] = {src[i].x + (edge - src[i].x) * k * 0.7F + std::sin(ph) * 9 * k, src[i].y + std::cos(ph) * 4 * k, std::cos(ph) > -0.25F ? 1.F : -1.F};
            }
            return out;
        }

        // Lights sit unevenly: single ones, pairs, now and then three.
        void layBulbs() {
            m_bulbs.clear();
            float run = 0;
            int   id  = 0;
            for (size_t ri = 0; ri < m_ropes.size(); ++ri) {
                const auto line = shape(ri);
                float      next = 8 + rnd(ri) * 14, d = 0;
                for (size_t i = 1; i < line.size(); ++i) {
                    d += std::hypot(line[i].x - line[i - 1].x, line[i].y - line[i - 1].y);
                    while (d > next) {
                        const float q = rnd(++id);
                        const int   n = q > 0.9F ? 3 : q > 0.72F ? 2 : 1;
                        for (int k = 0; k < n; ++k)
                            m_bulbs.push_back({ri, static_cast<size_t>(std::max(1, static_cast<int>(i) - k)), rnd(id + k * 5) > 0.5F ? 1.F : -1.F, (rnd(id * 3 + k) - 0.5F) * 2.2F,
                                               3 + rnd(id * 7 + k) * 4, rnd(id * 11 + k), run + d + k * 3, rnd(id + k) * 6.3F});
                        next += (13 + rnd(id + 99) * 30) / m_p.density;
                    }
                }
                run += d;
            }
            m_length = run;
        }

        static void line(std::vector<SPrim>& out, float ax, float ay, float bx, float by, float radius, SColor c, float a) {
            out.push_back({ax, ay, bx, by, radius, LINE, c.r, c.g, c.b, a});
        }
        static void dot(std::vector<SPrim>& out, float x, float y, float radius, SColor c, float a) {
            line(out, x, y, x, y, radius, c, a);
        }

        // Two twisted strands with an uneven pitch. Behind the window they are only faintly visible.
        void strand(std::vector<SPrim>& out, const std::vector<SPoint>& v, bool behind, SColor dark, SColor light) const {
            for (int k = 0; k < 2; ++k) {
                float s = 0, lx = 0, ly = 0;
                for (size_t i = 0; i < v.size(); ++i) {
                    const auto  a  = v[i ? i - 1 : 0], b = i ? v[i] : v[std::min<size_t>(1, v.size() - 1)];
                    const auto  p  = v[i];
                    const float dx = b.x - a.x, dy = b.y - a.y, d = std::max(std::hypot(dx, dy), 0.001F);
                    if (i)
                        s += d;
                    const float o = std::sin(s * 0.19F + std::sin(s * 0.023F) * 2 + k * 3.14159F) * 1.7F;
                    const float x = p.x - dy / d * o, y = p.y + dx / d * o;
                    if (i && (p.z < 0) == behind) {
                        const bool inside = behind && p.x > 0 && p.x < m_p.w && p.y > 0 && p.y < m_p.h;
                        line(out, lx, ly, x, y, k ? 0.55F : 0.8F, k ? light : dark, inside ? 0.22F : 1.F);
                    }
                    lx = x;
                    ly = y;
                }
            }
        }

        void bulb(std::vector<SPrim>& out, const std::vector<SPoint>& v, const SBulb& b, float t, float lit, SColor stalk) const {
            if (b.i >= v.size() || v[b.i].z < 0)
                return;
            const auto  p = v[b.i], q = v[b.i - 1];
            const float d  = std::max(std::hypot(p.x - q.x, p.y - q.y), 0.001F);
            const float nx = -(p.y - q.y) / d * b.side, ny = (p.x - q.x) / d * b.side;
            const float ang = std::atan2(ny + 0.7F, nx) + b.tilt * 0.5F;
            const float cx = std::cos(ang), cy = std::sin(ang);
            const float ex = p.x + cx * b.len, ey = p.y + cy * b.len;
            const float on      = std::clamp((lit * 900 - b.s) / 60, 0.F, 1.F); // current travels along the wire
            const float breathe = 0.76F + 0.18F * std::sin(t * 0.9F - b.s * 0.011F) + 0.06F * std::sin(t * 2.3F + b.phase);
            const float glint   = std::pow(std::max(0.F, std::sin(t * 0.37F + b.phase * 5)), 60.F);
            const float bright  = on * std::min(1.F, breathe + glint * 0.5F);
            const float tx = ex + cx * 3, ty = ey + cy * 3;

            const float glowR = (13 + b.tone * 9 + glint * 10) * (0.4F + m_p.glow);
            out.push_back({tx, ty, tx, ty, glowR, GLOW, 1.F, 0.68F, 0.3F, bright * m_p.glow});
            line(out, p.x, p.y, ex, ey, 0.5F, stalk, 1);
            static const unsigned TONES[] = {0xFFB44D, 0xFFC870, 0xFFDCA0, 0xFFEFD0};
            line(out, tx - cx * 1.7F, ty - cy * 1.7F, tx + cx * 1.7F, ty + cy * 1.7F, 1.9F, hex(0x4A3A28), 1);
            const auto tone = hex(TONES[std::min(3, static_cast<int>(b.tone * 4))]);
            out.push_back({tx - cx * 1.7F, ty - cy * 1.7F, tx + cx * 1.7F, ty + cy * 1.7F, 1.9F, BULB, tone.r, tone.g, tone.b, bright});
        }
    };
}
