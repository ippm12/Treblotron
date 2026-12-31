/**
 * dart_detector.cpp
 *
 * Implementation of the shared dart-detection pipeline. See dart_detector.hpp
 * for the stage-by-stage overview.
 *
 * Everything here is backend-agnostic: models are loaded and executed through
 * InferenceBackend, so this file compiles and behaves identically whether the
 * forward passes land on TensorRT or on OpenCV DNN.
 */

#include "collection_state.hpp"
#include "hand_crop.hpp"
#include "temporal_pipeline.hpp"
#include "heatmap_peak.hpp"
#include "detect/dart_detector.hpp"
#include "detect/wire_calibration.hpp"
#include "blazepalm_anchors.hpp"

#include <opencv2/core.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <mutex>
#include <optional>


#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif


// ============================================================================
// Constants
// ============================================================================

namespace
{
    constexpr uint32_t INPUT_W = 720;
    constexpr uint32_t OUTPUT_W = 360;
    constexpr uint32_t OUTPUT_H = 360;
    constexpr uint32_t N_CAMS = EXPECTED_CAMERA_COUNT;
    constexpr float DART_MATCH_RADIUS_PX = 16.0f;
    constexpr float TEMPLATE_CENTER = 360.0f;
    constexpr float BOARD_RADIUS_PX = float(DartBoardGeometry::Template::DOUBLE_OUTER_PX);
    constexpr size_t HEATMAP_FLOATS = static_cast<size_t>(OUTPUT_H) * OUTPUT_W;

    // ----- BlazePalm (presence-only hand detector) -----
    //
    // Rotate cameras while idle. Before tracking a possible dart, check
    // the other views from this exposure for a hand as well.
    constexpr const char* PALM_ONNX_REL = "palm_detection/blazepalm.onnx";
    // FP32 cache path: the full BlazePalm overflows FP16 and produces NaN, so
    // the palm engine has to be built in FP32.
    constexpr const char* PALM_ENGINE_REL = "palm_detection/blazepalm_fp32.trt";

    // Canonical I/O names. tf2onnx and most community converters spit out
    // generic names ("input_1" / "Identity" / "Identity_1") that depend on
    // TFLite output ordering and shift between exports. We rewrite them to
    // these stable names with models/palm_detection/rename_io.py — run it once
    // after each fresh ONNX export. Loading asserts on mismatch so a forgotten
    // rename can never silent-fail.
    constexpr const char* PALM_INPUT_NAME = "input";
    constexpr const char* PALM_OUT_SCORES = "classificators";
    constexpr const char* PALM_OUT_BOXES  = "regressors";

    constexpr uint32_t PALM_INPUT_W   = 192;
    constexpr uint32_t PALM_INPUT_H   = 192;
    constexpr uint32_t PALM_INPUT_C   = 3;
    constexpr uint32_t PALM_N_ANCHORS = 2016;
    constexpr uint32_t PALM_BOX_DIM   = 18;

    constexpr size_t PALM_INPUT_FLOATS  = static_cast<size_t>(PALM_INPUT_C)
                                        * PALM_INPUT_H * PALM_INPUT_W;
    constexpr size_t PALM_SCORES_FLOATS = PALM_N_ANCHORS;
    constexpr size_t PALM_BOXES_FLOATS  = static_cast<size_t>(PALM_N_ANCHORS) * PALM_BOX_DIM;

    // Sigmoid threshold on the max anchor score. BlazePalm's nominal 0.5
    // default is calibrated for natural scenes — on a static dartboard it
    // produces enough single-anchor noise spikes to keep the system stuck in
    // Removing (false positives reset the clear streak). 0.7 filters those
    // without losing recall on real hands, which typically score 0.9+.
    constexpr float PALM_PRESENCE_THRESHOLD = 0.7f;

    // ----- MediaPipe hand-landmark detector (FP filter for BlazePalm) -----
    //
    // BlazePalm produces high-confidence false positives on dart shapes
    // sitting in the bullseye region — close enough in score to real hands
    // that no single threshold separates them. The landmark stage tries to fit
    // 21 hand keypoints to the palm-detected ROI and emits a `presence` score
    // that collapses to ~0 when no plausible hand skeleton fits. We run it
    // conditionally (only when palm already passes) and AND the two results.
    //
    // Empirical reference (verify_landmark_filter.py on a no-hand dartboard):
    // landmark presence = 0.030 vs ~0.95+ for a real hand.
    constexpr const char* LANDMARK_ONNX_REL   = "palm_detection/hand_landmark.onnx";
    constexpr const char* LANDMARK_ENGINE_REL = "palm_detection/hand_landmark_fp32.trt";

    constexpr const char* LANDMARK_INPUT_NAME     = "input";
    constexpr const char* LANDMARK_OUT_LANDMARKS  = "landmarks";
    constexpr const char* LANDMARK_OUT_PRESENCE   = "presence";
    constexpr const char* LANDMARK_OUT_HANDEDNESS = "handedness";
    constexpr const char* LANDMARK_OUT_WORLD      = "world_landmarks";

    constexpr uint32_t LANDMARK_INPUT_W = 224;
    constexpr uint32_t LANDMARK_INPUT_H = 224;
    constexpr uint32_t LANDMARK_INPUT_C = 3;

    constexpr size_t LANDMARK_INPUT_FLOATS      = static_cast<size_t>(LANDMARK_INPUT_C)
                                                * LANDMARK_INPUT_H * LANDMARK_INPUT_W;
    constexpr size_t LANDMARK_LANDMARKS_FLOATS  = 63;  // 21 keypoints x (x,y,z)
    constexpr size_t LANDMARK_PRESENCE_FLOATS   = 1;
    constexpr size_t LANDMARK_HANDEDNESS_FLOATS = 1;
    constexpr size_t LANDMARK_WORLD_FLOATS      = 63;

    constexpr float LANDMARK_PRESENCE_THRESHOLD = 0.5f;

