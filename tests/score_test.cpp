#include "garland_geom.hpp"
#include <cassert>
#include <cstdio>

int main() {
    const std::vector<Geom::SWindow> wins = {{{20, 20, 658, 728}, 1}, {{688, 20, 658, 359}, 2}, {{688, 389, 658, 359}, 3}};
    for (int style = 0; style < Score::STYLES; ++style) {
        assert(Score::styleFrom(Score::styleOf(style).name) == style);
        for (uint32_t seed = 0; seed < 300; ++seed)
            for (int tones = 1; tones <= 4; ++tones) {
                const auto items  = Score::compose(900, true, {style, tones, 1, 1}, seed, true);
                const auto longer = Score::compose(1200, true, {style, tones, 1, 1}, seed, false);
                int        heroes = 0;
                assert(!items.empty() && !longer.empty());
                for (size_t i = 0; i < items.size(); ++i) {
                    heroes += items[i].hero;
                    assert(items[i].tone >= 0 && items[i].tone < tones);
                    assert(items[i].at >= 0 && items[i].at <= 900);
                    assert(!i || items[i].at > items[i - 1].at);
                }
                assert(heroes <= 1);
            }

        // scenes never repeat back to back, the light never goes out
        for (uint32_t seed = 1; seed < 40; ++seed)
            for (int slot = 1; slot < 90; ++slot)
                if (Score::styleOf(style).sceneCount > 2)
                    assert(Score::sceneAt(slot, style, seed) != Score::sceneAt(slot - 1, style, seed));
        for (int lamp = 0; lamp < 30; ++lamp) {
            const Score::SLamp l{lamp * 80.F, 2400, lamp * 1.7F, lamp / 3, lamp % 13 == 0};
            for (int f = 0; f < 3000; ++f) {
                const float v = Score::level(f * 0.1F, l, style, 5);
                assert(v > 0.2F && v < 1.25F);
            }
        }

        // nothing shaped leaves the screen
        int shaped = 0, all = 0, big = 0;
        for (int seed = 0; seed < 100; ++seed) {
            const auto plan = Geom::CPlanter(wins, 1366, 768, seed, -1, {style, 4, 1, 1}).plant();
            for (const auto& b : plan.bulbs) {
                ++all;
                big += b.hero;
                if (b.body == Score::DOT)
                    continue;
                ++shaped;
                assert(b.py + b.drop + b.len <= 768);
            }
        }
        std::printf("%-9s per layout: %.0f lamps, %.0f shaped, %.1f big\n", Score::styleOf(style).name, all / 100.F, shaped / 100.F, big / 100.F);
    }
}
