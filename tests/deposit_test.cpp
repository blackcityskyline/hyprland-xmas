#include "deposit.hpp"
#include <cassert>

int main() {
    const int            w = 40, h = 60;
    std::vector<uint8_t> dep(w * h, 0);
    // a thick surface with its top edge at row 30
    const auto solid = [](int, int y) { return y >= 30 && y < 55; };
    for (int i = 0; i < 900; ++i)
        Deposit::add(dep, w, h, 10 + i % 20, 30 + i % 25, 160, 6, solid);
    // one solid heap seated on the top edge, no holes, never taller than allowed
    for (int x = 12; x < 28; ++x) {
        for (int y = 26; y <= 31; ++y)
            assert(dep[y * w + x] >= Deposit::FULL);
        assert(dep[25 * w + x] == 0);
        assert(dep[32 * w + x] == 0);
    }
    // nothing to lie on, nothing kept; a full heap turns the flake away
    assert(Deposit::add(dep, w, h, 20, 5, 160, 6, solid).y0 < 0);
    for (int i = 0; i < 400; ++i)
        Deposit::add(dep, w, h, 20, 40, 160, 6, solid);
    assert(Deposit::add(dep, w, h, 20, 40, 160, 6, solid).y0 < 0);
    return 0;
}