    // BlazePalm regressor decoding constants. The 18-float per-anchor
    // regression layout — verified against MediaPipe's
    // tflite_tensors_to_detections_calculator + verify_landmark_filter.py:
    //   [0..1] : (dx, dy)  bbox center offset from anchor (input pixels)
    //   [2..3] : (w,  h)   bbox size                       (input pixels)
    //   [4..17]: 7 keypoints x (x, y) anchor-center-relative (input pixels)
    constexpr uint32_t PALM_KP_WRIST  = 0;  // wrist center
    constexpr uint32_t PALM_KP_MIDDLE = 2;  // middle-finger MCP


    /** Join a model directory and a relative model path. */
    std::string joinPath(const std::string& dir, const char* rel)
    {
        if(dir.empty()) return std::string(rel);
        if(dir.back() == '/' || dir.back() == '\\') return dir + rel;
        return dir + "/" + rel;
    }


    /** Pack an HWC-interleaved RGB8 Mat into an NHWC float32 [0, 1] buffer. */
    void packNhwcNormalized(const cv::Mat& src, float* dst, uint32_t w, uint32_t h)
    {
        constexpr float INV_255 = 1.0f / 255.0f;
        const uint32_t bytesPerRow = w * 3u;
        for(uint32_t r = 0; r < h; r++)
        {
            const uint8_t* s = src.ptr(r);
            float*         d = dst + static_cast<size_t>(r) * bytesPerRow;
            for(uint32_t b = 0; b < bytesPerRow; b++)
            {
                d[b] = static_cast<float>(s[b]) * INV_255;
            }
        }
    }
}


// ============================================================================
// pImpl
// ============================================================================

struct DartDetector::Impl
{
    DartDetectorConfig  config;
    InferenceBackendPtr backend;
    std::string         backendName;

    /**
     * The live thresholds, seeded from config.tuning at build().
     *
     * Held as atomics rather than read off `config` because the settings screen
     * writes them from the UI thread while the state machine below reads them
     * from an inference thread. They are independent scalars — nothing sizes a
     * buffer from them — so per-field atomics are the whole synchronisation
     * story; a lock would only serialise the hot loop against an edit that
     * happens once a month.
     */
    std::atomic<int> confirmFrames{DartTuning{}.confirmFrames};
    std::atomic<int> confirmHoldMs{DartTuning{}.confirmHoldMs};
    std::atomic<int> clearHoldMs  {DartTuning{}.clearHoldMs};
    std::atomic<int> handEnterMs  {DartTuning{}.handEnterMs};

    std::unique_ptr<TemporalPipeline> temporal;
    cv::Mat seedSample;
    int quietFrames = 0;
    std::array<double,100> loopTimes{};
    size_t loops = 0;
    std::string timing(std::chrono::steady_clock::time_point start)
    {
        const double ms=std::chrono::duration<double,std::milli>(std::chrono::steady_clock::now()-start).count();
        loopTimes[loops++ % loopTimes.size()]=ms;
        const auto n=std::min(loops,loopTimes.size());
        auto samples=loopTimes;
        std::sort(samples.begin(),samples.begin()+n);
        char line[160];
        std::snprintf(line,sizeof(line),"|%s   Detector loop   %.1f ms    p50 %.1f    p95 %.1f ms    n=%u",
            temporal->precision.c_str(), ms,
            (samples[(n-1)/2]+samples[n/2])*.5,samples[(95*n+99)/100-1],unsigned(n));
        return line;
    }

    std::unique_ptr<InferenceBackend::Model> palm;
    std::unique_ptr<InferenceBackend::Model> landmark;

    using Mode = DartCollectionState::Mode;
    using Hand = DartCollectionState::Hand;
    DartCollectionState collection;

    struct PolarDart
    {
        float angle;            // degrees
        float normalizedRadius; // >1 for a retained miss
        float templateX;        // 720-space x — kept so we can rasterize
        float templateY;        // 720-space y — the conditioning mask.
    };

    struct CandidateDart
    {
        PolarDart anchor;
        int       streak  = 0;
        bool      emitted = false;
        /** When this candidate first appeared, for the confirmHoldMs gate. */
        std::chrono::steady_clock::time_point firstSeen{};
    };

    std::vector<CandidateDart> candidates;

    // Preview points only. The pipeline owns accepted masks, tips and features.
    std::vector<PolarDart> confirmedDarts;

    // Wall-clock, not cycle counts: the cycle rate is a property of the backend
    // (~4 Hz on CPU, 30-55 Hz on a GPU), so counting cycles made the real
    // timing swing by 8x depending on what hardware happened to be serving.
    using Clock = std::chrono::steady_clock;

    // Round-robin palm state. A held dart can occlude the hand from one or two
    // cameras — keeping per-camera memory and OR-ing the slots makes the state
    // machine robust against that, which a "consecutive frames" rule over the
    // raw round-robin output would not be.
    uint32_t palmFrameCounter = 0;
    bool     palmRecent[EXPECTED_CAMERA_COUNT] = {false, false, false};

    // Diagnostics surfaced through DartDetectorResult::status. Watching these
    // live with hand/dart in and out of frame is how PALM_PRESENCE_THRESHOLD
    // and the heatmap decision threshold get checked.
    bool  lastHandPresent     = false;
    float lastPalmScore       = -1.0f;
    float lastHeatmapPeak     = -1.0f;
    float lastLandmarkPresence = -1.0f;
    float lastPeakLogit       = -1e30f;
    int   lastCandidateStreak = 0;
    float palmTop1 = 0.0f, palmTop2 = 0.0f, palmTop3 = 0.0f;

    // Per-camera scratch, recycled each cycle so we don't reallocate.
    cv::Mat soft[N_CAMS];
    cv::Mat palmResized;         // 192x192 RGB8
    cv::Mat landmarkCropRgb;     // 224x224 RGB8

    // Latest heatmap snapshot — written after each decode, read by the debug UI.
    mutable std::mutex heatmapMutex;
    std::vector<float> latestHeatmap;
    uint32_t           latestHeatmapW = 0;
    uint32_t           latestHeatmapH = 0;

