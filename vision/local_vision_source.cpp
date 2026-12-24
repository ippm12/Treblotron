/**
 * local_vision_source.cpp
 *
 * Camera plumbing and threading around DartDetector. Everything that used to
 * make this file 2000+ lines — engine building, preprocessing, decode, the
 * Detecting/Removing state machine — now lives in detect/, shared with the
 * inference server.
 */

#include "local_vision_source.hpp"
#include "detect/inference_capture.hpp"
#include "detect/wire_calibration.hpp"
#include "vision/vision_settings.hpp"
#include "vision/training_capture.hpp"

#include <opencv2/core.hpp>

#include <chrono>
#include <exception>


namespace
{
    /** Idle backoff when no camera has a usable frame yet. */
    constexpr int IDLE_SLEEP_MS = 50;
}


LocalVisionSource::LocalVisionSource() = default;


LocalVisionSource::~LocalVisionSource()
{
    // shutdown() is idempotent; call it here too so a source destroyed without
    // an explicit shutdown doesn't leave threads running into teardown.
    shutdown();
}


Status LocalVisionSource::init()
{
    try
    {
        // Start the camera system up front — it takes a moment too, and doing
        // it on the main thread keeps the threading model simple. The heavy
        // model load happens on a background thread below so the UI stays
        // interactive.
        initializeCameraSystem();

        {
            std::lock_guard<std::mutex> lock(m_buildStatusMutex);
            m_buildStatus = "Preparing";
        }
        m_buildProgress.store(0.0f, std::memory_order_release);
        m_buildState.store(BuildState::Building, std::memory_order_release);
        m_buildThread = std::thread(&LocalVisionSource::buildThreadMain, this);

        // The inference thread is spawned inside buildThreadMain() once the
        // detector is ready. init() returns immediately so the main render
        // loop can draw a loading screen.
        return STATUS_OK;
    }
    catch(const std::exception& e)
    {
        LOG_ERROR(VISION_LOG_ID, "LocalVisionSource::init threw: {}", e.what());
        m_buildState.store(BuildState::Failed, std::memory_order_release);
        return STATUS_ERROR_GENERIC;
    }
    catch(...)
    {
        LOG_ERROR(VISION_LOG_ID, "LocalVisionSource::init threw unknown exception");
        m_buildState.store(BuildState::Failed, std::memory_order_release);
        return STATUS_ERROR_GENERIC;
    }
}


void LocalVisionSource::buildThreadMain()
{
    auto setStatus = [&](const std::string& s)
    {
        std::lock_guard<std::mutex> lock(m_buildStatusMutex);
        m_buildStatus = s;
    };

    try
    {
        // Progress is monotonic across the whole startup — the bar fills 0 →
        // 100% once total, rather than bouncing back to 0 each time the
        // backend enters a new internal phase.
        auto onProgress = [&](float pct, uint64_t iter, const std::string& phase)
        {
            const float prev = m_buildProgress.load(std::memory_order_relaxed);
            if(pct > prev) m_buildProgress.store(pct, std::memory_order_release);
            if(iter) m_buildIteration.store(iter, std::memory_order_relaxed);
            if(!phase.empty()) setStatus(phase);
        };

        DartDetectorConfig config;
        config.tuning = getVisionSettings().tuning;
        m_tuningGeneration.store(getVisionSettingsGeneration(), std::memory_order_relaxed);

        const Status stat = m_detector.build(config, onProgress, m_buildAbort);

        if(m_buildAbort.load(std::memory_order_acquire))
        {
            setStatus("Aborted");
            m_buildState.store(BuildState::Failed, std::memory_order_release);
            return;
        }
        if(IS_STATUS_NOT_OK(stat))
        {
            setStatus("Failed: could not load detection models");
            m_buildState.store(BuildState::Failed, std::memory_order_release);
            return;
        }

        setStatus("Starting inference");
        m_running.store(true, std::memory_order_release);
        m_thread = std::thread(&LocalVisionSource::inferenceLoop, this);

        m_buildProgress.store(1.0f, std::memory_order_release);
        // Name the backend on the loading screen's last frame. A backend that
        // quietly fell back from the GPU is otherwise invisible until you
        // notice the frame rate, and that is worth knowing immediately.
        setStatus("Ready — " + m_detector.backendName());
        m_buildState.store(BuildState::Ready, std::memory_order_release);
        LOG_INFO(VISION_LOG_ID, "LocalVisionSource initialized on {}",
                 m_detector.backendName());
    }
    catch(const std::exception& e)
    {
        LOG_ERROR(VISION_LOG_ID, "buildThreadMain threw: {}", e.what());
        setStatus(std::string("Failed: ") + e.what());
        m_buildState.store(BuildState::Failed, std::memory_order_release);
    }
    catch(...)
    {
        LOG_ERROR(VISION_LOG_ID, "buildThreadMain threw unknown exception");
        setStatus("Failed: unknown exception");
        m_buildState.store(BuildState::Failed, std::memory_order_release);
    }
}


