#pragma once
// The five styles of the garland: what hangs where along a strand, and how the lights behave.
// Pure functions of a seed, so a replan or a restart hangs the same things in the same places.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <string_view>
#include <vector>

namespace Score {

    enum eStyle : int { THREAD = 0, SPRUCE = 1, FROST = 2, BAUBLES = 3, LANTERNS = 4, STYLES = 5 };
    // What hangs on the wire.
    enum eBody : int { DOT = 0, MINI = 1, ICICLE = 2, BALL = 3, LANTERN = 4 };
    enum eScene : int { EMBERS = 0, WAVE = 1, SPARKLE = 2, ROLLCALL = 3, DOZE = 4, CANDLE = 5 };

    constexpr int MAX_TONES = 4;

    struct SStyle {
        const char*                     name;
        std::array<uint32_t, MAX_TONES> lamps, focus; // 0xRRGGBB
        uint32_t                        wire;         // 0: the hue of the lamps
        std::array<int, 3>              scenes;
        int                             sceneCount;
    };

    inline const SStyle& styleOf(int id) {
        static constexpr SStyle ALL[STYLES] = {
            // a thin copper thread of warm points, the quietest of the five
            {"thread", {0xFFB45A, 0xFFD9A0, 0xFF8F3D, 0xFFEBC8}, {0x6FD6FF, 0xBFF0FF, 0x4FA8FF, 0xE8FBFF}, 0xA8703F, {EMBERS, WAVE, DOZE}, 3},
            // the old family garland: green braid, small pointed bulbs
            {"spruce", {0xF04438, 0xFFB52E, 0x35C46A, 0x3D8BFF}, {0xFF6FB0, 0xFFE45C, 0x4FF0C8, 0xA884FF}, 0x3F8A5C, {ROLLCALL, WAVE, EMBERS}, 3},
            // icicles of uneven length with frost between them
            {"frost", {0xCFEAFF, 0x8FC4FF, 0xF4FBFF, 0xA9A8FF}, {0x7DFFD8, 0x4FE0FF, 0xE6FFF8, 0x6FA8FF}, 0x7C93AD, {SPARKLE, WAVE, EMBERS}, 3},
            // few glass balls on threads, deep jewel colours
            {"baubles", {0xC0283C, 0xD99A2B, 0x1F7A5C, 0xE8D9BC}, {0x2E62D9, 0x8E4FD1, 0x19A7A0, 0xDDE6F2}, 0x8C7246, {EMBERS, SPARKLE, WAVE}, 3},
            // small lanterns with a living flame, far apart
            {"lanterns", {0xFF9A33, 0xFFC45C, 0xFF6A2B, 0xFFDC8F}, {0x9BE08A, 0xE6FF9E, 0x58C9A0, 0xFFF1B8}, 0x6E5446, {CANDLE, CANDLE, DOZE}, 2},
        };
        return ALL[std::clamp(id, 0, STYLES - 1)];
    }

    // Unknown names get the default.
    inline int styleFrom(std::string_view name) {
        for (int i = 0; i < STYLES; ++i)
            if (name == styleOf(i).name)
                return i;
        return THREAD;
    }

    struct SRules {
        int   style = THREAD;
        int   tones = MAX_TONES; // colours in use, 1..4
        float size  = 1.F;       // scale of what hangs
        float drop  = 1.F;       // scale of the threads
    };

    class CRng {
      public:
        CRng(uint32_t seed) : m_state(seed * 2654435761U + 0x9E3779B9U) {
            next();
        }
        float next() { // 0..1
            m_state ^= m_state << 13;
            m_state ^= m_state >> 17;
            m_state ^= m_state << 5;
            return (m_state >> 8) / 16777216.F;
        }
        float range(float lo, float hi) {
            return lo + (hi - lo) * next();
        }
        int below(int n) {
            return std::min(n - 1, static_cast<int>(next() * n));
        }

      private:
        uint32_t m_state;
    };