    std::string formatStatus() const;
    std::optional<Hand> runPalmStage(const std::array<cv::Mat, N_CAMS>& rawFrames);
    bool updateCollection(Hand hand, std::optional<bool> occupied, Clock::time_point now, int holdMs,
                          DartDetectorResult& out);
    bool        decodePreview(Hand hand, DartHeatmapPeak peak);
    void        decodeAndTrack(Hand hand, DartHeatmapPeak peak, DartDetectorResult& out);
};


// ============================================================================
// Lifecycle
// ============================================================================

DartDetector::DartDetector() : m_impl(std::make_unique<Impl>()) {}

DartDetector::~DartDetector() { shutdown(); }


Status DartDetector::build(const DartDetectorConfig& config,
                           const InferenceBackend::ProgressFn& onProgress,
                           const std::atomic<bool>& abort)
{
    m_impl->config = config;
    applyTuning(config.tuning);

    auto report = [&](float pct, const std::string& phase)
    {
        if(onProgress) onProgress(pct, 0, phase);
    };

    m_impl->backend = createInferenceBackend();
    if(!m_impl->backend)
    {
        LOG_ERROR(DETECT_LOG_ID,
                  "DartDetector::build — no inference backend compiled in "
                  "(configure with -DTREBLOTRON_INFER_BACKEND=tensorrt|cpu)");
        return STATUS_ERROR_GENERIC;
    }

    if(IS_STATUS_NOT_OK(m_impl->backend->init()))
    {
        LOG_ERROR(DETECT_LOG_ID, "DartDetector: backend init failed");
        return STATUS_ERROR_GENERIC;
    }

    // Deliberately no backend name here: a backend cannot know whether it got
    // the accelerator it asked for until init() has probed and every model has
    // loaded. Naming it earlier printed "CPU" for a run that ended up on the
    // GPU. The single authoritative report is the "ready on {}" line below.
    LOG_INFO(DETECT_LOG_ID, "DartDetector: loading models from {}", config.modelDir);

    // Forward the backend's own load progress into our phase window so a long
    // TensorRT compile still moves the bar and ticks the iteration counter.
    auto sub = [&](float lo, float hi, const char* phase) -> InferenceBackend::ProgressFn
    {
        return [onProgress, lo, hi, phase](float p, uint64_t iter, const std::string& detail)
        {
            if(!onProgress) return;
            onProgress(lo + (hi - lo) * std::clamp(p, 0.0f, 1.0f), iter,
                       detail.empty() ? std::string(phase) : detail);
        };
    };

#if defined(TREBLOTRON_INFER_TENSORRT)
    constexpr bool useInt8 = true;
#elif defined(TREBLOTRON_INFER_DIRECTML)
    const char* precision = std::getenv("TREBLOTRON_PRECISION");
    const bool useInt8 = precision && std::strcmp(precision, "int8") == 0;
#else
    constexpr bool useInt8 = false;
#endif
    auto pipeline = std::make_unique<TemporalPipeline>();
    if(!pipeline->load(*m_impl->backend, joinPath(config.modelDir, "temporal_v1"),
                       useInt8, onProgress, abort)) return STATUS_ERROR_GENERIC;
    LOG_INFO(DETECT_LOG_ID, "Dart segmenter and locator {}", pipeline->precision);
    m_impl->temporal = std::move(pipeline);

    if(config.enableHandFilter)
    {
        // ---- BlazePalm --------------------------------------------------
        // NHWC input: the ONNX is [1, 192, 192, 3] — channels last, NOT the
        // NCHW convention the dart model uses. The graph's first op is a
        // Transpose to NCHW for the internal convs; feeding planar CHW mangles
        // the data and the network produces moderate-confidence noise
        // everywhere.
        report(0.62f, "Loading palm detector");
        {
            InferenceBackend::ModelSpec spec;
            spec.onnxPath  = joinPath(config.modelDir, PALM_ONNX_REL);
            spec.cachePath = joinPath(config.modelDir, PALM_ENGINE_REL);
            // Keep the FP32 ONNX — the full BlazePalm's deeper activation chain
            // overflows FP16 and produces NaN scores.
            spec.inputs  = {{PALM_INPUT_NAME, {1, static_cast<int>(PALM_INPUT_H),
                                               static_cast<int>(PALM_INPUT_W),
                                               static_cast<int>(PALM_INPUT_C)}}};
            spec.outputs = {{PALM_OUT_SCORES, {1, static_cast<int>(PALM_N_ANCHORS), 1}},
                            {PALM_OUT_BOXES,  {1, static_cast<int>(PALM_N_ANCHORS),
                                               static_cast<int>(PALM_BOX_DIM)}}};

            m_impl->palm = m_impl->backend->load(spec, sub(0.62f, 0.88f, "Building palm detector"), abort);
            if(!m_impl->palm) return STATUS_ERROR_GENERIC;
        }
        if(abort.load(std::memory_order_acquire)) return STATUS_ERROR_GENERIC;

        // ---- Hand landmark ----------------------------------------------
        report(0.90f, "Loading hand-landmark detector");
        {
            InferenceBackend::ModelSpec spec;
            spec.onnxPath  = joinPath(config.modelDir, LANDMARK_ONNX_REL);
            spec.cachePath = joinPath(config.modelDir, LANDMARK_ENGINE_REL);
            // FP32 to match the palm engine's caution. The net is small so the
            // cost over FP16 is negligible next to the U-Net pipeline.
            spec.inputs  = {{LANDMARK_INPUT_NAME, {1, static_cast<int>(LANDMARK_INPUT_H),
                                                   static_cast<int>(LANDMARK_INPUT_W),
                                                   static_cast<int>(LANDMARK_INPUT_C)}}};
            spec.outputs = {{LANDMARK_OUT_LANDMARKS,  {1, static_cast<int>(LANDMARK_LANDMARKS_FLOATS)}},
                            {LANDMARK_OUT_PRESENCE,   {1, 1}},
                            {LANDMARK_OUT_HANDEDNESS, {1, 1}},
                            {LANDMARK_OUT_WORLD,      {1, static_cast<int>(LANDMARK_WORLD_FLOATS)}}};

            m_impl->landmark = m_impl->backend->load(spec, sub(0.90f, 0.99f, "Building hand-landmark detector"), abort);
            if(!m_impl->landmark) return STATUS_ERROR_GENERIC;
        }
    }
    else
    {
        LOG_INFO(DETECT_LOG_ID, "DartDetector: hand filter disabled — "
                                "palm/landmark stages will not run");
    }

    if(abort.load(std::memory_order_acquire)) return STATUS_ERROR_GENERIC;

    // Read the name only now: a backend that tried for an accelerator and had
    // to fall back reports that through name(), and it can only know once every
    // model has been loaded.
    m_impl->backendName = m_impl->backend->name();

    report(1.0f, "Ready");
    LOG_INFO(DETECT_LOG_ID, "DartDetector ready on {}", m_impl->backendName);
    return STATUS_OK;
}