void LocalVisionSource::inferenceLoop()
{
    CameraImages segStorage;
    std::array<cv::Mat,     EXPECTED_CAMERA_COUNT> rawMats;
    std::array<uint64_t, EXPECTED_CAMERA_COUNT> lastSequences{};
    DartDetectorResult result;
    uint32_t sequence = 0;
    std::future<void> lastAutoSave;
    auto settings = getVisionSettings();
    bool trainingMode = false;
    auto calibration = calibrationGeneration();
    const bool temporal=m_detector.usesTemporalModel();
    auto lastComplete=std::chrono::steady_clock::now();
    bool stale=false;

    const float* segPlanes[EXPECTED_CAMERA_COUNT] = {};

    while(m_running.load(std::memory_order_acquire))
    {
        // Pick up a settings edit. One relaxed load per cycle in the common
        // case where nothing changed; the detector's own fields are atomics, so
        // applying mid-stream needs no coordination with the run() below.
        const uint32_t generation = getVisionSettingsGeneration();
        if(generation != m_tuningGeneration.load(std::memory_order_relaxed))
        {
            m_tuningGeneration.store(generation, std::memory_order_relaxed);
            settings = getVisionSettings();
            m_detector.applyTuning(settings.tuning);
        }

        const bool manual = training::active();
        const auto revision = calibrationGeneration();
        if(m_resetRequested.exchange(false, std::memory_order_acq_rel) || manual != trainingMode ||
           revision != calibration)
        {
            calibration = revision;
            trainingMode = manual;
            m_detector.reset();
            m_detections.reset();
        }

        // Pull raw (unwarped) native-resolution frames from the capture
        // threads. The detector runs segmentation on the raw image and warps
        // the masked output itself.
        const uint32_t camCount = getCameraCount();
        bool haveCalibratedFrame = false;
        bool fresh = false;
        auto sequences = lastSequences;
        for(uint32_t i = 0; i < EXPECTED_CAMERA_COUNT; i++)
        {
            rawMats[i] = cv::Mat();
            segPlanes[i] = nullptr;
            if(i >= camCount)              continue;
            uint64_t frameSequence = 0;
            if(!getInferenceCameraFrame(i, rawMats[i], segStorage[i], frameSequence)) continue;
            segPlanes[i] = segStorage[i].empty() ? nullptr : segStorage[i].ptr<float>();
            if(manual || temporal)
            {
                if(!manual && !isCameraCalibrated(i)) continue;
                sequences[i] = frameSequence;
                continue;
            }
            if(!isCameraCalibrated(i)) continue;
            haveCalibratedFrame = true;
            if(frameSequence != lastSequences[i]) fresh = true;
            lastSequences[i] = frameSequence;
        }

        if(manual || temporal)
        {
            // Palm inference rotates through the views. Never confirm a
            // cached exposure again just because another camera advanced.
            bool allFresh = true;
            for(unsigned i = 0; i < sequences.size(); ++i)
                if(sequences[i] == lastSequences[i]) allFresh = false;
            if(!allFresh)
            {
                if(temporal && !manual && !stale &&
                   std::chrono::steady_clock::now()-lastComplete>std::chrono::seconds(1))
                {
                    stale=true;
                    m_detector.interruptStream();
                    std::lock_guard lock(m_statusMutex);
                    m_detectionStatus="Waiting for three fresh calibrated cameras";
                }
                std::this_thread::sleep_for(std::chrono::milliseconds(3));
                continue;
            }
            lastComplete=std::chrono::steady_clock::now();
            stale=false;
            lastSequences = sequences;
            if(manual)
            {
                if(m_detector.observePickup(rawMats)) m_detections.publish({}, true);
                continue;
            }
            fresh=true;
        }
        if(!fresh)
        {
            // Feeding the same exposures back into debounce would count them twice.
            std::this_thread::sleep_for(std::chrono::milliseconds(haveCalibratedFrame ? 2 : IDLE_SLEEP_MS));
            continue;
        }

        const bool wantPreview = previewEnabled();
        const bool ran = m_detector.run(rawMats, segPlanes, result);
        if(revision!=calibrationGeneration()) continue;
        if(!ran)
        {
            std::lock_guard lock(m_statusMutex);
            m_detectionStatus="Detector unavailable";
            continue;
        }
        ++sequence;
        const bool autoSave = settings.captureOnDetect && !result.newDarts.empty();
        std::shared_ptr<InferenceCapture> original;
        if(wantPreview || autoSave)
        {
            original = std::make_shared<InferenceCapture>();
            original->transforms = captureCameraTransforms();
            original->images = rawMats;
        }
        if(autoSave)
        {
            // Bound memory to one outstanding write. Never drop a confirmation
            // if the storage device falls behind.
            if(lastAutoSave.valid()) lastAutoSave.get();
            lastAutoSave = std::async(std::launch::async,[original,sequence] {
                bool ok;
                auto path = saveInferenceCapture(original->images,original->transforms,
                    appDataPath("captures"),sequence,false,ok);
                if(ok) LOG_INFO(VISION_LOG_ID,"Saved detected dart: {}",path);
                else LOG_ERROR(VISION_LOG_ID,"Automatic dart capture failed: {}",path);
            });
        }
        if(wantPreview)
        {
            DartPreview preview;
            preview.original = original;
            if(m_detector.makePreview(rawMats, sequence, previewCamera(), preview)) publishPreview(std::move(preview));
        }

        m_detections.publish(result.newDarts, result.collected);

        {
            std::lock_guard<std::mutex> lock(m_statusMutex);
            m_detectionStatus = result.status;
        }

        // Hand the warped masked frames back to the camera system so
        // vision_debug (which calls getCameraWarpedFrame) gets a usable
        // preview without anyone paying for a second warp.
        for(uint32_t i = 0; i < EXPECTED_CAMERA_COUNT; i++)
        {
            const cv::Mat& w = m_detector.warpedFrame(i);
            if(w.empty()) continue;
            publishCameraWarpedFrame(i, w.ptr(), w.cols, w.rows,
                                     static_cast<int>(w.step[0]));
        }

        recordPreviewUpdate(true, true);
    }
}


