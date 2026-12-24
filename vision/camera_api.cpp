/**
 * camera_api.cpp
 *
 * Camera API implementation using OpenCV. Each detected camera gets its
 * own capture thread that continuously grabs frames. Public functions
 * return cached data so the render loop is never blocked by I/O.
 */

#include "vision/vision.hpp"
#include "vision/training_capture.hpp"
#include "vision/board_alignment.hpp"
#include "detect/wire_calibration.hpp"
#include "debug/scoped_timer.hpp"

#include <opencv2/core.hpp>
#include <opencv2/core/utility.hpp>
#include <opencv2/imgproc.hpp>
#include <opencv2/videoio.hpp>
#include <opencv2/imgcodecs.hpp>
#ifdef TREBLOTRON_HAVE_LOCAL_INFERENCE
#include <opencv2/dnn.hpp>
#endif

#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <random>
#include <sstream>
#include <iomanip>
#include <thread>
#include <vector>


// ============================================================================
// UUID v4 generator (internal)
// ============================================================================

static std::string generateUuidV4()
{
    static std::mt19937 gen{std::random_device{}()};
    std::uniform_int_distribution<uint32_t> dist(0, 15);
    std::uniform_int_distribution<uint32_t> dist2(8, 11);

    const char* hex = "0123456789abcdef";
    constexpr int uuidLen = 36;
    constexpr const char* pattern = "xxxxxxxx-xxxx-4xxx-yxxx-xxxxxxxxxxxx";

    std::string uuid(uuidLen, ' ');
    for(int i = 0; i < uuidLen; i++)
    {
        if(pattern[i] == '-')       uuid[i] = '-';
        else if(pattern[i] == '4')  uuid[i] = '4';
        else if(pattern[i] == 'y')  uuid[i] = hex[dist2(gen)];
        else                        uuid[i] = hex[dist(gen)];
    }
    return uuid;
}


// ============================================================================
// Internal camera slot
// ============================================================================

struct CameraSlot
{
    cv::VideoCapture capture;
    int              deviceIndex = -1;    // V4L2 device index (e.g. 0, 2, 4)
    // Index into f_cameras[] — used for warpCameraFrame. Atomic because the
    // capture thread reads it every frame and swapCameraSlots() can rewrite
    // it from the render thread without stopping capture.
    std::atomic<uint32_t> logicalIndex{0};

    // Front buffers — written by capture thread under frameMutex, read by any
    // thread that calls get*CameraFrame. cv::Mat shallow-copy-on-assign means
    // the capture thread can clone into these while a reader still holds a
    // shared reference to the previous contents (copy-on-write double buffer).
    cv::Mat          latestRaw;           // RGB, 1280x720ish from the sensor
    cv::Mat          latestWarped;        // RGB, 720x720, empty if not calibrated
#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
    // The UVC cameras already deliver MJPEG (see selectBestResolution), so a
    // client that only forwards frames to an inference server has no reason to
    // decode them and re-encode them — that costs CPU at both ends and puts a
    // second generation of JPEG loss into the model's input. In passthrough
    // mode the capture thread stores the sensor's own compressed bytes and
    // nothing is decoded unless a preview screen actually asks for pixels.
    std::vector<uint8_t> latestCompressed;

    // Set once the driver is confirmed to be handing back real JPEG. If the
    // V4L2 backend ignores CAP_PROP_CONVERT_RGB (which happens with some
    // driver/backend combinations) this stays false and the slot silently
    // behaves exactly as it did before.
    std::atomic<bool> passthroughActive{false};
#endif
#ifdef TREBLOTRON_HAVE_LOCAL_INFERENCE
    // Pre-prepped seg-engine input plane for this camera — 1×(3*360*640) CV_32F.
    // Produced on the capture thread (resize + blobFromImage) so the inference
    // thread doesn't have to. Empty until the first frame is ready.
    cv::Mat          latestSegPlane;
#endif
    /**
     * Bumped on every publish. Lets a consumer tell a genuinely new frame from
     * the one it already sent — the streaming client is credited faster than
     * the cameras produce, so without this it would forward duplicates.
     */
    std::atomic<uint64_t> frameSeq{0};
    std::atomic<training::Time> receivedNs{0};
    std::atomic<uint64_t> warpedSeq{0};

    std::mutex       frameMutex;

    std::thread      captureThread;
    std::atomic<bool> running{false};
    std::string      name;
    std::string      binding;

    // Per-thread profiling so we can see where capture time is going independently
    // on each core. Logged every ~2s from the capture thread itself.
    FrameTimings     timings;
    double           lastLogSec = 0.0;
};

// Module state — fixed-size array so the init thread can safely add cameras
// while the render thread reads existing ones (atomic count provides synchronization)
static std::unique_ptr<CameraSlot> f_cameras[EXPECTED_CAMERA_COUNT];
static std::mutex f_slotOrder;

// Slots live until the last camera user stops. Only the logical ordering
// changes during a manual swap, so readers just need a safe pointer copy.
static CameraSlot& cameraAt(uint32_t index)
{
    std::lock_guard lock(f_slotOrder);
    return *f_cameras[index];
}
static std::atomic<uint32_t>       f_cameraCount{0};

