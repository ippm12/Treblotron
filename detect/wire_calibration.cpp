/**
 * wire_calibration.cpp
 *
 * Wire calibration storage, homography fitting, and frame warping.
 */

#include "detect/wire_calibration.hpp"
#include "detect/inference_capture.hpp"
#include <mutex>
#include <atomic>
#include "dart/dart_defs.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/calib3d.hpp>

#include <array>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <vector>


// ============================================================================
// Constants — match DartModelTraining template space
// ============================================================================

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

// Center of the 720x720 destination image
static constexpr float TEMPLATE_CENTER = WARPED_OUTPUT_SIZE * 0.5f;

// Clicks mark the blade peaks in the same coordinates as automatic alignment.
static constexpr float BOARD_RADIUS_PX = float(DartBoardGeometry::Template::DOUBLE_OUTER_PX);

// Ring radius ratios and wire angles live in the header — the calibration
// screen draws the same template geometry the homography is fitted to.
static constexpr float RING_RATIO_OUTER_DOUBLE = 1.000f;
static constexpr float RING_RATIO_OUTER_TRIPLE = WIRE_TRIPLE_RADIUS_RATIO;

static constexpr uint32_t POINTS_PER_RING = WIRE_POINTS_PER_RING;


// ============================================================================
// Per-camera state
// ============================================================================

struct WireCalibrationSlot
{
    std::vector<cv::Point2f> points;     // up to 40 clicked points
    cv::Mat                  homography;

    // Pre-baked remap tables — cv::remap with fixed-point maps is dramatically
    // faster than cv::warpPerspective on ARM because the per-pixel inverse
    // homography evaluation + interpolation-weight compute happens once at
    // calibration time instead of every frame. map1 is CV_16SC2 (integer src
    // coordinates), map2 is CV_16UC1 (interpolation weights).
    cv::Mat                  remapXY;    // CV_16SC2, 720x720
    cv::Mat                  remapFrac;  // CV_16UC1, 720x720

    bool                     calibrated = false;
};

static std::mutex f_calibrationMutex;
static std::array<WireCalibrationSlot, EXPECTED_CAMERA_COUNT> f_slots;
static std::optional<board::Models> f_models;
static board::Maps f_maps;
static bool f_legacy = true;
static std::atomic<uint64_t> f_generation{0};

uint64_t calibrationGeneration() { return f_generation.load(); }

void activateBoardAlignment(const board::Models& models, board::Maps maps)
{
    std::lock_guard lock(f_calibrationMutex);
    f_maps=std::move(maps);
    f_models=models;
    f_legacy=false;
    ++f_generation;
}

void selectWireCalibration(bool enabled)
{
    std::lock_guard lock(f_calibrationMutex);
    f_models.reset();
    f_maps={};
    f_legacy=enabled;
    ++f_generation;
}
static std::array<cv::Point2f, WIRE_POINTS_PER_CAMERA> f_templatePoints;
static bool f_initialized = false;


// ============================================================================
// Template point computation
// ============================================================================

static void computeTemplatePoints()
{
    // Two rings (triple, double), 20 points each, clockwise from 20/1 wire.
    // Order in the template array: [triple 0..19, double 0..19].
    const float ringRadii[2] = {
        BOARD_RADIUS_PX * RING_RATIO_OUTER_TRIPLE,
        BOARD_RADIUS_PX * RING_RATIO_OUTER_DOUBLE
    };

    for(uint32_t ring = 0; ring < 2; ring++)
    {
        for(uint32_t i = 0; i < POINTS_PER_RING; i++)
        {
            float angleDeg = WIRE_START_ANGLE_DEG + static_cast<float>(i) * WIRE_SEGMENT_ANGLE_DEG;
            float angleRad = angleDeg * static_cast<float>(M_PI) / 180.0f;
            float x = TEMPLATE_CENTER + ringRadii[ring] * std::cos(angleRad);
            float y = TEMPLATE_CENTER + ringRadii[ring] * std::sin(angleRad);
            f_templatePoints[ring * POINTS_PER_RING + i] = {x, y};
        }
    }
}


// ============================================================================
// Lifecycle
// ============================================================================

