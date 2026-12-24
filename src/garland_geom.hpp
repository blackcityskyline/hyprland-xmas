#pragma once
// One garland over the whole tiled layout: pure geometry, no Hyprland or GL here.
// The gaps between windows are a road network and the wire is a tree on it: every window hangs
// its own run off the nearest point that is already wired. Stubs are torn dead ends.
// Coordinates are logical px relative to the monitor.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Geom {

    // Primitive kinds, shared with prim.frag.
    enum eKind : int { LINE = 0, GLOW = 1, BULB = 2, TEARDROP = 3, PEARL = 4, CRYSTAL = 5, MINI = 6, LANTERN = 7 };

    constexpr int MAX_TONES = 4;

    enum eShape : int { SHAPE_DROP = 0, SHAPE_PEARL, SHAPE_CRYSTAL, SHAPE_MINI, SHAPE_LANTERN, SHAPE_CAPSULE };

    // Unknown names get the default.
    inline eShape shapeFrom(std::string_view name) {
        if (name == "pearl")
            return SHAPE_PEARL;
        if (name == "crystal")
            return SHAPE_CRYSTAL;
        if (name == "mini")
            return SHAPE_MINI;
        if (name == "lantern")
            return SHAPE_LANTERN;
        if (name == "capsule")
            return SHAPE_CAPSULE;
        return SHAPE_DROP;
    }


    struct SPrim {
        float ax, ay, bx, by; // segment ends (a == b for a dot)
        float radius, kind;
        float r, g, b, a;
    };

    struct SRect {
        float x, y, w, h;
    };

    struct SWindow {
        SRect r;
        int   id; // stable, in order of opening
    };

    struct SColor {
        float r, g, b;
    };

    inline SColor hex(unsigned v) {
        return {((v >> 16) & 255) / 255.F, ((v >> 8) & 255) / 255.F, (v & 255) / 255.F};
    }

    struct SPalette {
        std::array<SColor, MAX_TONES> base{}, focused{};
        int                           count = 2;
    };

    inline SColor mix(SColor a, SColor b, float t) {
        return {a.r + (b.r - a.r) * t, a.g + (b.g - a.g) * t, a.b + (b.b - a.b) * t};
    }

    struct SPoint {
        float x, y, z; // z < 0: the turn that goes behind the window
        float s;       // distance from the root along the tree
        float rx, ry;  // the spot of the gap this point belongs to
        bool  dressed; // dense lights
    };

    enum eStrand : int { LINK = 0, DRESS = 1, EDGE = 2, SPUR = 3, DROP = 4 };

    struct SStrand {
        int64_t             key = 0;
        float               s0 = 0, len = 0;
        float               grown = 1e9F; // how much of it is strung up already
        eStrand             kind = LINK;
        bool                fray = false;
        std::vector<SPoint> pts;

        bool stub() const {
            return kind == SPUR || kind == DROP;
        }
        void push(float x, float y, float rx, float ry, float z = 1, bool dressed = false) {
            if (!pts.empty())
                len += std::hypot(x - pts.back().x, y - pts.back().y);
            pts.push_back({x, y, z, s0 + len, rx, ry, dressed});
        }
        void push(float x, float y) {
            push(x, y, x, y);
        }
    };

    struct SBulb {
        float px, py, ex, ey, tx, ty, cx, cy; // on the wire, end of the stalk, lamp centre, its direction
        float rx, ry, s, phase, glow;
        int   tone; // counts up along the wire; the palette wraps it
        bool  dying;
        int   strand;
    };

    struct SPlan {
        std::vector<SStrand> strands;
        std::vector<SBulb>   bulbs;
        float                total = 1; // length from the root to the farthest end
        float                half  = 0; // half of the gap between windows
    };

    class CPlanter {
      public:
        CPlanter(const std::vector<SWindow>& windows, float screenW, float screenH, int seed, float half = -1) :
            m_wins(windows), m_w(screenW), m_h(screenH), m_seed(seed), m_half(half) {}

        SPlan plant() {
            m_plan = {};
            if (m_wins.empty())
                return m_plan;
            m_plan.half = m_half >= 0 ? m_half : halfGap();
            roads();
            const int root = m_sides[0][L].front();
            wire(root, 0);
            for (size_t i = 0; i < m_wins.size(); ++i)
                hang(i);
            falsePaths();
            lamps();
            for (const auto& st : m_plan.strands)
                m_plan.total = std::max(m_plan.total, st.s0 + st.len);
            return std::move(m_plan);
        }

      private:
        enum eSide : int { T = 0, B = 1, L = 2, R = 3 };

        struct SNode {
            float            x, y;
            std::vector<int> edges;
            float            s = -1; // distance from the root once wired
        };
        struct SEdge {
            int   i, j;
            float d;
            float cov  = 0;  // wired fraction
            int   from = -1; // node it is wired from
        };
        struct SLink {
            std::vector<int> ids;
            float            cost;
        };

        const std::vector<SWindow>&                  m_wins;
        float                                        m_w, m_h;
        int                                          m_seed;
        float                                        m_half;
        SPlan                                        m_plan;
        std::vector<SNode>                           m_nodes;
        std::vector<SEdge>                           m_edges;
        std::vector<std::array<std::vector<int>, 4>> m_sides; // nodes along each side of each window
        std::vector<int>                             m_wired; // in order of wiring

        float rnd(float i) const {
            const double v = std::sin((i + m_seed * 17.31) * 127.1 + 3.7) * 43758.5453;
            return static_cast<float>(v - std::floor(v));
        }

        float halfGap() const {
            float best = 1e9F;
            for (const auto& a : m_wins)
                for (const auto& b : m_wins) {
                    const float dx = b.r.x - (a.r.x + a.r.w), dy = b.r.y - (a.r.y + a.r.h);
                    if (dx >= 0 && b.r.y < a.r.y + a.r.h && a.r.y < b.r.y + b.r.h)
                        best = std::min(best, dx);
                    if (dy >= 0 && b.r.x < a.r.x + a.r.w && a.r.x < b.r.x + b.r.w)
                        best = std::min(best, dy);
                }
            if (best > 1e8F) // a lone window
                best = std::clamp(std::min(m_wins[0].r.x, m_wins[0].r.y) * 1.5F, 6.F, 20.F);
            return std::clamp(best / 2, 0.F, 30.F);
        }

        void wire(int node, float s) {
            if (m_nodes[node].s < 0) {
                m_nodes[node].s = s;
                m_wired.push_back(node);
            }
        }

        int node(float x, float y) {
            for (size_t i = 0; i < m_nodes.size(); ++i)
                if (std::abs(m_nodes[i].x - x) < 4 && std::abs(m_nodes[i].y - y) < 4)
                    return i;
            m_nodes.push_back({x, y, {}});
            return m_nodes.size() - 1;
        }

        int edge(int i, int j) const {
            for (int e : m_nodes[i].edges)
                if (m_edges[e].i == j || m_edges[e].j == j)
                    return e;
            return -1;
        }

        void roads() {
            const float        h = m_plan.half;
            std::vector<SRect> rs;
            for (const auto& w : m_wins) {
                rs.push_back({w.r.x - h, w.r.y - h, w.r.w + 2 * h, w.r.h + 2 * h});
                const auto& r = rs.back();
                node(r.x, r.y);
                node(r.x + r.w, r.y);
                node(r.x, r.y + r.h);
                node(r.x + r.w, r.y + r.h);
            }
            m_sides.resize(rs.size());
            for (size_t w = 0; w < rs.size(); ++w) {
                const auto& r  = rs[w];
                const auto  on = [&](bool vertical, float v, float lo, float hi) {
                    std::vector<int> ids;
                    for (size_t i = 0; i < m_nodes.size(); ++i) {
                        const float along  = vertical ? m_nodes[i].y : m_nodes[i].x;
                        const float across = vertical ? m_nodes[i].x : m_nodes[i].y;
                        if (std::abs(across - v) < 4 && along >= lo - 4 && along <= hi + 4)
                            ids.push_back(i);
                    }
                    std::sort(ids.begin(), ids.end(), [&](int a, int b) { return vertical ? m_nodes[a].y < m_nodes[b].y : m_nodes[a].x < m_nodes[b].x; });
                    return ids;
                };
                m_sides[w] = {on(false, r.y, r.x, r.x + r.w), on(false, r.y + r.h, r.x, r.x + r.w), on(true, r.x, r.y, r.y + r.h), on(true, r.x + r.w, r.y, r.y + r.h)};
            }
            for (const auto& sides : m_sides)
                for (const auto& ids : sides)
                    for (size_t n = 1; n < ids.size(); ++n) {
                        const int i = ids[n - 1], j = ids[n];
                        if (edge(i, j) >= 0)
                            continue;
                        const int e = m_edges.size();
                        m_edges.push_back({i, j, std::hypot(m_nodes[i].x - m_nodes[j].x, m_nodes[i].y - m_nodes[j].y)});
                        m_nodes[i].edges.push_back(e);
                        m_nodes[j].edges.push_back(e);
                    }
        }

        // Shortest way from anything already wired to the goal.
        SLink reach(int goal) const {
            const size_t       n = m_nodes.size();
            std::vector<float> dist(n, 1e9F);
            std::vector<int>   prev(n, -1);
            std::vector<char>  done(n, 0);
            for (int i : m_wired)
                dist[i] = 0;
            for (;;) {
                int u = -1;
                for (size_t i = 0; i < n; ++i)
                    if (!done[i] && dist[i] < 1e9F && (u < 0 || dist[i] < dist[u]))
                        u = i;
                if (u < 0 || u == goal)
                    break;
                done[u] = 1;
                for (int ei : m_nodes[u].edges) {
                    const auto& e = m_edges[ei];
                    const int   v = e.i == u ? e.j : e.i;
                    const float c = dist[u] + e.d * (1.15F - e.cov); // wired stretches are nearly free
                    if (c < dist[v]) {
                        dist[v] = c;
                        prev[v] = u;
                    }
                }
            }
            SLink link{{goal}, dist[goal]};
            for (int u = goal; prev[u] >= 0 && m_nodes[u].s < 0; u = prev[u])
                link.ids.insert(link.ids.begin(), prev[u]);
            return link;
        }

        // One leg between two points of a gap. sw: 0 bare wire, otherwise a swag sagging that way.
        void leg(SStrand& st, float ax, float ay, float bx, float by, int sw, float id) const {
            const float d  = std::max(std::hypot(bx - ax, by - ay), 1.F);
            const float ux = (bx - ax) / d, uy = (by - ay) / d;
            const bool  hor = std::abs(ux) > 0.5F;
            const int   m   = std::max(2, static_cast<int>(d / 5));
            const int   spans = sw ? std::max(1, static_cast<int>(std::lround(d / (150 + rnd(id) * 110)))) : 1;
            for (int n = 1; n <= m; ++n) {
                const float t = static_cast<float>(n) / m;
                const float x = ax + ux * d * t, y = ay + uy * d * t;
                const float env = std::sin(3.14159F * t);
                if (sw && hor) {
                    const float u   = n == m ? 1.F : t * spans - std::floor(t * spans);
                    const float sag = (sw < 0 ? 26.F : 15.F) * (0.55F + rnd(id + static_cast<int>(t * spans)) * 0.65F) * std::min(1.F, d / spans / 180);
                    st.push(x, y + sw * std::sin(3.14159F * u) * sag, x, y, 1, true);
                } else if (sw) { // wound down a vertical gap
                    const float ph = t * d / 21 + id, k = 0.35F + env * 0.65F;
                    st.push(x + std::sin(ph) * 8 * k, y, x, y, std::cos(ph) > -0.2F ? 1 : -1, true);
                } else {
                    const float o = env * std::sin(t * d / 37 + id) * 3.2F;
                    st.push(x - uy * o, y + ux * o, x, y);
                }
            }
        }

        // A free end rolling up.
        static void curl(SStrand& st, float dx, float dy, float radius, int dir) {
            float       a = std::atan2(dy, dx), x = st.pts.back().x, y = st.pts.back().y;
            const float rx = st.pts.back().rx, ry = st.pts.back().ry;
            for (int n = 0; n < 30; ++n) {
                const float step = radius * 0.22F * (1 - n / 44.F);
                a += dir * (0.16F + n * 0.008F);
                x += std::cos(a) * step;
                y += std::sin(a) * step;
                st.push(x, y, rx, ry, 1, true);
            }
        }

        void add(SStrand&& st) {
            if (st.pts.size() > 1)
                m_plan.strands.push_back(std::move(st));
        }

        void hang(size_t i) {
            const auto& sides = m_sides[i];
            const auto& r     = m_wins[i].r;
            const int   wid   = m_wins[i].id;
            const float id    = wid * 31 + m_seed;

            const int outer = std::abs(r.x + r.w / 2 - m_w / 2) > 8 && r.x + r.w / 2 > m_w / 2 ? R : L;
            // Lower edges first: the top of a window is where the text lives.
            const std::vector<int> prefs = i == 0 ? std::vector<int>{T} : std::vector<int>{B, outer, outer == R ? L : R, T};
            const auto             free  = [&](int k) {
                float open = 0, all = 0;
                for (size_t n = 1; n < sides[k].size(); ++n) {
                    const auto& e = m_edges[edge(sides[k][n - 1], sides[k][n])];
                    all += e.d;
                    open += e.d * (1 - e.cov);
                }
                return all > 0 ? open / all : 0.F;
            };
            int side = -1;
            for (int k : prefs)
                if (free(k) > 0.55F) {
                    side = k;
                    break;
                }
            if (side < 0)
                side = *std::max_element(prefs.begin(), prefs.end(), [&](int a, int b) { return free(a) < free(b); });

            std::vector<int> ids = sides[side];
            if (ids.size() < 2)
                return;
            SLink       link = reach(ids.front());
            const SLink back = reach(ids.back());
            if (back.cost < link.cost) {
                std::reverse(ids.begin(), ids.end());
                link = back;
            }
            wire(link.ids.front(), 0);

            // the connector from the tree
            float at = m_nodes[link.ids.front()].s;
            if (link.ids.size() > 1) {
                SStrand st{.key = wid * 8 + LINK, .s0 = at, .kind = LINK};
                for (size_t n = 1; n < link.ids.size(); ++n) {
                    const int u = link.ids[n - 1], v = link.ids[n];
                    auto&     e = m_edges[edge(u, v)];
                    if (e.cov < 1) { // only what is not wired yet gets drawn
                        const auto &P = m_nodes[u], &Q = m_nodes[v];
                        const float fa = e.from == u ? e.cov : 0, fb = e.from == v ? 1 - e.cov : 1;
                        const float ax = P.x + (Q.x - P.x) * fa, ay = P.y + (Q.y - P.y) * fa;
                        if (st.pts.empty()) {
                            st.s0 = at + e.d * fa;
                            st.push(ax, ay);
                        }
                        leg(st, ax, ay, P.x + (Q.x - P.x) * fb, P.y + (Q.y - P.y) * fb, 0, id + n);
                    }
                    e.cov = 1;
                    at += e.d;
                    wire(v, at);
                }
                add(std::move(st));
            }

            // the dressed run: only a part of the side, then a free end
            float full = 0;
            for (size_t n = 1; n < ids.size(); ++n)
                full += m_edges[edge(ids[n - 1], ids[n])].d;
            float left = full * (i == 0 ? 0.62F + rnd(id) * 0.2F : 0.6F + rnd(id) * 0.3F);
            at         = m_nodes[ids[0]].s;
            SStrand st{.key = wid * 8 + DRESS, .s0 = at, .kind = DRESS};
            st.push(m_nodes[ids[0]].x, m_nodes[ids[0]].y);
            float ax = m_nodes[ids[0]].x, ay = m_nodes[ids[0]].y, bx = ax, by = ay;
            for (size_t n = 1; n < ids.size() && left > 8; ++n) {
                const int   u = ids[n - 1], v = ids[n];
                auto&       e = m_edges[edge(u, v)];
                const float f = std::min(1.F, left / e.d);
                ax            = m_nodes[u].x;
                ay            = m_nodes[u].y;
                bx            = ax + (m_nodes[v].x - ax) * f;
                by            = ay + (m_nodes[v].y - ay) * f;
                leg(st, ax, ay, bx, by, side == B ? -1 : 1, id + n * 7);
                e.from = u;
                e.cov  = std::max(e.cov, f);
                left -= e.d;
                at += e.d * f;
                if (f >= 1)
                    wire(v, at);
            }
            const auto sign = [](float v) { return v > 0.5F ? 1 : v < -0.5F ? -1 : 0; };
            const int  dx = sign(bx - ax), dy = sign(by - ay);
            if (st.pts.size() > 1 && rnd(id + 3) > 0.4F) {
                const int turn = side == B ? (dx > 0 ? -1 : 1) : side == T ? (dx > 0 ? 1 : -1) : ((side == L) == (dy > 0) ? -1 : 1);
                curl(st, dx, dy, side == B ? 20 : 11, turn);
            } else
                st.fray = true;
            add(std::move(st));

            // a second, shorter run down the left edge for the first window
            if (i == 0) {
                const auto& p = m_nodes[sides[L].front()];
                SStrand     t{.key = wid * 8 + EDGE, .s0 = 0, .kind = EDGE, .fray = true};
                t.push(p.x, p.y);
                leg(t, p.x, p.y, p.x, p.y + r.h * (0.3F + rnd(id + 9) * 0.25F), 1, id + 50);
                add(std::move(t));
            }
        }

        bool inText(float x, float y) const {
            for (const auto& w : m_wins) {
                const auto& r = w.r;
                if (y > r.y - 2 && y < r.y + 50 && ((x > r.x && x < r.x + 210) || (x > r.x + r.w - 110 && x < r.x + r.w)))
                    return true;
            }
            return false;
        }

        void falsePaths() {
            const size_t                         hosts = m_plan.strands.size();
            std::vector<std::pair<float, float>> hung;
            for (size_t i = 0; i < m_wins.size(); ++i) {
                const auto& w  = m_wins[i];
                const float id = w.id * 57 + m_seed * 3;

                // spur: the wire starts down a free gap beside this window and breaks off
                std::vector<std::pair<int, int>> forks;
                for (const auto& ids : m_sides[i])
                    for (size_t n = 1; n < ids.size(); ++n) {
                        const int ei = edge(ids[n - 1], ids[n]);
                        const auto& e = m_edges[ei];
                        if (e.cov > 0 || e.d <= 90)
                            continue;
                        if (m_nodes[e.i].s >= 0)
                            forks.emplace_back(e.i, ei);
                        else if (m_nodes[e.j].s >= 0)
                            forks.emplace_back(e.j, ei);
                    }
                if (!forks.empty()) {
                    const auto [u, ei] = forks[std::min<size_t>(forks.size() - 1, rnd(id) * forks.size())];
                    auto&       e      = m_edges[ei];
                    const auto &a = m_nodes[u], &b = m_nodes[e.i == u ? e.j : e.i];
                    const float f = std::min(0.55F, (45 + rnd(id + 1) * 110) / e.d);
                    SStrand     t{.key = w.id * 8 + SPUR, .s0 = a.s, .kind = SPUR, .fray = true};
                    t.push(a.x, a.y);
                    leg(t, a.x, a.y, a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f, 0, id);
                    e.cov = 1;
                    add(std::move(t));
                }

                // drop: a torn end hanging off one of this window's own runs
                std::vector<size_t> own;
                for (size_t n = 0; n < hosts; ++n)
                    if (m_plan.strands[n].key / 8 == w.id && m_plan.strands[n].pts.size() > 8)
                        own.push_back(n);
                for (int n = 0; n < 14 && !own.empty(); ++n) {
                    const auto&  h = m_plan.strands[own[std::min<size_t>(own.size() - 1, rnd(id + n * 5 + 20) * own.size())]];
                    const size_t k = 2 + static_cast<size_t>(rnd(id + n * 5 + 21) * (h.pts.size() - 4));
                    const SPoint p = h.pts[k], q = h.pts[k - 1];
                    const float  len = 20 + rnd(id + n * 5 + 22) * 30;
                    bool         crowded = false;
                    for (const auto& [x, y] : hung)
                        crowded |= std::hypot(x - p.x, y - p.y) < 150;
                    if (crowded || p.z < 0 || std::abs(p.x - q.x) < std::abs(p.y - q.y) * 1.5F || p.y + len > m_h - 3 || inText(p.x, p.y + len) || inText(p.x, p.y + 10))
                        continue;
                    hung.emplace_back(p.x, p.y);
                    SStrand     t{.key = w.id * 8 + DROP, .s0 = p.s, .kind = DROP, .fray = true};
                    const float lean = (rnd(id + n) - 0.5F) * 22;
                    t.push(p.x, p.y, p.rx, p.ry);
                    for (int j = 1; j <= 14; ++j) {
                        const float u = j / 14.F;
                        t.push(p.x + lean * u * u + std::sin(u * 4.2F + id) * 3.5F * u, p.y + len * u, p.rx, p.ry);
                    }
                    add(std::move(t));
                    break;
                }
            }
        }

        void lamp(const SPoint& p, const SPoint& q, float id, bool dying, int tone, int strand) {
            const float d  = std::max(std::hypot(p.x - q.x, p.y - q.y), 0.001F);
            const float sd = rnd(id) > 0.5F ? 1 : -1;
            const float nx = -(p.y - q.y) / d * sd, ny = (p.x - q.x) / d * sd;
            const float ang = std::atan2(ny + 0.7F, nx) + (rnd(id + 40) - 0.5F) * 1.1F;
            const float cx = std::cos(ang), cy = std::sin(ang), len = 3 + rnd(id + 80) * 4;
            const float ex = p.x + cx * len, ey = p.y + cy * len;
            m_plan.bulbs.push_back({p.x, p.y, ex, ey, ex + cx * 3, ey + cy * 3, cx, cy, p.rx, p.ry, p.s, id, 13 + rnd(id + 120) * 9, tone, dying, strand});
        }

        // Lights sit unevenly: dense on the dressed runs, sparse along the way.
        void lamps() {
            for (size_t n = 0; n < m_plan.strands.size(); ++n) {
                const auto& st = m_plan.strands[n];
                float       id = st.key * 97 + m_seed; // by key: lamps don't reshuffle when windows open
                if (st.stub()) { // most torn ends are dark, some carry one failing lamp
                    if (st.pts.size() > 4 && rnd(id + 7) > 0.45F)
                        lamp(st.pts[st.pts.size() - 3], st.pts[st.pts.size() - 4], id, true, static_cast<int>(rnd(id + 160) * MAX_TONES), n);
                    continue;
                }
                float  next = st.s0 + 8 + rnd(id) * 14;
                int    tone = static_cast<int>(rnd(id + 160) * MAX_TONES); // the colours take turns
                size_t i    = 1;
                while (next < st.s0 + st.len) {
                    while (i < st.pts.size() - 1 && st.pts[i].s < next)
                        ++i;
                    const auto& p = st.pts[i];
                    ++id;
                    if (p.z > 0)
                        lamp(p, st.pts[i - 1], id, false, tone++, n);
                    next += p.dressed ? (rnd(id + 200) > 0.75F ? 6 : 15 + rnd(id + 240) * 26) : 48 + rnd(id + 240) * 40;
                }
            }
        }
    };

    // The wire keeps the hue of its lamps, only darker: `level` of their brightness.
    struct SWire {
        SColor idle, focused;
        float  level = 0.4F;

        SColor at(float focus, float k = 1) const {
            const auto c = mix(idle, focused, focus);
            return {c.r * level * k, c.g * level * k, c.b * level * k};
        }
    };

    // Keeps what is already strung up across replans: only new wire grows.
    class CGrowth {
      public:
        void sync(SPlan& plan) {
            float first = 1e9F;
            for (const auto& st : plan.strands)
                if (!m_grown.contains(st.key))
                    first = std::min(first, st.s0);
            std::unordered_map<int64_t, float> next;
            for (auto& st : plan.strands) {
                const auto it = m_grown.find(st.key);
                // a new branch waits for the new wire before it
                st.grown     = it == m_grown.end() ? first - st.s0 : std::min(it->second, st.len);
                next[st.key] = st.grown;
            }
            m_grown = std::move(next);
        }

        // Returns whether anything moved.
        bool step(SPlan& plan, float dt) {
            float remaining = 0;
            for (const auto& st : plan.strands)
                remaining = std::max(remaining, st.len - st.grown);
            if (remaining <= 0)
                return false;
            const float ahead = std::max(420.F, remaining * 1.6F) * dt;
            for (auto& st : plan.strands)
                m_grown[st.key] = st.grown = std::min(st.len, st.grown + ahead);
            return true;
        }

        void clear() {
            m_grown.clear();
        }

      private:
        std::unordered_map<int64_t, float> m_grown;
    };

    // How a spot of the gap looks with respect to focus.
    struct STint {
        float focus  = 0; // 0..1, how much it touches the focused window
        float bright = 1;
    };

    inline void line(std::vector<SPrim>& out, float ax, float ay, float bx, float by, float radius, SColor c, float a) {
        out.push_back({ax, ay, bx, by, radius, LINE, c.r, c.g, c.b, a});
    }

    // Two twisted strands with an uneven pitch. `tint(rx, ry)` returns STint.
    template <typename F>
    void emitWire(std::vector<SPrim>& out, const SPlan& plan, const std::vector<SWindow>& wins, const SWire& wire, F&& tint) {
        out.clear();
        for (const bool behind : {true, false})
            for (const auto& st : plan.strands) {
                const float thin = st.stub() ? 0.75F : 1.F;
                for (int k = 0; k < 2; ++k) {
                    float lx = 0, ly = 0;
                    for (size_t i = 0; i < st.pts.size(); ++i) {
                        const auto& p = st.pts[i];
                        if (p.s - st.s0 > st.grown)
                            break;
                        const auto& a = st.pts[i ? i - 1 : 0];
                        const auto& b = i ? p : st.pts[1];
                        const float dx = b.x - a.x, dy = b.y - a.y, d = std::max(std::hypot(dx, dy), 0.001F);
                        const float o = std::sin(p.s * 0.19F + std::sin(p.s * 0.023F) * 2 + k * 3.14159F) * 1.7F * thin;
                        const float x = p.x - dy / d * o, y = p.y + dx / d * o;
                        if (i && (p.z < 0) == behind) {
                            bool inside = false;
                            for (const auto& w : wins)
                                inside |= behind && p.x > w.r.x && p.x < w.r.x + w.r.w && p.y > w.r.y && p.y < w.r.y + w.r.h;
                            const float w = tint(p.rx, p.ry).focus;
                            line(out, lx, ly, x, y, (k ? 0.55F : 0.8F) * thin, wire.at(w, k ? 1.F : 0.6F), inside ? 0.22F : 1.F);
                        }
                        lx = x;
                        ly = y;
                    }
                }
                // torn end: the copper splays
                const size_t n = st.pts.size() - 1;
                if (behind || !st.fray || n < 2 || st.len > st.grown)
                    continue;
                const auto& p  = st.pts[n];
                const auto& q  = st.pts[n - 2];
                const float an   = std::atan2(p.y - q.y, p.x - q.x);
                const auto  bare = wire.at(tint(p.rx, p.ry).focus, 1.4F);
                for (const auto& [da, len] : {std::pair{-0.75F, 6.F}, std::pair{0.1F, 8.F}, std::pair{0.9F, 5.F}}) {
                    const float mx = p.x + std::cos(an + da * 0.35F) * len * 0.55F, my = p.y + std::sin(an + da * 0.35F) * len * 0.55F;
                    line(out, p.x, p.y, mx, my, 0.35F, bare, 1);
                    line(out, mx, my, p.x + std::cos(an + da) * len, p.y + std::sin(an + da) * len, 0.35F, bare, 1);
                }
            }
    }

    // One lamp at the end of its stalk, in the chosen shape. `v` is how brightly it shines.
    inline void emitLamp(std::vector<SPrim>& out, const SBulb& b, eShape shape, SColor tone, float v, float swell) {
        const float cx = b.cx, cy = b.cy, ex = b.ex, ey = b.ey;
        const auto  body = [&](float from, float len, float radius, eKind kind, float dx, float dy) {
            out.push_back({ex + dx * from, ey + dy * from, ex + dx * (from + len), ey + dy * (from + len), radius, static_cast<float>(kind), tone.r, tone.g, tone.b, v});
        };
        const auto neck = [&](float len, float radius, SColor c) { line(out, ex, ey, ex + cx * len, ey + cy * len, radius, c, 1); };
        const SColor brass = hex(0xB89A5E);

        switch (shape) {
            case SHAPE_DROP:
                neck(1.4F, 1.05F, brass);
                body(1.6F, 11 * swell, 3.3F * swell, TEARDROP, cx, cy);
                break;
            case SHAPE_PEARL:
                neck(1.4F, 1.05F, brass);
                body(1.6F, 6 * swell, 3.F * swell, PEARL, cx, cy);
                break;
            case SHAPE_CRYSTAL:
                neck(1.4F, 1.05F, brass);
                body(1.6F, 12 * swell, 2.8F * swell, CRYSTAL, cx, cy);
                break;
            case SHAPE_MINI: // a long slim holder with a small pointed bulb on its end
                neck(5.5F, 1.2F, hex(0x3F5A45));
                line(out, ex + cx * 4.6F, ey + cy * 4.6F, ex + cx * 5.6F, ey + cy * 5.6F, 1.45F, hex(0x6E8A6A), 1);
                body(5.9F, 6.5F * swell, 1.8F * swell, MINI, cx, cy);
                break;
            case SHAPE_LANTERN: // hangs straight down whichever way its stalk points
                body(-0.5F, 13 * swell, 3.8F * swell, LANTERN, 0, 1);
                break;
            case SHAPE_CAPSULE:
                line(out, b.tx - cx * 1.7F, b.ty - cy * 1.7F, b.tx + cx * 1.7F, b.ty + cy * 1.7F, 1.9F, hex(0x2A2118), 1);
                out.push_back({b.tx - cx * 1.7F, b.ty - cy * 1.7F, b.tx + cx * 1.7F, b.ty + cy * 1.7F, 2.3F * swell, BULB, tone.r, tone.g, tone.b, v});
                break;
        }
    }

    // Where the light of a lamp comes from.
    inline std::pair<float, float> heart(const SBulb& b, eShape shape) {
        switch (shape) {
            case SHAPE_DROP: return {b.ex + b.cx * 6, b.ey + b.cy * 6};
            case SHAPE_CRYSTAL: return {b.ex + b.cx * 7, b.ey + b.cy * 7};
            case SHAPE_PEARL: return {b.ex + b.cx * 4.5F, b.ey + b.cy * 4.5F};
            case SHAPE_MINI: return {b.ex + b.cx * 9, b.ey + b.cy * 9};
            case SHAPE_LANTERN: return {b.ex, b.ey + 7};
            default: return {b.tx, b.ty};
        }
    }

    template <typename F>
    void emitLights(std::vector<SPrim>& out, const SPlan& plan, float t, float glow, const SWire& wire, const SPalette& palette, eShape shape, F&& tint) {
        out.clear();
        for (const auto& b : plan.bulbs) {
            const auto& st    = plan.strands[b.strand];
            const float along = b.s - st.s0;
            if (along > st.grown)
                continue;
            const float fresh   = st.grown < st.len ? std::max(0.F, 1 - (st.grown - along) / 90) : 0;
            const float flicker = !b.dying ? 1.F : std::sin(t * 13 + b.phase) * std::sin(t * 3.1F + b.phase * 2) > 0.35F ? 0.55F : 0.08F;
            const float breathe = 0.76F + 0.18F * std::sin(t * 0.9F - b.s * 0.011F) + 0.06F * std::sin(t * 2.3F + b.phase);
            const STint look    = tint(b.rx, b.ry);
            const float w       = look.focus;
            const float v       = std::min(1.F, breathe + w * 0.2F + fresh) * flicker * look.bright;
            const int   n       = b.tone % std::clamp(palette.count, 1, MAX_TONES);
            const auto  tone    = mix(palette.base[n], palette.focused[n], w);
            const float radius  = (b.glow + fresh * 14) * (0.4F + glow) * (1 + w * 0.45F);
            const auto [gx, gy] = heart(b, shape);
            out.push_back({gx, gy, gx, gy, radius, GLOW, tone.r, tone.g, tone.b, std::min(1.F, v * glow * (1 + w * 0.5F))});
            line(out, b.px, b.py, b.ex, b.ey, 0.5F, wire.at(w), 1);
            emitLamp(out, b, shape, tone, v, 1 + w * 0.15F);
        }
    }
}