// Background init thread
static std::thread       f_initThread;
static std::atomic<bool> f_initRunning{false};

// Reference count — the vision source and CalibrationScreen independently
// call initializeCameraSystem(). The first call actually brings the camera
// threads up; subsequent calls just bump the count. shutdown() only tears the
// system down when the count hits zero. Without this, a second init() would
// overwrite f_initThread while the previous one was still joinable → terminate.
static uint32_t          f_refCount = 0;

static std::atomic<std::shared_ptr<training::Buffer>> f_training;

void training::setTrainingBuffer(std::shared_ptr<Buffer> buffer)
{
    f_training.store(std::move(buffer));
}

bool training::active()
{
    return bool(f_training.load());
}


#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
/**
 * JPEG quality used only when the driver refuses raw MJPEG and we have to
 * re-encode. 75 is a deliberate step down from the old 85: at that point we are
 * already paying for a second compression generation, so the bandwidth is worth
 * more than the last few percent of quality.
 */
static constexpr int PASSTHROUGH_FALLBACK_QUALITY = 75;


/** A JPEG always starts with the SOI marker FF D8. */
static bool looksLikeJpeg(const cv::Mat& m)
{
    if(m.empty() || m.elemSize() != 1) return false;
    const size_t bytes = m.total();
    if(bytes < 4) return false;
    return m.data[0] == 0xFF && m.data[1] == 0xD8;
}
#endif


// ============================================================================
// Resolution selection
// ============================================================================

static constexpr double TARGET_FPS = 30.0;

// Common resolutions to probe, highest first. The detection models are
// trained on 1280x720 so nothing higher is useful, and USB bandwidth on
// the Pi can't sustain three cameras above 720p anyway.
static constexpr struct { int w; int h; } PROBE_RESOLUTIONS[] = {
    {1280,  720},
};
static constexpr int PROBE_COUNT = sizeof(PROBE_RESOLUTIONS) / sizeof(PROBE_RESOLUTIONS[0]);

/// Select the highest resolution the camera supports at TARGET_FPS.
/// Tries each candidate from highest to lowest; uses camera default as fallback.
/**
 * Open camera `index` using whichever capture backend suits this platform.
 *
 * The backend is named rather than left to OpenCV, because the fourcc request
 * in selectBestResolution() only reaches the driver on some of them.
 *
 *   Linux    V4L2 — the only sensible choice, and the one that honours fourcc.
 *   Windows  Media Foundation first, DirectShow second.
 *
 * In practice a MinGW build gets DirectShow: OpenCV defaults WITH_MSMF to OFF
 * for MinGW because Media Foundation needs headers the toolchain does not
 * ship, so cv::CAP_MSMF is not compiled in and the first open simply returns
 * false. It is still tried first, because the ordering is the one we want the
 * moment MSMF becomes available — under MSVC, or a future OpenCV — and asking
 * for a backend that is absent costs nothing.
 *
 * Which one actually won is logged, since the two negotiate formats
 * differently and that is the first thing worth knowing when a camera opens
 * but hands back nothing usable.
 *
 * Returns true when the device opened; the caller still has to prove a frame
 * can be read from it.
 */
static bool openCameraDevice(cv::VideoCapture& cap, int index)
{
#ifdef _WIN32
    struct Backend { int id; const char* name; };
    static constexpr Backend BACKENDS[] = {
        { cv::CAP_MSMF,  "Media Foundation" },
        { cv::CAP_DSHOW, "DirectShow"       },
    };

    for(const Backend& backend : BACKENDS)
    {
        if(cap.open(index, backend.id))
        {
            LOG_INFO(VISION_LOG_ID, "Device {} opened via {}", index, backend.name);
            return true;
        }
    }
    return false;
#else
    return cap.open(index, cv::CAP_V4L2);
#endif
}


static void selectBestResolution(cv::VideoCapture& cap)
{
    // UVC cameras on the Pi default to YUYV, which can't sustain our target
    // resolutions over USB — reads come back empty. MJPG is what the cameras
    // actually advertise for HD modes, so force it before touching w/h.
    cap.set(cv::CAP_PROP_FOURCC,
            cv::VideoWriter::fourcc('M', 'J', 'P', 'G'));
    cap.set(cv::CAP_PROP_FPS, TARGET_FPS);
    cap.set(cv::CAP_PROP_BUFFERSIZE, 2);

    for(int i = 0; i < PROBE_COUNT; i++)
    {
        cap.set(cv::CAP_PROP_FRAME_WIDTH,  PROBE_RESOLUTIONS[i].w);
        cap.set(cv::CAP_PROP_FRAME_HEIGHT, PROBE_RESOLUTIONS[i].h);

        int actualW = static_cast<int>(cap.get(cv::CAP_PROP_FRAME_WIDTH));
        int actualH = static_cast<int>(cap.get(cv::CAP_PROP_FRAME_HEIGHT));

        if(actualW == PROBE_RESOLUTIONS[i].w && actualH == PROBE_RESOLUTIONS[i].h)
        {
            LOG_INFO(VISION_LOG_ID, "Selected {}x{} @ {:.0f}fps",
                     actualW, actualH, TARGET_FPS);
            return;
        }
    }

    int fallbackW = static_cast<int>(cap.get(cv::CAP_PROP_FRAME_WIDTH));
    int fallbackH = static_cast<int>(cap.get(cv::CAP_PROP_FRAME_HEIGHT));
    LOG_WARNING(VISION_LOG_ID,
                "No preferred resolution matched — using camera default {}x{}",
                fallbackW, fallbackH);
}


