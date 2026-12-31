/**
 * vision_source.hpp
 *
 * Abstract interface for dart detection vision sources. Both the
 * simulator and future camera implementations derive from this.
 *
 * INTERNAL HEADER — do not include from outside the vision module.
 * Use vision/vision.hpp for the public API.
 */

#ifndef VISION_SOURCE_HPP
#define VISION_SOURCE_HPP

#include "common_inc.hpp"
#include "detection_queue.hpp"
#include "vision/vision.hpp"
#include <mutex>
#include <atomic>
#include "vision/vision_link.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class VisionSource
{
    private:
        mutable std::mutex m_previewMutex;
        VisionPreviewStats m_previewStats;
        std::atomic<bool> m_previewEnabled{false};
        std::atomic<uint8_t> m_previewCamera{0};
        std::shared_ptr<const DartPreview> m_preview;
        std::chrono::steady_clock::time_point m_publishedAt{};

    protected:
        uint8_t previewCamera() const { return m_previewCamera.load(); }
        bool previewEnabled() const { return m_previewEnabled.load(); }

        void publishPreview(DartPreview frame)
        {
            std::lock_guard<std::mutex> lock(m_previewMutex);
            if(!m_previewEnabled.load()) return;
            m_preview = std::make_shared<DartPreview>(std::move(frame));
            m_publishedAt = std::chrono::steady_clock::now();
        }

        void recordPreviewUpdate(bool detection, bool heatmap)
        {
            std::lock_guard<std::mutex> lock(m_previewMutex);
            if(detection) ++m_previewStats.detectionCount;
            if(heatmap)
            {
                ++m_previewStats.heatmapCount;
                m_previewStats.heatmapPublished = std::chrono::steady_clock::now();
            }
        }

    public:
        void setPreviewEnabled(bool enabled, uint8_t camera)
        {
            std::lock_guard<std::mutex> lock(m_previewMutex);
            m_previewCamera.store(camera);
            m_previewEnabled.store(enabled);
            if(!enabled) m_preview.reset();
        }

        std::shared_ptr<const DartPreview> preview(std::chrono::steady_clock::time_point& published) const
        {
            std::lock_guard<std::mutex> lock(m_previewMutex);
            published = m_publishedAt;
            return m_preview;
        }

        VisionPreviewStats previewStats() const
        {
            std::lock_guard<std::mutex> lock(m_previewMutex);
            return m_previewStats;
        }

        virtual ~VisionSource() = default;

        /** Initialize the vision source. Called after the frame module is ready. */
        virtual Status init() = 0;

        /** Called once per game tick with delta time in seconds. */
        virtual void tick(float deltaTime) = 0;

        /** Shut down the vision source and release resources. */
        virtual void shutdown() = 0;

        /** Clear all tracked darts and reset the board state. */
        virtual void resetDarts() = 0;
        virtual void recordMiss() {}
        virtual void setCollectionOnly(bool) {}

        /**
         * Copy the latest inference heatmap (row-major, values in [0, 1]) out
         * of the vision source. Returns false if the source doesn't produce a
         * heatmap (e.g. the sim) or no inference has run yet.
         */
        virtual bool getLatestHeatmap(std::vector<float>& out,
                                      uint32_t& width, uint32_t& height) const
        {
            (void)out; (void)width; (void)height;
            return false;
        }

        /**
         * True if the source is still bringing itself up (e.g. the
         * TensorRT source is building / loading its FP16 engine). When
         * true, the main loop should render a loading screen instead of
         * the normal UI.
         *
         * Default: false — sources that come up synchronously never
         * report an "initializing" state.
         */
        virtual bool isInitializing() const { return false; }

        /**
         * True if the source's init failed permanently. The loading
         * screen should stay visible in this state and render the error
         * (from getInitStatus) until the user closes the window.
         *
         * Default: false — sources that come up synchronously can't
         * fail.
         */
        virtual bool isFailed() const { return false; }

        /**
         * Fractional init progress in [0, 1]. Only meaningful while
         * isInitializing() is true. Monotonic — never moves backward.
         * Default: 1.0 (ready).
         */
        virtual float getInitProgress() const { return 1.0f; }

        /**
         * Raw "still doing something" iteration counter. Increments while
         * a long-running internal step is grinding away (e.g. TRT
         * timing tactics). Loading screens display it next to the
         * progress bar so the user can tell the program isn't hung.
         *
         * Default: 0 — sources that come up instantly have no
         * iterations to report.
         */
        virtual uint64_t getInitIteration() const { return 0; }

        /**
         * Short human-readable status for the loading screen
         * (e.g. "Timing CUDA tactics"). May change mid-init as
         * sub-phases start.
         */
        virtual std::string getInitStatus() const { return {}; }

        /**
         * Short human-readable runtime status describing the current
         * detection state — e.g. "Detecting", "Detecting (entering 1/2)",
         * "Removing (clear 5/10)". Sources that don't have a state
         * machine return an empty string and the UI hides the line.
         */
        virtual std::string getDetectionStatus() const { return {}; }

        /**
         * Health of the link to a remote inference server. Only the network
         * source has one; everything else is doing its own inference, so the
         * default says so and the UI hides the indicator.
         */
        virtual VisionLinkState getLinkState() const { return VisionLinkState::NotApplicable; }

        /** One line of detail to sit beside the indicator. */
        virtual std::string getLinkDetail() const { return {}; }

        /**
         * Ask for a capture of the frames currently being scored.
         *
         * Returns false when this source has nothing remote to ask, in which
         * case the caller saves locally instead. The remote path exists because
         * the server holds the exact frames the model saw — the client has
         * already moved on to a later set by the time a button press lands.
         */
        virtual bool markMissed(const DartPreview&) { return false; }
        virtual bool requestCapture() { return false; }

        /**
         * Result of the last remote capture, once, or empty if none has
         * arrived. Polled by the UI because the answer comes back over a socket
         * rather than from the call that asked for it.
         */
        virtual std::string consumeCaptureResult() { return {}; }

        /** Set callbacks for dart events. Pass nullptr to disconnect. */
        void setCallbacks(DartLandedCallback onDartLanded,
                          DartPositionCallback onDartPositionCalculated,
                          DartsCollectedCallback onDartsCollected)
        {
            m_onDartsCollected = std::move(onDartsCollected);
            m_onDartLanded = std::move(onDartLanded);
            m_onDartPositionCalculated = std::move(onDartPositionCalculated);
        }

    protected:
        DartsCollectedCallback m_onDartsCollected;
        DartLandedCallback m_onDartLanded;
        DartPositionCallback m_onDartPositionCalculated;
};

// Local and network inference both deliver complete results on the game thread.
class CameraVisionSource : public VisionSource
{
public:
    void resetDarts() final
    {
        m_pendingMisses.store(0);
        m_detections.requestReset();
    }

    void recordMiss() final { ++m_pendingMisses; }
    void setCollectionOnly(bool enabled) final { m_detections.setCollectionOnly(enabled); }

    void tick(float) final
    {
        const auto frame = m_detections.take();
        for(const auto& dart : frame.darts)
        {
            if(m_onDartLanded) m_onDartLanded();
            if(m_onDartPositionCalculated) m_onDartPositionCalculated(dart.angle, dart.normalizedRadius);
        }
        if(frame.collected && m_onDartsCollected) m_onDartsCollected();
    }

protected:
    std::atomic<unsigned> m_pendingMisses{0};
    DetectionQueue m_detections;
};

typedef std::shared_ptr<VisionSource> VisionSourcePtr;

#endif // VISION_SOURCE_HPP