    struct SItem {
        float at;            // distance along the strand
        int   body;          // eBody
        float len, radius;   // px, from the end of the thread down, and across
        float drop;          // thread length, px
        float tilt;          // radians off straight down
        int   tone;          // palette slot
        int   phrase;        // lamps of one phrase light together
        bool  hero = false;  // the one big thing of a window
    };

    // Writes out one strand as a sequence of phrases. `dressed` strands get the whole vocabulary,
    // the connectors only scattered points. The list grows from the start: a longer strand keeps
    // everything the shorter one had.
    inline std::vector<SItem> compose(float len, bool dressed, const SRules& rules, uint32_t seed, bool heroAllowed) {
        CRng               rng(seed);
        std::vector<SItem> out;
        const int          tones = std::clamp(rules.tones, 1, MAX_TONES);
        float              at    = rng.range(8, 28);
        int                phrase = 0, lead = rng.below(tones), accent = lead, last = -1;
        bool               hero = false;

        const auto add = [&](int body, float length, float radius, float drop, float tilt, int tone, bool isHero = false) {
            if (at > len - 2)
                return;
            const float k = body == DOT ? 1.F : rules.size;
            out.push_back({at, body, length * k, radius * k, drop * (body == DOT ? 1.F : rules.drop), tilt, tone, phrase, isHero});
        };
        const auto dot = [&](float radius, float drop, int tone) { add(DOT, radius * 2, radius, drop, rng.range(-0.5F, 0.5F), tone); };
        const auto either = [&](float share) { return rng.next() < share ? accent : lead; };
        // a phrase kind out of n, never the same one twice running
        const auto pick = [&](int n) {
            int k = rng.below(n);
            if (k == last)
                k = (k + 1) % n;
            return last = k;
        };

        while (at < len - 4) {
            accent = tones > 1 ? (lead + 1 + rng.below(tones - 1)) % tones : lead;

            if (!dressed) {
                dot(rng.range(1.5F, 2.1F), rng.range(2, 6), lead);
                at += rng.range(55, 120);
            } else if (rules.style == THREAD) {
                switch (pick(3)) {
                    case 0: // a knot of points, as if the thread were wound on itself
                        for (int n = 3 + rng.below(5); n > 0; --n) {
                            dot(rng.range(1.2F, 2.6F), rng.range(0, 11), either(0.2F));
                            at += rng.range(4, 9);
                        }
                        at += rng.range(22, 48);
                        break;
                    case 1: { // a run that opens up or closes in
                        const float ratio = rng.next() < 0.5F ? 1.35F : 0.74F;
                        float       gap   = ratio > 1 ? rng.range(7, 10) : rng.range(22, 30);
                        for (int n = 4 + rng.below(3); n > 0; --n) {
                            dot(rng.range(1.5F, 2.3F), rng.range(1, 5), lead);
                            at += gap;
                            gap *= ratio;
                        }
                        at += rng.range(12, 30);
                        break;
                    }
                    default: // one brighter drop on its own
                        at += rng.range(10, 24);
                        dot(rng.range(3.F, 3.6F), rng.range(8, 16), accent);
                        at += rng.range(34, 64);
                }
            } else if (rules.style == SPRUCE) {
                switch (pick(3)) {
                    case 0: // two or three splayed from one twist
                        for (int n = 2 + rng.below(2), k = 0; k < n; ++k) {
                            add(MINI, rng.range(7, 8.5F), rng.range(2.1F, 2.5F), rng.range(2, 5), (k - (n - 1) / 2.F) * rng.range(0.55F, 0.85F), k % 2 ? accent : lead);
                            at += rng.range(3, 7);
                        }
                        at += rng.range(26, 46);
                        break;
                    case 1: // a loose row, each pointing its own way
                        for (int n = 3 + rng.below(3); n > 0; --n) {
                            add(MINI, rng.range(6.5F, 8.5F), rng.range(2.F, 2.4F), rng.range(1, 6), rng.range(-0.8F, 0.8F), either(0.35F));
                            at += rng.range(13, 24);
                        }
                        at += rng.range(8, 26);
                        break;
                    default:
                        add(MINI, 10, 3, rng.range(6, 12), rng.range(-0.2F, 0.2F), accent);
                        at += rng.range(36, 62);
                }
            } else if (rules.style == FROST) {
                switch (pick(3)) {
                    case 0: { // a ragged fringe, longest off centre
                        const int n = 4 + rng.below(4), peak = 1 + rng.below(n - 2);
                        for (int k = 0; k < n; ++k) {
                            const float near = 1.F - std::abs(k - peak) / static_cast<float>(n);
                            add(ICICLE, 7 + 19 * near * near * rng.range(0.7F, 1.15F), rng.range(1.5F, 2.4F), rng.range(0, 2.5F), 0, either(0.25F));
                            at += rng.range(5, 8.5F);
                        }
                        at += rng.range(26, 54);
                        break;
                    }
                    case 1: // hoarfrost: fine points, no icicles
                        for (int n = 2 + rng.below(4); n > 0; --n) {
                            dot(rng.range(1.1F, 2.F), rng.range(0, 9), either(0.5F));
                            at += rng.range(7, 17);
                        }
                        at += rng.range(16, 36);
                        break;
                    default:
                        add(ICICLE, rng.range(15, 25), 2.6F, rng.range(5, 12), 0, accent);
                        at += rng.range(12, 20);
                        dot(1.4F, rng.range(2, 6), lead);
                        at += rng.range(30, 56);
                }
            } else if (rules.style == BAUBLES) {
                const int k = pick(3);
                if (heroAllowed && !hero && (phrase >= 2 || at > len * 0.5F)) {
                    hero = true;
                    at += 12;
                    add(BALL, 19, 9.5F, rng.range(12, 20), 0, lead, true);
                    at += 40;
                } else if (k == 0) { // two that are not twins
                    add(BALL, 13, 6.5F, rng.range(10, 18), 0, lead);
                    at += rng.range(13, 18);
                    add(BALL, 8.4F, 4.2F, rng.range(1, 6), 0, accent);
                    at += rng.range(36, 62);
                } else if (k == 1) {
                    add(BALL, 11, rng.range(4.8F, 6.2F), rng.range(3, 20), 0, accent);
                    at += rng.range(40, 70);
                } else { // warm points between the glass
                    for (int n = 2 + rng.below(3); n > 0; --n) {
                        dot(rng.range(1.3F, 1.9F), rng.range(1, 6), lead);
                        at += rng.range(10, 20);
                    }
                    at += rng.range(18, 40);
                }
            } else { // LANTERNS
                const bool  big   = heroAllowed && !hero && (phrase >= 1 || at > len * 0.4F);
                const float scale = big ? 1.4F : rng.range(0.85F, 1.05F);
                if (big || pick(2) == 0) {
                    hero |= big;
                    add(LANTERN, 14 * scale, 4.4F * scale, big ? rng.range(10, 16) : rng.range(2, 14), 0, big ? lead : accent, big);
                    at += rng.range(30, 44);
                } else {
                    for (int n = 1 + rng.below(3); n > 0; --n) {
                        dot(rng.range(1.2F, 1.8F), rng.range(1, 5), lead);
                        at += rng.range(14, 30);
                    }
                    at += rng.range(24, 60);
                }
            }
            lead = accent;
            ++phrase;
        }
        return out;
    }

