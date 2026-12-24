#pragma once
#include <opencv2/core.hpp>
#include <cmath>

// Map wrist-to-middle-knuckle to "up". Shift along the same axis so the
// fingers, rather than the space beside the palm, are in the landmark crop.
inline cv::Matx23f handCropTransform(cv::Point2f palm, cv::Point2f wrist,
                                     cv::Point2f middle, float palmSize, float outputSize)
{
    const float angle = std::atan2(middle.y - wrist.y, middle.x - wrist.x);
    const float ux = std::cos(angle), uy = std::sin(angle);
    const auto center = palm + cv::Point2f(ux, uy) * (0.5f * palmSize);
    const float scale = outputSize / (2.6f * palmSize);
    const float a = -uy * scale, b = ux * scale;
    const float half = outputSize * 0.5f;
    return {a, b, half - a*center.x - b*center.y,
           -b, a, half + b*center.x - a*center.y};
}
