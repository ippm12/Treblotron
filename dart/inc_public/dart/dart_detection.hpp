#pragma once

inline constexpr unsigned DARTS_PER_VISIT = 3;

struct DartDetection
{
    float angle;            // degrees, 0 = right, positive clockwise on screen
    float normalizedRadius; // 1 at the outer double wire
};