    // ---- light over time -------------------------------------------------------------------

    inline float hash01(uint32_t v) {
        v ^= v >> 16;
        v *= 0x7feb352dU;
        v ^= v >> 15;
        v *= 0x846ca68bU;
        v ^= v >> 16;
        return (v >> 8) / 16777216.F;
    }

    struct SLamp {
        float s;      // distance from the root of the tree
        float total;  // length of the longest way
        float phase;  // its own
        int   phrase; // unique across strands
        bool  hero;
    };

    // Every scene of the style gets a turn before one repeats, and none plays twice in a row.
    inline int sceneAt(int slot, int style, uint32_t seed) {
        const auto& st    = styleOf(style);
        const int   n     = st.sceneCount;
        const auto  order = [&](int round) {
            auto o = st.scenes;
            CRng rng(seed * 31 + round);
            for (int i = n - 1; i > 0; --i)
                std::swap(o[i], o[rng.below(i + 1)]);
            return o;
        };
        if (n == 2) // two can only take turns
            return st.scenes[(slot + seed) % 2 == 0 ? 0 : 2];
        // the last of a round and the first of the next must differ
        const auto fixed = [&](int round) {
            auto o = order(round);
            if (round > 0 && o[0] == order(round - 1)[n - 1])
                std::swap(o[0], o[1]);
            return o;
        };
        return fixed(slot / n)[slot % n];
    }