std::string DartDetector::backendName() const
{
    return m_impl->backendName;
}


void DartDetector::shutdown()
{
    if(!m_impl) return;
    m_impl->temporal.reset();
    m_impl->landmark.reset();
    m_impl->palm.reset();
    if(m_impl->backend)
    {
        m_impl->backend->shutdown();
        m_impl->backend.reset();
    }
}


void DartDetector::applyTuning(const DartTuning& tuning)
{
    // Clamped here as well as at every caller: this is the last gate before the
    // values reach the state machine, and it is reached from a config file, a
    // settings screen, a command line and a network peer.
    DartTuning t = tuning;
    clampDartTuning(t);

    m_impl->confirmFrames.store(t.confirmFrames, std::memory_order_relaxed);
    m_impl->confirmHoldMs.store(t.confirmHoldMs, std::memory_order_relaxed);
    m_impl->clearHoldMs  .store(t.clearHoldMs,   std::memory_order_relaxed);
    m_impl->handEnterMs  .store(t.handEnterMs,   std::memory_order_relaxed);
}


void DartDetector::reset()
{
    m_impl->candidates.clear();
    m_impl->confirmedDarts.clear();
    m_impl->collection = {};
    m_impl->loops = 0;
    m_impl->quietFrames = 0;
    m_impl->seedSample.release();
    for(auto& mask:m_impl->soft) mask.release();
    if(m_impl->temporal) m_impl->temporal->reset();
    {
        std::lock_guard lock(m_impl->heatmapMutex);
        m_impl->latestHeatmap.clear();
    }
    for(uint32_t i = 0; i < N_CAMS; i++) m_impl->palmRecent[i] = false;
}


void DartDetector::recordMiss()
{
    m_impl->collection.recordMiss();
    m_impl->candidates.clear();
    m_impl->lastCandidateStreak = 0;
}

void DartDetector::setCollectionOnly(bool enabled)
{
    m_impl->collection.collectionOnly = enabled;
}

bool DartDetector::observePickup(const std::array<cv::Mat, EXPECTED_CAMERA_COUNT>& rawFrames)
{
    auto hand = m_impl->runPalmStage(rawFrames);
    if(!hand)
    {
        m_impl->collection.interruptObservation();
        return false;
    }
    return m_impl->collection.update(*hand, false, DartCollectionState::Clock::now(),
        m_impl->handEnterMs.load(), m_impl->clearHoldMs.load(), m_impl->confirmFrames.load())
        == DartCollectionState::Action::FinishedRemoving;
}

void DartDetector::interruptStream()
{
    m_impl->collection.interruptObservation();
    m_impl->candidates.clear();
    m_impl->quietFrames=0;
    m_impl->loops=0;
    for(auto& seen:m_impl->palmRecent) seen=false;
}


bool DartDetector::isBoardClear() const
{
    return m_impl->collection.boardClear;
}

bool DartDetector::latestHeatmap(std::vector<float>& out,
                                 uint32_t& width, uint32_t& height) const
{
    std::lock_guard<std::mutex> lock(m_impl->heatmapMutex);
    if(m_impl->latestHeatmap.empty()) return false;
    out    = m_impl->latestHeatmap;
    width  = m_impl->latestHeatmapW;
    height = m_impl->latestHeatmapH;
    return true;
}


bool DartDetector::makePreview(const std::array<cv::Mat, EXPECTED_CAMERA_COUNT>& rawFrames,
                               uint32_t sequence, uint8_t firstCamera, DartPreview& out) const
{
    using P = DartPreview;
    for(unsigned offset = 0; offset < rawFrames.size(); ++offset)
    {
        const unsigned cam = (firstCamera + offset) % rawFrames.size();
        if(rawFrames[cam].empty()) continue;
        cv::Mat aligned;
        if(!warpCameraFrame(cam, rawFrames[cam], aligned)) continue;
        out.sequence = sequence;
        out.camera = static_cast<uint8_t>(cam);
        const cv::Size cameraSize(P::cameraWidth, P::cameraHeight);
        const cv::Size boardSize(P::boardSize, P::boardSize);
        cv::Mat image, mask, smallBoard;
        cv::resize(rawFrames[cam], image, cameraSize, 0, 0, cv::INTER_AREA);
        out.rgb.assign(image.data, image.data + P::cameraPixels * 3);
        out.maskBits.assign(P::cameraPixels/8, 0);
        if(!m_impl->soft[cam].empty())
        {
            cv::Mat prob;
            cv::resize(m_impl->soft[cam],prob,cameraSize,0,0,cv::INTER_LINEAR);
            cv::compare(prob,.5,mask,cv::CMP_GE);
            for(int i=0; i<P::cameraPixels; ++i)
                if(mask.data[i]) out.maskBits[i/8] |= 1u << (i%8);
        }
        cv::resize(aligned, smallBoard, boardSize, 0, 0, cv::INTER_AREA);
        out.boardGray.resize(P::boardPixels);
        cv::Mat gray(boardSize, CV_8UC1, out.boardGray.data());
        cv::cvtColor(smallBoard, gray, cv::COLOR_RGB2GRAY);
        std::vector<float> heat;
        uint32_t w, h;
        out.heat.assign(P::boardPixels,0);
        if(latestHeatmap(heat, w, h))
        {
            cv::Mat resized;
            cv::resize(cv::Mat(h,w,CV_32F,heat.data()), resized, boardSize);
            cv::Mat bytes(boardSize,CV_8UC1,out.heat.data());
            resized.convertTo(bytes, CV_8U, 255);
        }
        out.tips.clear();
        for(const auto& d : m_impl->confirmedDarts)
        {
            if(out.tips.size() >= 512) break;
            out.tips.push_back(std::clamp(cvRound(d.templateX * P::boardSize / INPUT_W),0,P::boardSize-1));
            out.tips.push_back(std::clamp(cvRound(d.templateY * P::boardSize / INPUT_W),0,P::boardSize-1));
        }
        return true;
    }
    return false;
}

