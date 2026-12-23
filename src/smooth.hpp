#pragma once
// A combed copy of a snow profile for drawing. The heap itself keeps its detail.
#include <vector>

inline std::vector<float> smoothed(const std::vector<float>& h, int passes = 3) {
    std::vector<float> out = h;
    for (int p = 0; p < passes; ++p) {
        float prev = out.empty() ? 0 : out.front();
        for (size_t i = 1; i + 1 < out.size(); ++i) {
            const float cur = out[i];
            out[i]          = (prev + 2 * cur + out[i + 1]) / 4;
            prev            = cur;
        }
    }
    return out;
}