#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
/**
 * Try to make read() hand back the sensor's compressed MJPEG instead of a
 * decoded image.
 *
 * Must run *after* the resolution has been negotiated: V4L2 re-negotiates the
 * stream format when width/height change, which quietly undoes the request.
 * That ordering mistake is why the first version of this never engaged.
 *
 * Two routes, because backends disagree about which property owns this:
 * CAP_PROP_CONVERT_RGB=0 is the documented one, and CAP_PROP_FORMAT=-1 is what
 * some V4L2 builds actually honour. Each is confirmed by reading a frame and
 * checking for a JPEG SOI marker rather than trusting the setter's return —
 * these properties routinely report success and do nothing.
 *
 * On failure the capture is restored to decoding and the caller falls back to
 * decode + re-encode, which is exactly what it did before.
 */
static bool tryEnableRawMjpeg(cv::VideoCapture& cap, int deviceIndex)
{
    cv::Mat probe;

    cap.set(cv::CAP_PROP_CONVERT_RGB, 0);
    if(cap.read(probe) && looksLikeJpeg(probe))
    {
        LOG_INFO(VISION_LOG_ID,
                 "Device {}: MJPEG passthrough via CAP_PROP_CONVERT_RGB "
                 "({} KB/frame, no decode or re-encode)", deviceIndex, probe.total() / 1024);
        return true;
    }

    cap.set(cv::CAP_PROP_FORMAT, -1);
    if(cap.read(probe) && looksLikeJpeg(probe))
    {
        LOG_INFO(VISION_LOG_ID,
                 "Device {}: MJPEG passthrough via CAP_PROP_FORMAT "
                 "({} KB/frame, no decode or re-encode)", deviceIndex, probe.total() / 1024);
        return true;
    }

    cap.set(cv::CAP_PROP_FORMAT, CV_8UC3);
    cap.set(cv::CAP_PROP_CONVERT_RGB, 1);
    LOG_WARNING(VISION_LOG_ID,
                "Device {}: driver will not hand over raw MJPEG — falling back to "
                "decode + re-encode. Streaming still works, it just costs Pi CPU "
                "and a second generation of JPEG loss.", deviceIndex);
    return false;
}
#endif


// ============================================================================
// Capture thread
// ============================================================================