// ============================================================================
// Inference
// ============================================================================

bool DartDetector::run(const std::array<cv::Mat, EXPECTED_CAMERA_COUNT>& rawFrames,
                       DartDetectorResult& out)
{
    const auto started=Impl::Clock::now();
    out.newDarts.clear();
    out.status.clear();
    out.collected = false;
    auto unavailable = [&]() {
        m_impl->collection.interruptObservation();
        m_impl->candidates.clear();
        m_impl->quietFrames=0;
        m_impl->lastCandidateStreak = 0;
        out.boardClear = isBoardClear();
        return false;
    };

    auto* t=m_impl->temporal.get();
    if(!t) return unavailable();
    if(t->changed()) reset();
    for(unsigned c=0;c<N_CAMS;++c)
        if(rawFrames[c].empty() || !isCameraCalibrated(c))
        {
            m_impl->quietFrames=0;
            return unavailable();
        }
    if(!t->seeded)
    {
        // Wait for a quiet pass over all three palm views. The operator
        // must start/reset with a clear board. No stale dart may be scored
        // before a reference has been captured.
        const auto hand=m_impl->runPalmStage(rawFrames);
        if(!hand) return unavailable();
        cv::Mat sample(3*36,64,CV_8UC3);
        for(int c=0;c<3;++c)
            cv::resize(rawFrames[c],sample.rowRange(c*36,c*36+36),{64,36},0,0,cv::INTER_AREA);
        if(*hand!=Impl::Hand::Absent) m_impl->quietFrames=0;
        else if(m_impl->seedSample.empty() ||
                cv::norm(sample,m_impl->seedSample,cv::NORM_L1)>sample.total()*3*4)
            m_impl->quietFrames=1;
        else ++m_impl->quietFrames;
        m_impl->seedSample=sample;
        out.boardClear=false;
        out.status="Waiting for a stable empty board";
        if(m_impl->quietFrames >= (m_impl->config.enableHandFilter ? 3 : 1))
        {
            if(!t->encode(rawFrames) || !t->seed()) return unavailable();
            out.boardClear=true;
            out.status="Empty reference saved";
        }
        return true;
    }
    std::optional<Impl::Hand> hand;
    if(m_impl->collection.full() || m_impl->collection.handWasPresent ||
       m_impl->collection.mode == Impl::Mode::Removing)
    {
        hand=m_impl->runPalmStage(rawFrames);
        if(!hand || t->changed()) return unavailable();
        // Use one clock and tuning snapshot. A timer expiring mid-frame must
        // never allow a hand-only sample to confirm an empty board.
        const auto now=Impl::Clock::now();
        const auto holdMs=m_impl->clearHoldMs.load(std::memory_order_relaxed);
        const bool removing=m_impl->collection.mode==Impl::Mode::Removing;
        if(removing || !m_impl->collection.needsDartInference(*hand,now,holdMs))
        {
            // While waiting, use only the hand stages. At the end of the
            // quiet interval, rule out a returning hand in the other views.
            bool checkBoard=removing && m_impl->collection.needsDartInference(*hand,now,holdMs);
            if(checkBoard && m_impl->config.enableHandFilter)
            {
                for(unsigned c=1; c<N_CAMS && *hand==Impl::Hand::Absent; ++c)
                {
                    hand=m_impl->runPalmStage(rawFrames);
                    if(!hand) return unavailable();
                }
                checkBoard=*hand==Impl::Hand::Absent;
            }
            std::optional<bool> occupied;
            if(checkBoard)
            {
                // removing() restored the empty board and cleared all history.
                // Ask the locator only about presence. Never pass this result
                // to streak tracking, scoring or the accepted-dart cache.
                if(!t->encode(rawFrames,true) || !t->segment(m_impl->soft) ||
                   !t->locate(m_impl->soft) || !t->locator->wait() || t->changed())
                    return unavailable();
                const auto peak=findDartHeatmapPeak(t->locator->output(1),HEATMAP_FLOATS);
                if(!peak.valid() || !std::isfinite(t->locator->output(0)[0]))
                    return unavailable();
                occupied=m_impl->decodePreview(*hand,peak);
            }
            else if(!removing || *hand!=Impl::Hand::Absent)
            {
                // Keep the last positive check visible between retries.
                for(auto& mask : m_impl->soft) mask.setTo(0);
                std::lock_guard lock(m_impl->heatmapMutex);
                std::fill(m_impl->latestHeatmap.begin(),m_impl->latestHeatmap.end(),0.f);
                m_impl->lastPeakLogit=-1e30f;
                m_impl->lastHeatmapPeak=-1.f;
            }
            m_impl->updateCollection(*hand,occupied,now,holdMs,out);
            if(!t->seeded) return unavailable();
            out.boardClear=isBoardClear();
            // Keep the cheap pickup samples out of the detector timing window.
            const double ms=std::chrono::duration<double,std::milli>(Impl::Clock::now()-started).count();
            char timing[64];
            std::snprintf(timing,sizeof(timing),"|%s   %.1f ms",
                          checkBoard ? "Board check" : "Hand only",ms);
            out.status=m_impl->formatStatus()+timing;
            return true;
        }
    }
    if(!t->encode(rawFrames) || !t->segment(m_impl->soft) || !t->locate(m_impl->soft)) return unavailable();
    if(!hand) hand=m_impl->runPalmStage(rawFrames);
    if(!t->locator->wait() || !hand || t->changed()) return unavailable();
    const auto peak=findDartHeatmapPeak(t->locator->output(1),HEATMAP_FLOATS);
    if(!peak.valid() || !std::isfinite(t->locator->output(0)[0])) return unavailable();
    // At 100 ms per cycle, checking only one camera per frame could miss
    // a reach for almost the entire confirmation hold.
    if(m_impl->config.enableHandFilter && dartEventPresent(t->locator->output(0)[0])
       && m_impl->collection.mode==Impl::Mode::Detecting)
    {
        for(unsigned c=1; c<N_CAMS && *hand==Impl::Hand::Absent; ++c)
        {
            hand=m_impl->runPalmStage(rawFrames);
            if(!hand) return unavailable();
        }
    }
    m_impl->decodeAndTrack(*hand,peak,out);
    if(!t->seeded) return unavailable();
    out.boardClear=isBoardClear();
    out.status=m_impl->formatStatus()+m_impl->timing(started);
    return true;
}


