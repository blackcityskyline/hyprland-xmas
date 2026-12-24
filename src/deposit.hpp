#pragma once
// Snow packed into a grid over the wallpaper. A flake does not stay where it was
// caught: it lies down on the top edge of that surface, so snow builds solid
// heaps instead of speckles. No Hyprland or GL here.
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <vector>

namespace Deposit {
    constexpr int     SEAT = 2;   // rows a heap overlaps the surface it lies on
    constexpr uint8_t FULL = 200; // a cell this dense carries weight

    // Packs `mass` around column x for a flake caught at row y. `solid(x, y)` says
    // where the picture has a surface. A heap is at most `maxRows` tall. Returns
    // the rows touched, or {-1, -1} when there is no room left.
    struct SRows {
        int y0 = -1, y1 = -1;
    };

    struct SSpot {
        int base = -1, row = -1; // bottom of the heap, first cell with room
        int tall() const {
            return base - row;
        }
    };

    // Snow lies on the top edge of whatever caught it, and grows upwards.
    template <typename F>
    SSpot spot(const std::vector<uint8_t>& dep, int w, int h, int x, int y, int maxRows, F&& solid) {
        SSpot out;
        if (!solid(x, y))
            return out;
        int top = y;
        while (top > 0 && solid(x, top - 1))
            --top;
        out.base = std::min(h - 1, top + SEAT - 1);
        int r    = out.base;
        while (r >= 0 && dep[static_cast<size_t>(r) * w + x] >= FULL)
            --r;
        if (r >= 0 && out.base - r < maxRows)
            out.row = r;
        return out;
    }

    template <typename F>
    SRows add(std::vector<uint8_t>& dep, int w, int h, int x, int y, int mass, int maxRows, F&& solid) {
        SRows out;
        if (x < 0 || x >= w || y < 0 || y >= h || !solid(x, y))
            return out;
        // the same surface one column over: its top edge is close to ours
        const auto near = [&](int n, const SSpot& own) {
            SSpot best;
            if (n < 0 || n >= w)
                return best;
            for (const int dy : {0, 1, -1, 2, -2}) {
                const int from = own.base + dy;
                if (from < 0 || from >= h || !solid(n, from))
                    continue;
                const SSpot s = spot(dep, w, h, n, from, maxRows, solid);
                return std::abs(s.base - own.base) <= 3 ? s : best; // don't bridge a gap
            }
            return best;
        };
        SSpot own = spot(dep, w, h, x, y, maxRows, solid);
        int   at  = x;
        // slides to where the heap is clearly lower, which evens it out
        for (int steps = 0; steps < 6; ++steps) {
            int   next = at;
            SSpot low  = own;
            for (const int n : {at - 1, at + 1}) {
                const SSpot s = near(n, own);
                if (s.row >= 0 && (low.row < 0 || s.tall() < low.tall() - 1)) {
                    next = n;
                    low  = s;
                }
            }
            if (next == at)
                break;
            at  = next;
            own = low;
        }
        if (own.row < 0)
            return out;
        for (int k = -1; k <= 1; ++k) {
            const SSpot s = k == 0 ? own : near(at + k, own);
            if (s.row < 0)
                continue;
            auto& c = dep[static_cast<size_t>(s.row) * w + at + k];
            c       = static_cast<uint8_t>(std::min(255, c + (k == 0 ? mass : mass / 2)));
            out.y0  = out.y0 < 0 ? s.row : std::min(out.y0, s.row);
            out.y1  = std::max(out.y1, s.row);
        }
        return out;
    }
}