void initializeWireCalibration()
{
    std::lock_guard<std::mutex> lock(f_calibrationMutex);
    if(f_initialized)
    {
        return;
    }

    for(auto& slot : f_slots)
    {
        slot.points.clear();
        slot.points.reserve(WIRE_POINTS_PER_CAMERA);
        slot.homography.release();
        slot.remapXY.release();
        slot.remapFrac.release();
        slot.calibrated = false;
    }

    computeTemplatePoints();
    f_initialized = true;

    LOG_INFO(DETECT_LOG_ID, "Wire calibration initialized");
}


void shutdownWireCalibration()
{
    selectWireCalibration();
    std::lock_guard<std::mutex> lock(f_calibrationMutex);
    for(auto& slot : f_slots)
    {
        slot.points.clear();
        slot.homography.release();
        slot.remapXY.release();
        slot.remapFrac.release();
        slot.calibrated = false;
    }
    f_initialized = false;
}


// ============================================================================
// Homography fitting
// ============================================================================

static void recomputeHomography(uint32_t camIndex)
{
    WireCalibrationSlot& slot = f_slots[camIndex];

    if(slot.points.size() != WIRE_POINTS_PER_CAMERA)
    {
        slot.homography.release();
        slot.calibrated = false;
        return;
    }

    std::vector<cv::Point2f> dst(f_templatePoints.begin(), f_templatePoints.end());

    slot.homography = cv::findHomography(slot.points, dst, cv::RANSAC, 3.0);
    if(slot.homography.empty())
    {
        slot.calibrated = false;
        LOG_WARNING(DETECT_LOG_ID, "findHomography failed for camera {}", camIndex);
        return;
    }

    // Bake the inverse homography into a pair of dense 720x720 remap tables.
    // For each destination pixel (u, v) we compute the source coordinate
    //   [sx, sy, w] = H_inv * [u, v, 1]
    //   (sx, sy) /= w
    // then convertMaps() packs them into the INTER_LINEAR fixed-point format
    // that cv::remap's NEON path accelerates. This moves the expensive
    // per-pixel perspective math out of the capture hot loop entirely.
    cv::Mat Hinv = slot.homography.inv();
    const double* H = Hinv.ptr<double>(0);

    const int N = static_cast<int>(WARPED_OUTPUT_SIZE);
    cv::Mat mapX(N, N, CV_32FC1);
    cv::Mat mapY(N, N, CV_32FC1);
    for(int v = 0; v < N; v++)
    {
        float* rowX = mapX.ptr<float>(v);
        float* rowY = mapY.ptr<float>(v);
        for(int u = 0; u < N; u++)
        {
            double w = H[6] * u + H[7] * v + H[8];
            double sx = (H[0] * u + H[1] * v + H[2]) / w;
            double sy = (H[3] * u + H[4] * v + H[5]) / w;
            rowX[u] = static_cast<float>(sx);
            rowY[u] = static_cast<float>(sy);
        }
    }
    cv::convertMaps(mapX, mapY, slot.remapXY, slot.remapFrac, CV_16SC2);

    slot.calibrated = true;
    LOG_INFO(DETECT_LOG_ID, "Camera {} calibrated ({} points, remap tables baked)",
             camIndex, slot.points.size());
}


// ============================================================================
// Point management
// ============================================================================

uint32_t getWirePointCount(uint32_t camIndex)
{
    std::lock_guard lock(f_calibrationMutex);
    if(camIndex >= EXPECTED_CAMERA_COUNT) return 0;
    return static_cast<uint32_t>(f_slots[camIndex].points.size());
}


bool isCameraCalibrated(uint32_t camIndex)
{
    std::lock_guard lock(f_calibrationMutex);
    if(camIndex >= EXPECTED_CAMERA_COUNT) return false;
    return f_models.has_value() || (f_legacy && f_slots[camIndex].calibrated);
}


void addWirePoint(uint32_t camIndex, float srcX, float srcY)
{
    std::lock_guard<std::mutex> lock(f_calibrationMutex);
    if(camIndex >= EXPECTED_CAMERA_COUNT) return;

    WireCalibrationSlot& slot = f_slots[camIndex];
    if(slot.points.size() >= WIRE_POINTS_PER_CAMERA)
    {
        return;
    }

    slot.points.push_back({srcX, srcY});

    if(slot.points.size() == WIRE_POINTS_PER_CAMERA)
    {
        recomputeHomography(camIndex);
        ++f_generation;
    }
}