// ----------------------------------------------------------------------------
// Hand presence: BlazePalm round-robin + landmark false-positive filter
// ----------------------------------------------------------------------------

std::optional<DartDetector::Impl::Hand> DartDetector::Impl::runPalmStage(const std::array<cv::Mat, N_CAMS>& rawFrames)
{
    if(!config.enableHandFilter || !palm)
    {
        lastHandPresent = false;
        return Hand::Absent;
    }

    // One camera per call. We use the *raw* (unwarped) frame — the
    // perspective warp used for dart detection flattens the board plane and
    // shears anything in front of it, which makes hands unrecognizable to a
    // palm detector trained on natural photos.
    const uint32_t palmCam = palmFrameCounter++ % N_CAMS;
    bool palmDetectedThisCycle = false;

    if(!rawFrames[palmCam].empty())
    {
        cv::resize(rawFrames[palmCam], palmResized,
                   cv::Size(static_cast<int>(PALM_INPUT_W), static_cast<int>(PALM_INPUT_H)),
                   0, 0, cv::INTER_LINEAR);

        // Value range is [0, 1] for *full* BlazePalm. The lite model wanted
        // [-1, 1] but the full export's training contract differs — feeding
        // [-1, 1] produced saturated logits (sigmoid ~= 1.0) on every frame
        // regardless of image content. Verified by running the ONNX in
        // onnxruntime with both ranges on real captures.
        packNhwcNormalized(palmResized, palm->input(0), PALM_INPUT_W, PALM_INPUT_H);

        if(palm->run())
        {
            const float* scores = palm->output(0);
            const float* boxes  = palm->output(1);

            // Track the top-3 logits so we can tell saturation cases apart in
            // the diagnostic badge. A real hand fires a cluster of high
            // anchors; an isolated false positive is one big logit with the
            // rest near -inf.
            float t1 = -1e30f, t2 = -1e30f, t3 = -1e30f;
            uint32_t topIdx = 0;
            for(uint32_t i = 0; i < PALM_SCORES_FLOATS; i++)
            {
                const float v = scores[i];
                if(!std::isfinite(v)) return std::nullopt;
                if(v > t1)      { t3 = t2; t2 = t1; t1 = v; topIdx = i; }
                else if(v > t2) { t3 = t2; t2 = v; }
                else if(v > t3) { t3 = v; }
            }
            palmTop1 = t1; palmTop2 = t2; palmTop3 = t3;

            const float bestProb = 1.0f / (1.0f + std::exp(-t1));
            lastPalmScore = bestProb;
            const bool palmStagePass = (bestProb >= PALM_PRESENCE_THRESHOLD);

            // ----- Stage 2: hand-landmark FP filter -----
            // Only run when palm already passed — saves the entire landmark
            // cost in the common "no hand in view" case. The result ANDs with
            // the palm result, so a real hand requires both a palm spike AND a
            // plausible 21-keypoint skeleton fit.
            bool  landmarkStagePass = false;
            float landmarkPresence  = -1.0f;
            if(palmStagePass && landmark)
            {
                // Decode the winning anchor's 18 regressor floats. Values are
                // in 192-pixel input space, anchor-center-relative for centers
                // and keypoints, absolute pixels for box w/h.
                const float* reg = boxes + static_cast<size_t>(topIdx) * PALM_BOX_DIM;
                const float  acx = kBlazePalmAnchorsCxCy[2 * topIdx + 0];
                const float  acy = kBlazePalmAnchorsCxCy[2 * topIdx + 1];

                const float bw = reg[2];
                const float bh = reg[3];

                const float kp0x = reg[4 + 2 * PALM_KP_WRIST  + 0] + acx;
                const float kp0y = reg[4 + 2 * PALM_KP_WRIST  + 1] + acy;
                const float kp2x = reg[4 + 2 * PALM_KP_MIDDLE + 0] + acx;
                const float kp2y = reg[4 + 2 * PALM_KP_MIDDLE + 1] + acy;
                const float bcx  = reg[0] + acx;
                const float bcy  = reg[1] + acy;

                // Map 192-space coords to raw-frame pixels.
                const int   rawW = rawFrames[palmCam].cols;
                const int   rawH = rawFrames[palmCam].rows;
                const float sx = static_cast<float>(rawW) / static_cast<float>(PALM_INPUT_W);
                const float sy = static_cast<float>(rawH) / static_cast<float>(PALM_INPUT_H);

                const float cxR  = bcx  * sx;
                const float cyR  = bcy  * sy;
                const float wR   = bw   * sx;
                const float hR   = bh   * sy;
                const float k0xR = kp0x * sx;
                const float k0yR = kp0y * sy;
                const float k2xR = kp2x * sx;
                const float k2yR = kp2y * sy;

                const float longSide = std::max(wR, hR);
                if(longSide > 1.0f)
                {
                    const auto M = handCropTransform({cxR,cyR}, {k0xR,k0yR}, {k2xR,k2yR},
                                                     longSide, LANDMARK_INPUT_W);
                    cv::warpAffine(rawFrames[palmCam], landmarkCropRgb, M,
                                   cv::Size(static_cast<int>(LANDMARK_INPUT_W),
                                            static_cast<int>(LANDMARK_INPUT_H)),
                                   cv::INTER_LINEAR, cv::BORDER_CONSTANT,
                                   cv::Scalar(0, 0, 0));

                    packNhwcNormalized(landmarkCropRgb, landmark->input(0),
                                       LANDMARK_INPUT_W, LANDMARK_INPUT_H);

                    if(landmark->run())
                    {
                        // The model applies sigmoid internally, so the output
                        // is already in [0, 1] — no transform.
                        landmarkPresence  = landmark->output(1)[0];
                        if(!std::isfinite(landmarkPresence)) return std::nullopt;
                        landmarkStagePass = (landmarkPresence >= LANDMARK_PRESENCE_THRESHOLD);
                    }
                    else
                    {
                        LOG_WARNING(DETECT_LOG_ID, "landmark inference failed");
                        return std::nullopt;
                    }
                }
            }
            lastLandmarkPresence = landmarkPresence;

            // Final gate: both stages must pass.
            palmDetectedThisCycle = palmStagePass && landmarkStagePass;
        }
        else
        {
            LOG_WARNING(DETECT_LOG_ID, "palm inference failed");
            return std::nullopt;
        }
    }

    palmRecent[palmCam] = palmDetectedThisCycle;
    bool handPresent = false;
    for(uint32_t i = 0; i < N_CAMS; i++)
    {
        if(palmRecent[i]) { handPresent = true; break; }
    }
    lastHandPresent = handPresent;
    if(palmDetectedThisCycle) return Hand::Observed;
    return handPresent ? Hand::Cached : Hand::Absent;
}


