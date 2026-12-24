#pragma once

#include <cmath>
#include <cstddef>
#include <limits>

// The temporal locator reports event confidence separately from spatial logits.
inline bool dartEventPresent(float logit)
{
    return std::isfinite(logit) && logit >= 0.f;
}

struct DartHeatmapPeak
{
    size_t index = 0;
    float logit = -std::numeric_limits<float>::infinity();
    bool valid() const { return std::isfinite(logit); }
};

inline DartHeatmapPeak findDartHeatmapPeak(const float* logits, size_t count)
{
    DartHeatmapPeak peak;
    for(size_t i = 0; i < count; ++i)
    {
        // Fail closed on invalid model output, including NaNs outside the peak.
        if(!std::isfinite(logits[i])) return {};
        if(logits[i] > peak.logit) peak = {i, logits[i]};
    }
    return peak;
}
