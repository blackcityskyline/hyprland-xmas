#include "curve.hpp"
#include <cassert>
#include <cmath>

int main() {
    std::vector<CCurvePile::SSpill> spills;

    // flat ledge: snow lands, stays, and never exceeds its cap
    CCurvePile flat;
    flat.build({{0, 100}, {200, 100}}, 16);
    assert(flat.valid());
    for (int i = 0; i < 40; ++i)
        assert(flat.land(100, 0, 110, 3, 6, spills));
    assert(flat.area() > 0);
    assert(flat.heights()[flat.heights().size() / 2] > 0);
    for (float h : flat.heights())
        assert(h >= 0 && h <= 16.01F);

    // rounded head: snow spills off the curved sides instead of growing forever
    std::vector<std::pair<float, float>> arc;
    for (int i = 0; i <= 40; ++i) {
        const float a = 3.14159F + i * 3.14159F / 40;
        arc.push_back({100 + std::cos(a) * 60, 100 + std::sin(a) * 60});
    }
    CCurvePile round;
    round.build(arc, 14);
    assert(round.valid());
    spills.clear();
    for (int i = 0; i < 400; ++i)
        round.land(100, 0, 200, 3, 6, spills);
    assert(!spills.empty());
    for (float h : round.heights())
        assert(h >= 0 && h <= 14.01F);
    assert(round.area() > 0);

    // cursor shovel cuts the heap and knocks it off
    const float before = flat.area();
    spills.clear();
    assert(flat.shovel(100, 96, spills));
    assert(!spills.empty() && flat.area() < before);

    std::vector<CCurvePile::SSpill> shed;
    round.shed(shed);
    assert(!shed.empty());
    assert(round.area() == 0);
    return 0;
}