// ----------------------------------------------------------------------------
// Output decode + streak tracking
// ----------------------------------------------------------------------------

bool DartDetector::Impl::updateCollection(Hand hand, std::optional<bool> occupied, Clock::time_point now, int holdMs,
                                         DartDetectorResult& out)
{
    const auto action = collection.update(hand, occupied, now,
        handEnterMs.load(std::memory_order_relaxed), holdMs);
    if(action != DartCollectionState::Action::TrackDarts)
    {
        candidates.clear();
        lastCandidateStreak = 0;
        if(action == DartCollectionState::Action::StartedRemoving)
        {
            const auto handMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - collection.handSince).count();
            LOG_INFO(DETECT_LOG_ID,
                     "Detecting -> Removing (hand for {} ms, palm={:.2f}, "
                     "landmark={:.2f}, dropping {} confirmed dart(s))",
                     handMs, lastPalmScore, lastLandmarkPresence, confirmedDarts.size());
            // Compare with the empty board so any remaining dart is visible.
            confirmedDarts.clear();
            temporal->removing();
        }
        else if(action == DartCollectionState::Action::FinishedRemoving)
        {
            if(!temporal->seed()) { temporal->reset(); return false; }
            out.collected = true;
            const auto quietMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - *collection.quietSince).count();
            LOG_INFO(DETECT_LOG_ID, "Removing -> Detecting (quiet for {} ms)", quietMs);
        }
        return false;
    }
    return true;
}

bool DartDetector::Impl::decodePreview(Hand hand, DartHeatmapPeak peak)
{
    const float* heatmapLogits = temporal->locator->output(1);
    const float bestLogit = peak.logit;

    // Keep the camera visible without painting a hand as a proposed dart.
    const bool suppressPreview = hand != Hand::Absent;
    if(suppressPreview)
        for(auto& mask : soft) mask.setTo(0);
    {
        std::vector<float> sigmoided(HEATMAP_FLOATS);
        if(!suppressPreview)
        {
            for(size_t i = 0; i < HEATMAP_FLOATS; i++)
                sigmoided[i] = 1.0f / (1.0f + std::exp(-heatmapLogits[i]));
            temporal->unpad(sigmoided);
        }
        std::lock_guard<std::mutex> lock(heatmapMutex);
        latestHeatmap  = std::move(sigmoided);
        latestHeatmapW = OUTPUT_W;
        latestHeatmapH = OUTPUT_H;
    }

    // The temporal locator exposes its learned existence logit separately.
    const float eventLogit=temporal->locator->output(0)[0];
    const float bestProb = 1.0f / (1.0f + std::exp(-eventLogit));
    lastHeatmapPeak = bestProb;
    lastPeakLogit = bestLogit;
    return dartEventPresent(eventLogit);
}