    inline float sceneLevel(int scene, float t, float since, float length, const SLamp& l) {
        const float breathe = 0.78F + 0.14F * std::sin(t * (0.5F + 0.6F * hash01(static_cast<uint32_t>(l.phase * 977))) + l.phase);
        if (scene == CANDLE) { // a flame: two slow sways and a nervous one
            const float f = std::sin(t * 2.1F + l.phase) * 0.06F + std::sin(t * 3.3F + l.phase * 2.3F) * 0.05F + std::sin(t * 7.1F + l.phase * 5) * 0.035F;
            return 0.85F + (l.hero ? 0.6F : 1.F) * f;
        }
        if (l.hero) // the eye needs something that stays
            return scene == DOZE ? 0.8F : 0.92F + 0.05F * std::sin(t * 0.7F + l.phase);
        switch (scene) {
            case WAVE: { // a warm front walks out from the root, again and again
                const float speed = 190.F, width = 110.F, period = l.total + 700.F;
                const float d     = std::fmod(since * speed, period) - l.s;
                const float crest = d < 0 ? std::exp(-d * d / (width * width * 0.25F)) : std::exp(-d / (width * 1.8F));
                return 0.5F + 0.55F * crest;
            }
            case SPARKLE: { // dim room, single lamps catching the light
                const float beat = t * 1.6F + l.phase * 3.7F;
                const float cell = std::floor(beat);
                const bool  on   = hash01(static_cast<uint32_t>(cell) * 131U + static_cast<uint32_t>(l.phase * 7919)) > 0.87F;
                return 0.55F + (on ? 0.55F * std::sin(3.14159F * (beat - cell)) : 0.F);
            }
            case ROLLCALL: { // the phrases answer one another in no particular order
                const float turn = std::fmod(since * 0.55F + hash01(l.phrase * 2246822519U) * 6.F, 6.F);
                return 0.52F + (turn < 1.6F ? 0.55F * std::sin(3.14159F * turn / 1.6F) : 0.F);
            }
            case DOZE: { // falls asleep from the far end, then wakes from the root
                const float u     = std::clamp(since / std::max(length, 1.F), 0.F, 1.F);
                const float far   = l.total > 0 ? l.s / l.total : 0.F;
                const float sleep = std::clamp((u * 2.2F - (1.F - far)) * 2.5F, 0.F, 1.F);
                const float wake  = std::clamp((u - 0.68F - far * 0.2F) * 9.F, 0.F, 1.F);
                return breathe * (1.F - 0.6F * sleep * (1.F - wake));
            }
            default: return breathe;
        }
    }

    // Brightness of a lamp at time t: scenes of uneven length, each fading into the next.
    inline float level(float t, const SLamp& l, int style, uint32_t seed) {
        constexpr float SLOT = 17.F, FADE = 2.5F;
        const auto      start = [seed](int i) { return i <= 0 ? 0.F : i * SLOT + (hash01(seed * 977U + i) - 0.5F) * 12.F; };
        int             i     = std::max(0, static_cast<int>(t / SLOT));
        if (t < start(i))
            --i;
        else if (t >= start(i + 1))
            ++i;
        const float since = t - start(i), length = start(i + 1) - start(i);
        const float now   = sceneLevel(sceneAt(i, style, seed), t, since, length, l);
        if (i == 0 || since >= FADE)
            return now;
        const float before = sceneLevel(sceneAt(i - 1, style, seed), t, t - start(i - 1), start(i) - start(i - 1), l);
        return before + (now - before) * (since / FADE);
    }
}
