#pragma once
#include "vision/training_capture.hpp"
#include <json/json.h>

namespace training
{
inline std::string cameraId(unsigned i) { return "c" + std::to_string(i); }

struct Setup
{
    Json::Value metadata;
    std::string missing;
    Setup(const std::filesystem::path& config, const CameraTransforms& transforms);
};
}