void DartDetector::Impl::decodeAndTrack(Hand hand, DartHeatmapPeak peak, DartDetectorResult& out)
{
    const bool hasDetection = decodePreview(hand,peak);

    const auto now = Clock::now();
    if(!updateCollection(hand,hasDetection,now,clearHoldMs.load(std::memory_order_relaxed),out)) return;

    // ----- Convert heatmap-cell coords → polar (angle, normRadius) -----
    PolarDart detected{};
    bool      produced = false;
    if(hasDetection)
    {
        const auto point = temporal->refine(peak);
        const float tx=point.x, ty=point.y;
        const float dx = tx - TEMPLATE_CENTER;
        const float dy = ty - TEMPLATE_CENTER;
        const float dist  = std::sqrt(dx * dx + dy * dy);
        const float normR = dist / BOARD_RADIUS_PX;

        // The temporal event head covers the full padded field, including
        // retained misses. Dropping an accepted miss also corrupts later history.
        detected.angle            = static_cast<float>(std::atan2(dy, dx) * 180.0 / M_PI);
        detected.normalizedRadius = normR;
        detected.templateX        = tx;
        detected.templateY        = ty;
        produced = true;
    }

    // ----- Streak tracker — one detection per cycle simplifies matching -----
    const float matchR2 = DART_MATCH_RADIUS_PX * DART_MATCH_RADIUS_PX;
    auto distSqTemplate = [](const PolarDart& a, const PolarDart& b) -> float
    {
        const float ddx = a.templateX - b.templateX;
        const float ddy = a.templateY - b.templateY;
        return ddx * ddx + ddy * ddy;
    };

    bool      emittedThisCycle = false;
    PolarDart emitted{};

    if(produced)
    {
        int   bestCand = -1;
        float bestD2   = matchR2;
        for(size_t i = 0; i < candidates.size(); i++)
        {
            const float d2 = distSqTemplate(detected, candidates[i].anchor);
            if(d2 < bestD2)
            {
                bestD2   = d2;
                bestCand = static_cast<int>(i);
            }
        }

        if(bestCand >= 0)
        {
            // Keep the first position fixed. Otherwise a moving hand could
            // cross the board in small steps and still satisfy the hold.
            candidates[bestCand].streak++;

            // Both gates: enough independent samples, and long enough in one
            // place that it cannot still be in the air.
            const auto heldMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - candidates[bestCand].firstSeen).count();
            if(candidates[bestCand].streak >= confirmFrames.load(std::memory_order_relaxed)
            && heldMs >= confirmHoldMs.load(std::memory_order_relaxed)
            && !candidates[bestCand].emitted)
            {
                candidates[bestCand].emitted = true;
                emitted = detected;
                emittedThisCycle = true;
            }
        }
        else
        {
            CandidateDart cd;
            cd.anchor    = detected;
            cd.streak    = 1;
            cd.emitted   = false;
            cd.firstSeen = now;
            if(confirmFrames.load()==1 && confirmHoldMs.load()==0)
            {
                cd.emitted=true;
                emitted=detected;
                emittedThisCycle=true;
            }
            candidates.push_back(cd);
        }
    }

    // Drop candidates that didn't get a hit this cycle (either because the
    // detection was elsewhere, or because there was no detection at all).
    // With one detection per cycle, any candidate not matched above is gone.
    for(int i = static_cast<int>(candidates.size()) - 1; i >= 0; i--)
    {
        const bool matched = produced
                          && distSqTemplate(candidates[static_cast<size_t>(i)].anchor, detected) < matchR2;
        if(!matched) candidates.erase(candidates.begin() + i);
    }

    if(emittedThisCycle)
    {
        if(!temporal->accept(emitted.templateX,emitted.templateY,soft))
        {
            temporal->reset();
            confirmedDarts.clear();
            collection={};
            candidates.clear();
            return;
        }
        // A subsequent dart may occupy exactly the same position.
        candidates.clear();
        confirmedDarts.push_back(emitted);
        collection.confirmDart();
        out.newDarts.push_back({emitted.angle, emitted.normalizedRadius});
    }

    // Surface the largest candidate streak so the debug badge can show whether
    // we're accumulating frames toward a confirmation. If the heatmap is hot
    // but this stays stuck below confirmFrames, we know the streak isn't
    // completing (position wobble, transient gate failures) rather than the
    // gates being unreachable.
    int maxStreak = 0;
    for(const auto& cand : candidates)
    {
        if(cand.streak > maxStreak) maxStreak = cand.streak;
    }
    lastCandidateStreak = maxStreak;
}


// ----------------------------------------------------------------------------
// Diagnostic status string
// ----------------------------------------------------------------------------

std::string DartDetector::Impl::formatStatus() const
{
    auto fmt2 = [](float v) -> std::string {
        if(v < 0.0f) return "?";
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.2f", v);
        return std::string(buf);
    };
    auto fmtLogit = [](float v) -> std::string {
        if(v <= -1e29f) return "?";
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%.1f", v);
        return std::string(buf);
    };
    auto fmtPeak = [](float v) -> std::string {
        if(v <= -1e29f) return "?";
        char buf[16];
        std::snprintf(buf, sizeof(buf), "%+.2f", v);
        return std::string(buf);
    };

    // Always-on tail showing live max-anchor palm sigmoid + best heatmap
    // sigmoid, plus top-3 raw palm logits. Watch these with hand/dart in and
    // out of frame to inspect the palm and heatmap thresholds
    // empirically — there should be a clear gap between the hand-out value and
    // the hand-in value. The top-3 logits help distinguish single-anchor noise
    // spikes (one big, rest tiny/negative) from a model that's confidently
    // producing nonsense (top-3 all saturated).
    const std::string scores
        = "  palm="  + fmt2(lastPalmScore)
        + " hm="     + fmt2(lastHeatmapPeak)
        + " peak="   + fmtPeak(lastPeakLogit)
        + " streak=" + std::to_string(lastCandidateStreak)
        + "/"        + std::to_string(confirmFrames.load(std::memory_order_relaxed))
        + " logits=" + fmtLogit(palmTop1)
        + "/"        + fmtLogit(palmTop2)
        + "/"        + fmtLogit(palmTop3);

    if(collection.mode == Mode::Removing)
    {
        if(lastHandPresent) return "Removing (hand present)" + scores;
        // Countdown in seconds — a cycle count meant nothing once the rate
        // stopped being fixed, and this is the number a player is waiting on.
        const auto now=Clock::now();
        const auto deadline=collection.retryAt.value_or(collection.quietSince.value_or(now) +
            std::chrono::milliseconds(clearHoldMs.load(std::memory_order_relaxed)));
        const long remaining=static_cast<long>(
            std::chrono::duration_cast<std::chrono::milliseconds>(deadline-now).count());
        char buf[32];
        std::snprintf(buf, sizeof(buf), "%.1fs", std::max(0L, remaining) / 1000.0);
        if(collection.retryAt)
            return std::string("Dart remaining (recheck in ") + buf + ")   Last locator probability " +
                fmt2(lastHeatmapPeak) + "   R: reset on empty";
        return std::string("Removing (check in ") + buf + ")" + scores;
    }

    if(collection.handWasPresent)
    {
        const auto handMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            Clock::now() - collection.handSince).count();
        return "Detecting (hand " + std::to_string(handMs) + "/"
             + std::to_string(handEnterMs.load(std::memory_order_relaxed)) + " ms)" + scores;
    }
    if(collection.full()) return "Waiting for pickup (3/3)" + scores;
    return "Detecting" + scores;
}