void undoLastWirePoint(uint32_t camIndex)
{
    std::lock_guard<std::mutex> lock(f_calibrationMutex);
    if(camIndex >= EXPECTED_CAMERA_COUNT) return;

    WireCalibrationSlot& slot = f_slots[camIndex];
    if(!slot.points.empty())
    {
        slot.points.pop_back();
        ++f_generation;
        slot.homography.release();
        slot.remapXY.release();
        slot.remapFrac.release();
        slot.calibrated = false;
    }
}


void clearWirePoints(uint32_t camIndex)
{
    std::lock_guard<std::mutex> lock(f_calibrationMutex);
    if(camIndex >= EXPECTED_CAMERA_COUNT) return;

    WireCalibrationSlot& slot = f_slots[camIndex];
    ++f_generation;
    slot.points.clear();
    slot.homography.release();
    slot.remapXY.release();
    slot.remapFrac.release();
    slot.calibrated = false;
}


bool getWirePoint(uint32_t camIndex, uint32_t pointIndex, float& outX, float& outY)
{
    std::lock_guard lock(f_calibrationMutex);
    if(camIndex >= EXPECTED_CAMERA_COUNT) return false;

    const WireCalibrationSlot& slot = f_slots[camIndex];
    if(pointIndex >= slot.points.size())
    {
        return false;
    }

    outX = slot.points[pointIndex].x;
    outY = slot.points[pointIndex].y;
    return true;
}


bool getWireTarget(uint32_t pointIndex, WireTarget& out)
{
    if(pointIndex >= WIRE_POINTS_PER_CAMERA)
    {
        return false;
    }

    // Same ordering as computeTemplatePoints(): triple ring first, then double,
    // each running clockwise from the 20/1 wire.
    const uint32_t ring  = pointIndex / POINTS_PER_RING;
    const uint32_t index = pointIndex % POINTS_PER_RING;

    // Wire `index` divides the two beds either side of it. The board layout is
    // already in clockwise order starting at 20, and wire 0 is the 20/1 wire,
    // so the bed before the wire is layout[index] and the one after is the next.
    const uint8_t* layout = getBoardLayout();

    out.tripleRing    = (ring == 0);
    out.wireIndex     = index;
    out.sectionBefore = layout[index];
    out.sectionAfter  = layout[(index + 1) % POINTS_PER_RING];
    out.angleDeg      = WIRE_START_ANGLE_DEG +
                        static_cast<float>(index) * WIRE_SEGMENT_ANGLE_DEG;
    return true;
}


bool getNextWireTarget(uint32_t camIndex, WireTarget& out)
{
    std::lock_guard lock(f_calibrationMutex);
    if(camIndex >= EXPECTED_CAMERA_COUNT) return false;

    // getWirePointCount() takes this same non-recursive lock.
    return getWireTarget(static_cast<uint32_t>(f_slots[camIndex].points.size()), out);
}


// ============================================================================
// Warping
// ============================================================================

static bool warp(uint32_t camIndex, const cv::Mat& src, cv::Mat& dst, int interpolation)
{
    if(camIndex >= EXPECTED_CAMERA_COUNT || src.empty()) return false;
    cv::Mat map,frac;
    {
        std::lock_guard lock(f_calibrationMutex);
        if(f_models)
        {
            if(src.size()!=cv::Size(1280,720)) return false;
            map=f_maps[camIndex];
        }
        else
        {
            const auto& slot=f_slots[camIndex];
            if(!f_legacy || !slot.calibrated) return false;
            map=slot.remapXY;
            frac=slot.remapFrac;
        }
    }
    cv::remap(src,dst,map,frac,interpolation,cv::BORDER_CONSTANT);
    return true;
}

bool warpCameraFrame(uint32_t camIndex, const cv::Mat& src, cv::Mat& dst)
{
    return warp(camIndex,src,dst,cv::INTER_LINEAR);
}

bool warpCameraMask(uint32_t camIndex, const cv::Mat& src, cv::Mat& dst)
{
    return warp(camIndex,src,dst,cv::INTER_NEAREST);
}