bool LocalVisionSource::markMissed(const DartPreview& preview)
{
    if(!preview.original || m_markResult.valid()) return false;
    m_markResult = std::async(std::launch::async,[original=preview.original,seq=preview.sequence] {
        bool ok;
        auto path = saveInferenceCapture(original->images,original->transforms,
            appDataPath("captures"),seq,true,ok);
        return ok ? "Marked missed dart on frame " + std::to_string(seq) : "Capture failed: " + path;
    });
    return true;
}

std::string LocalVisionSource::consumeCaptureResult()
{
    if(m_markResult.valid() && m_markResult.wait_for(std::chrono::seconds(0))==std::future_status::ready)
        return m_markResult.get();
    return {};
}

void LocalVisionSource::shutdown()
{
    // If the model build is still running, signal abort and wait for the
    // thread to unwind.
    m_buildAbort.store(true, std::memory_order_release);
    if(m_buildThread.joinable()) m_buildThread.join();

    // The build thread may have spawned the inference thread before seeing the
    // abort — explicitly stop it now.
    m_running.store(false, std::memory_order_release);
    if(m_thread.joinable()) m_thread.join();

    m_detector.shutdown();

    if(m_buildState.load(std::memory_order_acquire) != BuildState::Idle)
    {
        shutdownCameraSystem();
        m_buildState.store(BuildState::Idle, std::memory_order_release);
        LOG_INFO(VISION_LOG_ID, "LocalVisionSource shut down");
    }
}


void LocalVisionSource::resetDarts()
{
    m_resetRequested.store(true, std::memory_order_release);
}


bool LocalVisionSource::getLatestHeatmap(std::vector<float>& out,
                                         uint32_t& width, uint32_t& height) const
{
    return m_detector.latestHeatmap(out, width, height);
}


bool LocalVisionSource::isInitializing() const
{
    return m_buildState.load(std::memory_order_acquire) == BuildState::Building;
}


bool LocalVisionSource::isFailed() const
{
    return m_buildState.load(std::memory_order_acquire) == BuildState::Failed;
}


float LocalVisionSource::getInitProgress() const
{
    return m_buildProgress.load(std::memory_order_acquire);
}


uint64_t LocalVisionSource::getInitIteration() const
{
    return m_buildIteration.load(std::memory_order_relaxed);
}


std::string LocalVisionSource::getInitStatus() const
{
    std::lock_guard<std::mutex> lock(m_buildStatusMutex);
    return m_buildStatus;
}


std::string LocalVisionSource::getDetectionStatus() const
{
    std::lock_guard<std::mutex> lock(m_statusMutex);
    return m_detectionStatus;
}