static double nowSeconds()
{
    return std::chrono::duration<double>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

static void captureLoop(CameraSlot* slot)
{
    const std::string backend = slot->capture.getBackendName();
    cv::Mat frame;
    cv::Mat rgb;
#ifndef TREBLOTRON_HAVE_LOCAL_INFERENCE
    cv::Mat warped;
#endif
#ifdef TREBLOTRON_HAVE_LOCAL_INFERENCE
    // Reused scratch for the seg-input pipeline. resizedSeg is 360x640 RGB8;
    // segPlane is the 1×(3*360*640) CV_32F NCHW blob blobFromImage writes.
    // The temporal encoder consumes raw RGB. Avoid resizing and copying a
    // second, unused 640x360 tensor on every exposure.
#ifdef TREBLOTRON_INFER_CPU
    const bool legacySeg=true;
#else
    const char* selected=std::getenv("TREBLOTRON_DETECTOR");
    const bool legacySeg=selected && std::strcmp(selected,"legacy")==0;
#endif
    cv::Mat resizedSeg;
    cv::Mat segPlane;
#endif

    while(slot->running.load(std::memory_order_relaxed))
    {
        {
            VISION_PROFILE_SCOPE(slot->timings, "total");

            bool ok;
            {
                VISION_PROFILE_SCOPE(slot->timings, "read");
                ok = slot->capture.read(frame) && !frame.empty();
            }
            if(!ok) continue;

            const auto received=training::nowNs();
            slot->receivedNs.store(received,std::memory_order_relaxed);
            auto trainingBuffer = f_training.load();
            training::Frame sample;
            if(trainingBuffer)
            {
                sample.received = received;
                sample.sequence = slot->frameSeq.load() + 1;
                sample.backend = backend;
                sample.device = slot->deviceIndex;
                // V4L2 buffer timestamp / MSMF sample time. DirectShow
                // exposes neither. Unsupported properties often return 0.
                if(backend == "V4L2" || backend == "MSMF")
                {
                    const double ms = slot->capture.get(cv::CAP_PROP_POS_MSEC);
                    if(ms > 0 && ms < 9e12) sample.deviceNs = std::llround(ms * 1e6);
                }
            }

#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
            // With CAP_PROP_CONVERT_RGB=0 the V4L2 backend hands back the
            // sensor's compressed buffer as a single-row CV_8UC1 Mat. Confirm
            // it really is JPEG (SOI marker) rather than trusting the property
            // took effect — some backends quietly ignore it and keep returning
            // decoded BGR, and misreading that as JPEG would ship garbage.
            if(looksLikeJpeg(frame))
            {
                if(trainingBuffer)
                {
                    sample.pixels = frame.clone();
                    trainingBuffer->publish(slot->logicalIndex.load(), std::move(sample));
                }
                bool wasActive;
                {
                    std::lock_guard<std::mutex> lock(slot->frameMutex);
                    slot->latestCompressed.assign(frame.data,
                                                  frame.data + frame.total() * frame.elemSize());
                    wasActive = slot->passthroughActive.exchange(true, std::memory_order_acq_rel);
                    slot->frameSeq.fetch_add(1, std::memory_order_release);
                }
                if(!wasActive)
                {
                    LOG_INFO(VISION_LOG_ID,
                             "Camera {} passthrough active — forwarding the sensor's own "
                             "JPEG, no decode/re-encode", slot->deviceIndex);
                }
                continue;   // nothing else on this thread has anything to do
            }

            // Not JPEG: the driver is decoding for us. tryEnableRawMjpeg
            // already reported that at open time, so say nothing here — a
            // per-frame warning on three capture threads would be noise, and
            // the `static bool warned` that used to guard it was shared across
            // all three anyway.
#endif

            {
                VISION_PROFILE_SCOPE(slot->timings, "cvtColor");
                cv::cvtColor(frame, rgb, cv::COLOR_BGR2RGB);
            }

#ifndef TREBLOTRON_HAVE_LOCAL_INFERENCE
            // Capture-thread warp — only used by the calibration debug overlay
            // and the network client's preview. A local inference build does its
            // own warp on the masked frame after segmentation, so paying the
            // ~5-15 ms of warpPerspective on this thread would be pure waste
            // there.
            bool haveWarp = false;
            // Snapshot the logical index once per frame — swapCameraSlots() may
            // rewrite it between the calibrated check and the warp call, and we
            // want both to refer to the same slot.
            uint32_t logical = slot->logicalIndex.load(std::memory_order_acquire);
            if(isCameraCalibrated(logical))
            {
                VISION_PROFILE_SCOPE(slot->timings, "warp");
                haveWarp = warpCameraFrame(logical, rgb, warped)
                           && !warped.empty();
            }
#endif

#ifdef TREBLOTRON_HAVE_LOCAL_INFERENCE
            // Pre-prep this camera's seg-engine input plane while the other
            // capture threads do the same for theirs. Cheap-by-comparison
            // resize, then blobFromImage produces tightly-packed NCHW float32
            // (1, 3, 360, 640) with SIMD-vectorized internals — vastly faster
            // than the per-pixel scalar loop the inference thread used to run
            // for all 3 cameras serially.
            if(legacySeg)
            {
                VISION_PROFILE_SCOPE(slot->timings, "segPlane");
                cv::resize(rgb, resizedSeg, cv::Size(640, 360), 0, 0, cv::INTER_LINEAR);
                cv::dnn::blobFromImage(resizedSeg, segPlane,
                                       /*scalefactor*/ 1.0 / 255.0,
                                       /*size*/        cv::Size(),
                                       /*mean*/        cv::Scalar(),
                                       /*swapRB*/      false,
                                       /*crop*/        false,
                                       CV_32F);
            }
#endif

            // Publish via clone so any reader holding a shallow copy of the
            // previous frame keeps their buffer intact (copy-on-write double buffer).
            {
                std::lock_guard<std::mutex> lock(slot->frameMutex);
                slot->latestRaw = rgb.clone();
                if(trainingBuffer) sample.pixels = slot->latestRaw;
#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
                slot->passthroughActive.store(false, std::memory_order_release);
#endif
#ifndef TREBLOTRON_HAVE_LOCAL_INFERENCE
                if(haveWarp)
                {
                    slot->latestWarped = warped.clone();
                    slot->warpedSeq.fetch_add(1, std::memory_order_release);
                }
#endif
#ifdef TREBLOTRON_HAVE_LOCAL_INFERENCE
                // segPlane is exclusive-owned by this thread; clone before
                // publishing so the next iteration's blobFromImage doesn't
                // race a reader that's still mid-memcpy.
                if(legacySeg) slot->latestSegPlane = segPlane.clone();
#endif
                slot->frameSeq.fetch_add(1, std::memory_order_release);
            }
            if(trainingBuffer)
                trainingBuffer->publish(slot->logicalIndex.load(), std::move(sample));
        }

        slot->timings.nextFrame();

        double t = nowSeconds();
        if(slot->lastLogSec == 0.0) slot->lastLogSec = t;
        if(t - slot->lastLogSec >= 2.0)
        {
            slot->lastLogSec = t;
            std::string line;
            for(const auto& e : slot->timings.snapshot())
            {
                char buf[64];
                std::snprintf(buf, sizeof(buf), "%s=%.1f ", e.name, e.avgMs);
                line += buf;
            }
            LOG_INFO(VISION_LOG_ID, "{} timings: {}", slot->name, line);
        }
    }
}


// ============================================================================
// SIMD sanity check for the capture threads.
//
// warpPerspective scales roughly 20x between the scalar and NEON paths on a
// Pi 5 and is the dominant cost in each capture thread, so an OpenCV built
// without NEON is worth shouting about — on ARM.
//
// On x86 the same warning is nonsense: NEON is an ARM instruction set, so it
// is always absent, and telling a Windows user to "rebuild OpenCV with NEON
// enabled for a major speedup" sends them after a speedup that does not exist.
// ============================================================================

static void logOpenCVSimdStatus()
{
#if defined(__ARM_NEON) || defined(__aarch64__) || defined(_M_ARM64)
    if(cv::checkHardwareSupport(CV_CPU_NEON))
    {
        LOG_INFO(VISION_LOG_ID, "OpenCV runtime NEON support: YES");
    }
    else
    {
        LOG_WARNING(VISION_LOG_ID,
                    "OpenCV runtime NEON support: NO — camera system may run slowly; "
                    "rebuild OpenCV with NEON enabled for a major speedup");
    }

    // Runtime CPU feature detection can report NEON even when the OpenCV build
    // itself wasn't compiled with NEON intrinsics in the hot paths
    // (warpPerspective in particular), so the compile-time CPU_BASELINE /
    // CPU_DISPATCH values are what actually answer the question. A hundred
    // lines of build information is a fair price on the one platform where the
    // answer decides whether the capture threads keep up; it is pure noise
    // everywhere else, so it is not logged there.
    const cv::String info = cv::getBuildInformation();
    std::stringstream ss(info);
    std::string line;
    while(std::getline(ss, line))
    {
        LOG_INFO(VISION_LOG_ID, "cv::getBuildInformation | {}", line);
    }
#else
    LOG_INFO(VISION_LOG_ID, "OpenCV SIMD baseline: {}", cv::getCPUFeaturesLine());
#endif
}


// ============================================================================
// Public API
// ============================================================================

std::filesystem::path alignment::configPath()
{
    return appDataPath("config/board_alignment.json");
}

bool alignment::cameraSetupPending() { return f_initRunning.load(); }

static std::atomic<bool> f_setupFailed{false};
bool alignment::setupFailed() { return f_setupFailed.load(); }
void alignment::setSetupFailed(bool failed) { f_setupFailed.store(failed); }

bool alignment::scoringReady()
{
    if(cameraSetupPending()) return false;
    // Legacy rigs can intentionally use fewer than three calibrated cameras.
    const auto transforms=captureCameraTransforms();
    unsigned live=0;
    const auto now=training::nowNs();
    for(unsigned i=0; i<getCameraCount(); ++i)
        if((transforms[i].automatic || transforms[i].calibrated) &&
           getCameraFrameSequence(i)>0 && now-cameraAt(i).receivedNs.load()<1'500'000'000)
            ++live;
    return transforms[0].automatic ? live==3 : live>0;
}

bool alignment::snapshot(Images& raw, Ids& ids)
{
    for(unsigned i=0;i<3;++i)
    {
        CameraFrame frame;
        if(!getCameraFrame(i,frame)) return false;
        ids[i]=cameraAt(i).binding;
        cv::Mat view(frame.height,frame.width,CV_8UC3,frame.pixels.data(),frame.stride);
        cv::cvtColor(view,raw[i],cv::COLOR_RGB2BGR);
    }
    return true;
}

Status initializeCameraSystem()
{
    if(f_refCount++ > 0)
    {
        return STATUS_OK;
    }

    logOpenCVSimdStatus();
    alignment::setSetupFailed(false);

    initializeWireCalibration();
    // Load any saved wire calibration synchronously before the user can interact
    // with the calibration screen, so there's no race with the init thread.
    loadWireCalibration();
    std::error_code ec;
    if(std::filesystem::exists(alignment::configPath(),ec))
        selectWireCalibration(false); // no silent legacy fallback on invalid automatic setup

    f_initRunning.store(true, std::memory_order_relaxed);

    f_initThread = std::thread([]()
    {
        static constexpr int MAX_PROBE = 8;

        for(int idx = 0; idx < MAX_PROBE; idx++)
        {
            if(!f_initRunning.load(std::memory_order_relaxed))
            {
                break;  // Shutdown requested before probing finished
            }

            // Never OpenCV's auto-selection. On Linux it prefers GStreamer,
            // which builds a v4l2src pipeline that silently ignores
            // CAP_PROP_FOURCC — the MJPG request never reaches the driver and
            // format negotiation fails. Naming a backend is what makes
            // selectBestResolution's fourcc request mean anything.
            cv::VideoCapture cap;
            if(!openCameraDevice(cap, idx))
            {
                continue;
            }

            selectBestResolution(cap);
#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
            tryEnableRawMjpeg(cap, idx);
#endif

            // Verify we can actually grab a frame
            cv::Mat testFrame;
            if(!cap.read(testFrame) || testFrame.empty())
            {
                cap.release();
                continue;
            }

            uint32_t count = f_cameraCount.load(std::memory_order_relaxed);
            uint32_t cameraNum = count + 1;

            auto slot = std::make_unique<CameraSlot>();
            slot->capture = std::move(cap);
            slot->deviceIndex = idx;
            slot->binding = slot->capture.getBackendName()+"-"+std::to_string(idx);
#ifdef __linux__
            std::error_code error;
            auto port=std::filesystem::canonical("/sys/class/video4linux/video"+std::to_string(idx)+"/device",error);
            if(!error) slot->binding += ":"+port.string();
#endif
            slot->logicalIndex.store(count, std::memory_order_relaxed);
            slot->name = "Camera " + std::to_string(cameraNum);

            // Pre-convert first frame so there's something to show immediately.
            // In passthrough mode read() hands back the sensor's compressed
            // buffer as a single-row CV_8UC1, which cvtColor would reject
            // outright — decode it instead, and record the real frame size so
            // the log below reports 1280x720 rather than a JPEG byte count.
            int probeW = testFrame.cols;
            int probeH = testFrame.rows;
#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
            if(looksLikeJpeg(testFrame))
            {
                const cv::Mat decoded = cv::imdecode(testFrame, cv::IMREAD_COLOR_RGB);
                if(decoded.empty())
                {
                    LOG_WARNING(VISION_LOG_ID,
                                "Device {} returned undecodable MJPEG — skipping", idx);
                    slot->capture.release();
                    continue;
                }
                slot->latestRaw = decoded;
                probeW = decoded.cols;
                probeH = decoded.rows;
            }
            else
#endif
            {
                cv::cvtColor(testFrame, slot->latestRaw, cv::COLOR_BGR2RGB);
            }

            slot->running.store(true, std::memory_order_relaxed);
            slot->captureThread = std::thread(captureLoop, slot.get());

            LOG_INFO(VISION_LOG_ID, "Opened {} at device index {} ({}x{})",
                     slot->name, idx, probeW, probeH);

            // Store slot then publish the new count — acquire/release ordering
            // ensures the render thread sees the fully constructed slot
            f_cameras[count] = std::move(slot);
            f_cameraCount.store(cameraNum, std::memory_order_release);

            if(cameraNum >= EXPECTED_CAMERA_COUNT)
            {
                break;
            }
        }

        LOG_INFO(VISION_LOG_ID, "Camera system initialized: {} camera(s) detected",
                 f_cameraCount.load(std::memory_order_relaxed));

        try
        {
            auto state=alignment::read(alignment::configPath());
            if(!state.automatic) selectWireCalibration();
            else if(getCameraCount()==3)
            {
                // Verify this is still the same rig before enabling scoring.
                // Entering Alignment always performs a new solve regardless.
                for(int n=0;n<30 && f_initRunning.load();++n)
                {
                    if(getCameraFrameSequence(0)>=5 && getCameraFrameSequence(1)>=5 &&
                       getCameraFrameSequence(2)>=5) break;
                    std::this_thread::sleep_for(std::chrono::milliseconds(20));
                }
                alignment::Images raw;
                alignment::Ids ids;
                if(alignment::snapshot(raw,ids) && alignment::consistent(*state.rig,raw,ids))
                {
                    auto models=alignment::models(*state.rig);
                    activateBoardAlignment(models,board::prepare(models));
                }
                else
                {
                    alignment::setSetupFailed(true);
                    LOG_WARNING(VISION_LOG_ID,"Board setup changed or obscured. Run alignment");
                }
            }
        }
        catch(const std::exception& e)
        {
            alignment::setSetupFailed(true);
            LOG_WARNING(VISION_LOG_ID,"Cannot restore board alignment: {}",e.what());
        }

        f_initRunning.store(false);
    });

    return STATUS_OK;
}


void shutdownCameraSystem()
{
    if(f_refCount == 0 || --f_refCount > 0)
    {
        return;
    }

    // Stop the init thread if still probing cameras
    f_initRunning.store(false, std::memory_order_relaxed);
    if(f_initThread.joinable())
    {
        f_initThread.join();
    }

    uint32_t count = f_cameraCount.load(std::memory_order_acquire);

    for(uint32_t i = 0; i < count; i++)
    {
        f_cameras[i]->running.store(false, std::memory_order_relaxed);
    }

    for(uint32_t i = 0; i < count; i++)
    {
        if(f_cameras[i]->captureThread.joinable())
        {
            f_cameras[i]->captureThread.join();
        }
        f_cameras[i]->capture.release();
        f_cameras[i].reset();
    }

    f_cameraCount.store(0, std::memory_order_relaxed);

    shutdownWireCalibration();

    LOG_INFO(VISION_LOG_ID, "Camera system shut down");
}


uint32_t getCameraCount()
{
    return f_cameraCount.load(std::memory_order_acquire);
}


std::string getCameraName(uint32_t index)
{
    if(index >= f_cameraCount.load(std::memory_order_acquire))
    {
        return "Camera " + std::to_string(index + 1);
    }
    return f_cameras[index]->name;
}


bool swapCameraSlots(uint32_t a, uint32_t b)
{
    uint32_t count = f_cameraCount.load(std::memory_order_acquire);
    if(a == b || a >= count || b >= count) return false;

    // Move the slot pointers — calibration in wire_calibration.cpp is keyed by
    // logical slot index and stays put, so the camera now sitting at slot `a`
    // picks up slot `a`'s calibration. logicalIndex is what the capture thread
    // reads to decide which calibration to apply, so update both atomically.
    std::lock_guard lock(f_slotOrder);
    std::swap(f_cameras[a], f_cameras[b]);
    f_cameras[a]->logicalIndex.store(a, std::memory_order_release);
    f_cameras[b]->logicalIndex.store(b, std::memory_order_release);

    // Keep the displayed name aligned with the logical slot so "Camera N"
    // always means the slot using calibration N.
    f_cameras[a]->name = "Camera " + std::to_string(a + 1);
    f_cameras[b]->name = "Camera " + std::to_string(b + 1);
    selectWireCalibration();

    LOG_INFO(VISION_LOG_ID, "Swapped camera slots {} and {}", a, b);
    return true;
}


// Internal: snapshot a Mat out of the slot (shallow copy under lock) and
// memcpy it into an outFrame so the caller gets a standalone byte buffer.
// Shared across the raw and warped accessors.
#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
/**
 * Latest frame as decoded RGB, whichever mode the slot is in.
 *
 * In passthrough mode the decode happens here, on the caller's thread, rather
 * than on the capture thread — so it costs nothing during normal play and only
 * shows up when a screen (calibration, vision_debug) actually wants pixels.
 */
static bool decodeLatestRgb(CameraSlot& slot, cv::Mat& out)
{
    if(slot.passthroughActive.load(std::memory_order_acquire))
    {
        std::vector<uint8_t> jpeg;
        {
            std::lock_guard<std::mutex> lock(slot.frameMutex);
            jpeg = slot.latestCompressed;
        }
        if(jpeg.empty()) return false;

        const cv::Mat bgr = cv::imdecode(jpeg, cv::IMREAD_COLOR);
        if(bgr.empty()) return false;
        cv::cvtColor(bgr, out, cv::COLOR_BGR2RGB);
        return true;
    }

    std::lock_guard<std::mutex> lock(slot.frameMutex);
    out = slot.latestRaw;   // shallow copy; copy-on-write keeps it valid
    return !out.empty();
}
#endif


static bool copyFrameOut(const cv::Mat& src, CameraFrame& outFrame)
{
    if(src.empty()) return false;

    outFrame.width  = src.cols;
    outFrame.height = src.rows;
    outFrame.stride = static_cast<int>(src.step[0]);

    size_t dataSize = static_cast<size_t>(outFrame.height) * outFrame.stride;
    outFrame.pixels.resize(dataSize);
    std::memcpy(outFrame.pixels.data(), src.data, dataSize);
    return true;
}


#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
bool getCameraCompressedFrame(uint32_t index, std::vector<uint8_t>& out, uint64_t& sequence)
{
    if(index >= f_cameraCount.load(std::memory_order_acquire)) return false;

    CameraSlot& slot = cameraAt(index);

    cv::Mat rgb;
    {
        std::lock_guard<std::mutex> lock(slot.frameMutex);
        sequence = slot.frameSeq.load(std::memory_order_relaxed);
        if(slot.passthroughActive.load(std::memory_order_relaxed))
        {
            out = slot.latestCompressed;
            return !out.empty();
        }
        rgb = slot.latestRaw;
    }
    // Encode outside the lock for drivers that deliver decoded frames.
    if(rgb.empty()) return false;

    cv::Mat bgr;
    cv::cvtColor(rgb, bgr, cv::COLOR_RGB2BGR);
    return cv::imencode(".jpg", bgr, out,
                        {cv::IMWRITE_JPEG_QUALITY, PASSTHROUGH_FALLBACK_QUALITY});
}
#endif


uint64_t getCameraFrameSequence(uint32_t index)
{
    if(index >= f_cameraCount.load(std::memory_order_acquire)) return 0;
    return cameraAt(index).frameSeq.load(std::memory_order_acquire);
}


uint64_t getCameraWarpedSequence(uint32_t index)
{
    if(index >= f_cameraCount.load(std::memory_order_acquire)) return 0;
    const CameraSlot& slot = cameraAt(index);
#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
    if(slot.passthroughActive.load(std::memory_order_acquire))
        return slot.frameSeq.load(std::memory_order_acquire);
#endif
    return slot.warpedSeq.load(std::memory_order_acquire);
}

bool getCameraFrame(uint32_t index, CameraFrame& outFrame)
{
    if(index >= f_cameraCount.load(std::memory_order_acquire))
    {
        return false;
    }

    CameraSlot& slot = cameraAt(index);

    cv::Mat snapshot;
#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
    if(!decodeLatestRgb(slot, snapshot)) return false;
#else
    {
        std::lock_guard<std::mutex> lock(slot.frameMutex);
        snapshot = slot.latestRaw;  // shallow copy
    }
#endif
    return copyFrameOut(snapshot, outFrame);
}


bool getCameraWarpedFrame(uint32_t index, CameraFrame& outFrame)
{
    if(index >= f_cameraCount.load(std::memory_order_acquire))
    {
        return false;
    }

    CameraSlot& slot = cameraAt(index);

    cv::Mat snapshot;
#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
    if(slot.passthroughActive.load(std::memory_order_acquire))
    {
        // The capture thread never decoded, so there is no cached warp. Only
        // the calibration and vision_debug screens ask for this, so paying for
        // it on their thread is the right trade.
        cv::Mat rgb;
        if(!decodeLatestRgb(slot, rgb)) return false;
        cv::Mat warped;
        if(!warpCameraFrame(slot.logicalIndex.load(std::memory_order_acquire), rgb, warped)
        || warped.empty())
        {
            return false;
        }
        return copyFrameOut(warped, outFrame);
    }
#endif
    {
        std::lock_guard<std::mutex> lock(slot.frameMutex);
        snapshot = slot.latestWarped;
    }
    return copyFrameOut(snapshot, outFrame);
}


#ifdef TREBLOTRON_HAVE_LOCAL_INFERENCE
bool getInferenceCameraFrame(uint32_t index, cv::Mat& rgb, cv::Mat& segPlane, uint64_t& sequence)
{
    if(index >= f_cameraCount.load(std::memory_order_acquire)) return false;
    CameraSlot& slot = cameraAt(index);
    std::lock_guard<std::mutex> lock(slot.frameMutex);
    // Both buffers are immutable, reference-counted snapshots of one exposure.
    rgb = slot.latestRaw;
    segPlane = slot.latestSegPlane;
    sequence = slot.frameSeq.load(std::memory_order_relaxed);
    return !rgb.empty();
}

void publishCameraWarpedFrame(uint32_t index,
                              const uint8_t* pixels,
                              int width, int height, int stride)
{
    if(!pixels || width <= 0 || height <= 0 || stride <= 0) return;
    if(index >= f_cameraCount.load(std::memory_order_acquire)) return;

    CameraSlot& slot = cameraAt(index);

    // Build a Mat that owns its pixel buffer (clone of an external view) so
    // readers don't race a caller that reuses its source memory next frame.
    cv::Mat view(height, width, CV_8UC3,
                 const_cast<uint8_t*>(pixels), static_cast<size_t>(stride));
    cv::Mat owned = view.clone();

    std::lock_guard<std::mutex> lock(slot.frameMutex);
    slot.latestWarped = std::move(owned);
    slot.warpedSeq.fetch_add(1, std::memory_order_release);
}
#endif


Status saveAllCameraFrames(const std::string& outputDir)
{
    uint32_t count = f_cameraCount.load(std::memory_order_acquire);
    if(count == 0)
    {
        LOG_WARNING(VISION_LOG_ID, "saveAllCameraFrames: no cameras available");
        return STATUS_ERROR_GENERIC;
    }

    std::filesystem::create_directories(outputDir);

    // One UUID per capture — all cameras in this set share it
    std::string uuid = generateUuidV4();
    uint32_t saved = 0;

    for(uint32_t i = 0; i < count; i++)
    {
        cv::Mat frameCopy;
#ifdef TREBLOTRON_PASSTHROUGH_CAPTURE
        // No lock here: decodeLatestRgb takes frameMutex itself, and holding it
        // across that call self-deadlocks on a non-recursive std::mutex — which
        // froze the whole app the moment anyone hit Save Capture.
        cv::Mat decoded;
        if(!decodeLatestRgb(*f_cameras[i], decoded))
        {
            LOG_WARNING(VISION_LOG_ID, "saveAllCameraFrames: no frame for camera {}", i);
            continue;
        }
        cv::cvtColor(decoded, frameCopy, cv::COLOR_RGB2BGR);
#else
        {
            std::lock_guard<std::mutex> lock(f_cameras[i]->frameMutex);
            if(f_cameras[i]->latestRaw.empty())
            {
                LOG_WARNING(VISION_LOG_ID, "saveAllCameraFrames: no frame for camera {}", i);
                continue;
            }
            cv::cvtColor(f_cameras[i]->latestRaw, frameCopy, cv::COLOR_RGB2BGR);
        }
#endif

        std::string path = outputDir + "/" + uuid + "_cam" + std::to_string(i) + ".png";

        if(!cv::imwrite(path, frameCopy))
        {
            LOG_ERROR(VISION_LOG_ID, "Failed to write frame to {}", path);
            continue;
        }

        LOG_INFO(VISION_LOG_ID, "Saved camera {} frame to {}", i, path);
        saved++;
    }

    return (saved > 0) ? STATUS_OK : STATUS_ERROR_GENERIC;
}