static bool copyHomography(uint32_t camIndex, double out[9])
{
    if(camIndex >= EXPECTED_CAMERA_COUNT || out == nullptr) return false;
    if(f_models)
    {
        const auto& m=(*f_models)[camIndex];
        if(m.k!=0) return false;
        auto H=board::scoring*m.A*board::normalize;
        std::copy_n(H.val,9,out);
        return true;
    }
    if(!f_legacy) return false;

    const WireCalibrationSlot& slot = f_slots[camIndex];
    if(!slot.calibrated || slot.homography.empty()) return false;

    // findHomography always returns a 3x3 CV_64F; copy element-wise rather than
    // memcpy'ing so a non-continuous Mat can never be read wrong.
    for(int r = 0; r < 3; r++)
    {
        for(int c = 0; c < 3; c++)
        {
            out[r * 3 + c] = slot.homography.at<double>(r, c);
        }
    }
    return true;
}

bool getCameraHomography(uint32_t camIndex, double out[9])
{
    std::lock_guard lock(f_calibrationMutex);
    return copyHomography(camIndex,out);
}


// ============================================================================
// Save / Load
// ============================================================================

Status saveWireCalibration(const std::string& path)
{
    std::lock_guard lock(f_calibrationMutex);
    std::error_code ec;
    std::filesystem::path p(path);
    if(p.has_parent_path())
    {
        std::filesystem::create_directories(p.parent_path(), ec);
        if(ec)
        {
            LOG_ERROR(DETECT_LOG_ID, "Failed to create config directory: {}", ec.message());
            return STATUS_ERROR_GENERIC;
        }
    }

    std::ofstream out(path, std::ios::trunc);
    if(!out)
    {
        LOG_ERROR(DETECT_LOG_ID, "Failed to open {} for writing", path);
        return STATUS_ERROR_GENERIC;
    }

    out << "# wire_calibration.txt\n";
    out << "# 40 points per camera: 20 outer-triple, 20 outer-double\n";

    for(uint32_t c = 0; c < EXPECTED_CAMERA_COUNT; c++)
    {
        const WireCalibrationSlot& slot = f_slots[c];
        if(slot.points.size() != WIRE_POINTS_PER_CAMERA)
        {
            continue;
        }

        out << "camera " << c << "\n";
        for(const auto& pt : slot.points)
        {
            out << pt.x << " " << pt.y << "\n";
        }
    }

    LOG_INFO(DETECT_LOG_ID, "Wire calibration saved to {}", path);
    return STATUS_OK;
}


Status loadWireCalibration(const std::string& path)
{
    std::lock_guard<std::mutex> lock(f_calibrationMutex);
    std::ifstream in(path);
    if(!in)
    {
        LOG_INFO(DETECT_LOG_ID, "No wire calibration file at {}", path);
        return STATUS_ERROR_GENERIC;
    }

    int currentCam = -1;
    std::vector<cv::Point2f> buffer;
    auto commitBuffer = [&]()
    {
        if(currentCam >= 0 && currentCam < static_cast<int>(EXPECTED_CAMERA_COUNT))
        {
            if(buffer.size() == WIRE_POINTS_PER_CAMERA)
            {
                f_slots[currentCam].points = buffer;
                recomputeHomography(static_cast<uint32_t>(currentCam));
            }
            else
            {
                LOG_WARNING(DETECT_LOG_ID,
                            "Camera {} has {} points in file (expected {}), skipping",
                            currentCam, buffer.size(), WIRE_POINTS_PER_CAMERA);
            }
        }
        buffer.clear();
    };

    std::string line;
    while(std::getline(in, line))
    {
        if(line.empty() || line[0] == '#')
        {
            continue;
        }

        if(line.rfind("camera ", 0) == 0)
        {
            commitBuffer();
            currentCam = std::atoi(line.c_str() + 7);
            continue;
        }

        float x = 0, y = 0;
        if(std::sscanf(line.c_str(), "%f %f", &x, &y) == 2)
        {
            buffer.push_back({x, y});
        }
    }
    commitBuffer();
    ++f_generation;

    LOG_INFO(DETECT_LOG_ID, "Wire calibration loaded from {}", path);
    return STATUS_OK;
}


CameraTransforms captureCameraTransforms()
{
    std::lock_guard<std::mutex> lock(f_calibrationMutex);
    CameraTransforms transforms;
    for(uint32_t i = 0; i < transforms.size(); ++i)
    {
        transforms[i].calibrated = copyHomography(i, transforms[i].homography.data());
        if(f_models) transforms[i].automatic=(*f_models)[i];
        else if(f_legacy) transforms[i].points = f_slots[i].points;
    }
    return transforms;
}
