#pragma once
#include "detect/wire_calibration.hpp"
#include "detect/board_geometry.hpp"
#include <optional>
#include <opencv2/core.hpp>
#include <array>
#include <filesystem>
#include <vector>

struct CaptureCalibration
{
    std::array<double,9> homography{};
    std::vector<cv::Point2f> points;
    bool calibrated = false; // homography is valid, including automatic k=0
    std::optional<board::Model> automatic;
};
using CameraImages = std::array<cv::Mat, EXPECTED_CAMERA_COUNT>;
using CameraTransforms = std::array<CaptureCalibration, EXPECTED_CAMERA_COUNT>;

struct InferenceCapture
{
    CameraImages images;
    CameraTransforms transforms;
};

CameraTransforms captureCameraTransforms();
// Prepared off the frame loop. Replace all three camera maps together.
void activateBoardAlignment(const board::Models& models, board::Maps maps);
void selectWireCalibration(bool enabled=true);
uint64_t calibrationGeneration();
// Returns the capture stem, or an error description. JSON is published last.
std::string saveInferenceCapture(const CameraImages& frames, const CameraTransforms& transforms,
                                 const std::filesystem::path& directory, uint32_t sequence,
                                 bool missedDart, bool& ok);
