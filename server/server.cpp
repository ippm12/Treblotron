/**
 * server.cpp
 *
 * Accept loop, client session, and the offline selftest/replay modes.
 *
 * Threading: the model build runs on f_buildThread so the listener can come up
 * immediately. A live session then runs on two threads — a reader that drains
 * the socket into a one-slot newest-wins mailbox, and the accept thread, which
 * does the inference. Splitting them is what lets the client keep streaming
 * fresh frames while a cycle is still running; a single thread parked in
 * inference cannot drain, so the client would be stuck holding a spent credit
 * and the next set scored would be as old as the slowest cycle.
 *
 * Only one client is served at a time, so the detector itself needs no locking.
 * SessionState carries what the two threads share, including a mutex around
 * sends because both of them write to the socket.
 */

#include "server/server.hpp"
#include "dart/dart_board_geometry.hpp"
#include <cstdio>
#include "detect/inference_capture.hpp"
#include <deque>
#include "detect/wire_calibration.hpp"
#include "net/dart_protocol.hpp"
#include "net/net_socket.hpp"

#include <opencv2/core.hpp>
#include <opencv2/core/utility.hpp>   // cv::parallel_for_
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>

#include <algorithm>
#include <array>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <map>
#include <mutex>
#include <sstream>
#include <thread>


namespace
{
    DartServerConfig f_config;
    DartDetector     f_detector;
    NetListener      f_listener;

    std::thread            f_buildThread;
    std::atomic<bool>      f_buildAbort{false};
    std::atomic<DartInitState> f_buildState{DartInitState::Building};
    std::atomic<float>     f_buildProgress{0.0f};
    std::atomic<uint64_t>  f_buildIteration{0};
    std::mutex             f_buildStatusMutex;
    std::string            f_buildStatus = "Starting";

    /** How often to re-send InitProgress to a client waiting on the build. */
    constexpr int BUILD_POLL_MS = 250;

    /** Accept wakes up this often so runServer can notice `stop`. */
    constexpr int ACCEPT_POLL_MS = 250;

    /**
     * How finely a live session slices its wait on the client. Also the worst
     * case a second client waits to be told the server is busy. Short enough to
     * feel immediate, long enough that an idle session costs nothing.
     */
    constexpr int BUSY_POLL_MS = 100;

    /**
     * Kernel socket buffer size. Comfortably larger than a three-camera JPEG
     * set (~270 KB at 720p) so a full set can land while inference is running.
     * Windows defaults to 64 KB, which would break the overlap outright.
     */
    constexpr int SOCKET_BUFFER_BYTES = 4 * 1024 * 1024;

    /**
     * How many times --replay feeds one still capture through the detector.
     *
     * A board holds at most three darts and each needs a few identical passes
     * to clear the confirm streak, so this is that budget plus room for the
     * passes that find nothing. It is a ceiling, not a target — the loop stops
     * as soon as three darts are found.
     */
    constexpr uint32_t REPLAY_MAX_PASSES  = 24;
    constexpr uint32_t MAX_REPLAY_DARTS   = 3;


    void setBuildStatus(const std::string& s)
    {
        std::lock_guard<std::mutex> lock(f_buildStatusMutex);
        f_buildStatus = s;
    }

    std::string buildStatus()
    {
        std::lock_guard<std::mutex> lock(f_buildStatusMutex);
        return f_buildStatus;
    }


    DartDetectorConfig detectorConfig()
    {
        DartDetectorConfig dc;
        dc.modelDir           = f_config.modelDir;
        dc.enableHandFilter   = f_config.enableHandFilter;
        dc.tuning             = f_config.settings.tuning;
        return dc;
    }


    void buildThreadMain()
    {
        auto onProgress = [](float pct, uint64_t iter, const std::string& phase)
        {
            // Monotonic — never let a phase regress the client's bar.
            const float prev = f_buildProgress.load(std::memory_order_relaxed);
            if(pct > prev) f_buildProgress.store(pct, std::memory_order_release);
            if(iter) f_buildIteration.store(iter, std::memory_order_relaxed);
            if(!phase.empty()) setBuildStatus(phase);
        };

        const Status stat = f_detector.build(detectorConfig(), onProgress, f_buildAbort);
        if(IS_STATUS_NOT_OK(stat))
        {
            setBuildStatus("Failed: could not load models");
            f_buildState.store(DartInitState::Failed, std::memory_order_release);
            LOG_ERROR(SERVER_LOG_ID, "model build failed — clients will be told to give up");
            return;
        }

        f_buildProgress.store(1.0f, std::memory_order_release);
        setBuildStatus("Ready");
        f_buildState.store(DartInitState::Ready, std::memory_order_release);
        LOG_INFO(SERVER_LOG_ID, "models ready on {} — accepting frames",
                 f_detector.backendName());
    }


    bool sendInitProgress(NetSocket& sock)
    {
        DartInitProgress msg;
        msg.progress  = f_buildProgress.load(std::memory_order_acquire);
        msg.state     = f_buildState.load(std::memory_order_acquire);
        msg.iteration = f_buildIteration.load(std::memory_order_relaxed);
        msg.status    = buildStatus();
        return dartSendInitProgress(sock, msg);
    }


    /**
     * Install the client's wire points into the local calibration state. Runs
     * them through addWirePoint() so the homography fit and the remap-table
     * bake are the same code the client would have used.
     */
    bool installCalibration(const DartHello& hello)
    {
        initializeWireCalibration();
        if(hello.alignment)
        {
            if(hello.cameraCount!=3 || hello.nativeWidth!=1280 || hello.nativeHeight!=720 ||
               !hello.wirePointsXY.empty()) return false;
            board::Models models;
            for(unsigned i=0; i<3; ++i)
            {
                const auto& values=(*hello.alignment)[i];
                std::copy_n(values.data(),9,models[i].A.val);
                models[i].k=values[9];
            }
            try { activateBoardAlignment(models,board::prepare(models)); }
            catch(const std::exception& e)
            {
                LOG_WARNING(SERVER_LOG_ID,"Invalid board calibration: {}",e.what());
                return false;
            }
            return true;
        }
        selectWireCalibration();

        uint32_t calibrated = 0;
        for(uint32_t cam = 0; cam < EXPECTED_CAMERA_COUNT; cam++)
        {
            clearWirePoints(cam);
            if(cam >= hello.wirePointsXY.size()) continue;

            const std::vector<float>& pts = hello.wirePointsXY[cam];
            if(pts.size() % 2 != 0)
            {
                LOG_ERROR(SERVER_LOG_ID, "camera {} sent an odd number of point floats ({})",
                          cam, pts.size());
                return false;
            }
            for(size_t i = 0; i + 1 < pts.size(); i += 2)
            {
                addWirePoint(cam, pts[i], pts[i + 1]);
            }
            if(isCameraCalibrated(cam)) calibrated++;
        }

        LOG_INFO(SERVER_LOG_ID, "installed client calibration: {}/{} cameras calibrated",
                 calibrated, EXPECTED_CAMERA_COUNT);
        return calibrated > 0;
    }


    /**
     * Fabricate a plausible 40-point wire calibration for every camera so the
     * selftest can run the warp stages without a real rig. Mirrors the ring
     * geometry wire_calibration.cpp uses for its template points, laid out
     * around the centre of a 1280x720 frame — the resulting homography is a
     * near-similarity, which is all the pipeline needs to execute.
     */
    void installSyntheticCalibration()
    {
        constexpr double PI = 3.14159265358979323846;
        constexpr float  WIRE_START_ANGLE_DEG = 279.0f;
        constexpr float  SEGMENT_ANGLE_DEG    = 18.0f;
        constexpr float  RING_RATIOS[2]       = {WIRE_TRIPLE_RADIUS_RATIO, 1.000f};
        constexpr uint32_t POINTS_PER_RING    = WIRE_POINTS_PER_CAMERA / 2;
        constexpr float  CX = 640.0f, CY = 360.0f, R = 300.0f;

        for(uint32_t cam = 0; cam < EXPECTED_CAMERA_COUNT; cam++)
        {
            clearWirePoints(cam);
            for(uint32_t ring = 0; ring < 2; ring++)
            {
                for(uint32_t i = 0; i < POINTS_PER_RING; i++)
                {
                    const float deg = WIRE_START_ANGLE_DEG
                                    + static_cast<float>(i) * SEGMENT_ANGLE_DEG;
                    const float rad = deg * static_cast<float>(PI) / 180.0f;
                    const float rr  = R * RING_RATIOS[ring];
                    addWirePoint(cam, CX + rr * std::cos(rad), CY + rr * std::sin(rad));
                }
            }
        }
    }


    /**
     * Decode the client's JPEGs into native-resolution RGB Mats.
     *
     * The three cameras decode concurrently. Done serially this was roughly
     * 15 ms of a ~36 ms cycle — the largest single cost left after the GPU made
     * inference cheap. The decodes are completely independent, so they map
     * straight onto OpenCV's existing thread pool with no extra machinery and
     * no per-cycle thread creation.
     *
     * OpenCV 4.11+ decodes directly to RGB. Older JetPack installations use
     * IMREAD_COLOR followed by BGR-to-RGB conversion to preserve model inputs.
     */
    bool decodeFrames(const DartFrames& msg,
                      std::array<cv::Mat, EXPECTED_CAMERA_COUNT>& out)
    {
        std::array<bool, EXPECTED_CAMERA_COUNT> decoded{};

        cv::parallel_for_(cv::Range(0, static_cast<int>(EXPECTED_CAMERA_COUNT)),
            [&](const cv::Range& range)
            {
                for(int i = range.start; i < range.end; i++)
                {
                    const size_t cam = static_cast<size_t>(i);
                    out[cam] = cv::Mat();
                    if(cam >= msg.jpegs.size() || msg.jpegs[cam].empty()) continue;

#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && CV_VERSION_MINOR >= 11)
                    out[cam] = cv::imdecode(msg.jpegs[cam], cv::IMREAD_COLOR_RGB);
#else
                    // JetPack's system OpenCV predates direct RGB decoding.
                    out[cam] = cv::imdecode(msg.jpegs[cam], cv::IMREAD_COLOR);
                    if(!out[cam].empty()) cv::cvtColor(out[cam], out[cam], cv::COLOR_BGR2RGB);
#endif
                    if(out[cam].empty())
                    {
                        LOG_WARNING(SERVER_LOG_ID,
                                    "camera {} sent an undecodable JPEG ({} bytes)",
                                    cam, msg.jpegs[cam].size());
                        continue;
                    }
                    decoded[cam] = true;
                }
            });

        for(bool d : decoded)
        {
            if(d) return true;
        }
        return false;
    }


    bool sendHeatmapIfWanted(NetSocket& sock, bool wanted, std::mutex& sendMutex)
    {
        if(!wanted || !f_config.allowHeatmap) return true;

        std::vector<float> heat;
        uint32_t w = 0, h = 0;
        if(!f_detector.latestHeatmap(heat, w, h)) return true;

        DartHeatmapMsg msg;
        msg.width  = w;
        msg.height = h;
        msg.values.resize(heat.size());
        for(size_t i = 0; i < heat.size(); i++)
        {
            // Quantize [0,1] to a byte — 1/255 resolution is far finer than
            // the overlay can show, and it keeps this at ~127 KB instead of
            // ~500 KB per cycle.
            const float v = std::clamp(heat[i], 0.0f, 1.0f);
            msg.values[i] = static_cast<uint8_t>(v * 255.0f + 0.5f);
        }
        std::lock_guard<std::mutex> lock(sendMutex);
        return dartSendHeatmap(sock, msg);
    }


    /**
     * Shared between a session's reader thread and its inference loop.
     *
     * `latest` is a one-slot mailbox, not a queue: a set that arrives while an
     * older one is still waiting simply overwrites it. Dropping the stale set
     * is the whole point — the newest frames are the only ones worth scoring,
     * and keeping a backlog would just push detection further into the past.
     */
    struct SessionState
    {
        std::mutex              mutex;
        std::condition_variable frameReady;
        DartFrames              latest;
        // Keep the original encoded triples for recent previews. Late marks
        // fail explicitly if their sequence has already expired.
        std::deque<DartFrames> previews;
        std::mutex previewsMutex;
        bool                    hasFrame = false;
        uint64_t                dropped  = 0;   // overwritten before being scored

        /** Set by either thread when the link is finished with. */
        std::atomic<bool> linkDown{false};

        /** Applied by the inference loop, so a reset can't land mid-run(). */
        std::atomic<bool> resetPending{false};

        /**
         * Serviced by the inference loop right after a cycle, so the frames
         * written are the ones just scored — not whatever happens to be in
         * flight when the request arrives.
         */
        std::atomic<bool> savePending{false};

        /**
         * Latest settings the client sent, waiting to be applied.
         *
         * Handed over rather than applied on the reader thread for the same
         * reason as the reset above: the inference loop owns when the detector
         * changes underneath it. Newest-wins, like the frame slot — holding a
         * client to an intermediate value it has already moved off is worse
         * than skipping it.
         */
        std::mutex         settingsMutex;
        DartVisionSettings pendingSettings;
        std::atomic<bool>  settingsPending{false};

        /** Both threads write to the socket, so every send takes this. */
        std::mutex sendMutex;
    };


    /**
     * Drains the socket for the lifetime of a session.
     *
     * Re-credits the client the instant a frame set comes off the wire, rather
     * than when inference finishes with it. That is what keeps the client
     * streaming fresh data continuously instead of sitting on a spent credit
     * while a long cycle runs.
     */
    void readerMain(NetSocket& sock, SessionState& st, const std::atomic<bool>& stop,
                    const std::string& peer, int readTimeoutMs)
    {
        auto sendCredit = [&]() -> bool
        {
            std::lock_guard<std::mutex> lock(st.sendMutex);
            return dartSendWantFrames(sock, 1);
        };

        if(!sendCredit())
        {
            st.linkDown = true;
            st.frameReady.notify_all();
            return;
        }

        DartMsgHeader        header;
        std::vector<uint8_t> payload;
        auto lastHeard = std::chrono::steady_clock::now();

        while(!stop.load(std::memory_order_acquire) && !st.linkDown.load(std::memory_order_acquire))
        {
            if(!sock.waitReadable(BUSY_POLL_MS))
            {
                const auto idleMs = std::chrono::duration_cast<std::chrono::milliseconds>(
                    std::chrono::steady_clock::now() - lastHeard).count();
                if(idleMs >= readTimeoutMs)
                {
                    // A client that lost power or dropped off Wi-Fi never sends
                    // a FIN, so silence is the only signal we get.
                    LOG_WARNING(SERVER_LOG_ID,
                                "client {} went silent for {} s — dropping the session",
                                peer, idleMs / 1000);
                    break;
                }
                continue;
            }

            if(!dartRecvHeader(sock, header) || !dartRecvPayload(sock, header, payload))
            {
                break;   // client went away
            }
            lastHeard = std::chrono::steady_clock::now();

            switch(static_cast<DartMsg>(header.type))
            {
                case DartMsg::Frames:
                {
                    DartFrames msg;
                    if(!dartParseFrames(payload, msg))
                    {
                        LOG_ERROR(SERVER_LOG_ID, "malformed Frames from {}", peer);
                        st.linkDown = true;
                        st.frameReady.notify_all();
                        return;
                    }

                    {
                        std::lock_guard<std::mutex> lock(st.mutex);
                        if(st.hasFrame) st.dropped++;   // newest wins
                        st.latest   = std::move(msg);
                        st.hasFrame = true;
                    }
                    st.frameReady.notify_one();

                    // Credit immediately: keep the client sending.
                    if(!sendCredit()) { st.linkDown = true; st.frameReady.notify_all(); return; }
                    break;
                }

                case DartMsg::MarkMissed:
                {
                    uint32_t sequence;
                    if(!dartParseMarkMissed(payload, sequence))
                    {
                        st.linkDown = true;
                        st.frameReady.notify_all();
                        return;
                    }
                    DartFrames original;
                    {
                        std::lock_guard<std::mutex> lock(st.previewsMutex);
                        for(const auto& frame : st.previews)
                            if(frame.sequence==sequence) { original=frame; break; }
                    }
                    DartCaptureSaved saved;
                    saved.message = "Preview expired. Mark a current frame.";
                    CameraImages decoded;
                    if(!original.jpegs.empty() && decodeFrames(original,decoded))
                        saved.message = saveInferenceCapture(decoded,captureCameraTransforms(),
                            f_config.captureDir,sequence,true,saved.ok);
                    std::lock_guard<std::mutex> lock(st.sendMutex);
                    if(!dartSendCaptureSaved(sock,saved))
                    {
                        st.linkDown = true;
                        st.frameReady.notify_all();
                        return;
                    }
                    break;
                }
                case DartMsg::Reset:
                    LOG_INFO(SERVER_LOG_ID, "client {} requested a board reset", peer);
                    st.resetPending.store(true, std::memory_order_release);
                    break;

                case DartMsg::SaveCapture:
                    LOG_INFO(SERVER_LOG_ID, "client {} requested a capture", peer);
                    st.savePending.store(true, std::memory_order_release);
                    break;

                case DartMsg::Settings:
                {
                    DartVisionSettings settings;
                    if(!dartParseSettings(payload, settings))
                    {
                        LOG_ERROR(SERVER_LOG_ID, "malformed Settings from {}", peer);
                        st.linkDown = true;
                        st.frameReady.notify_all();
                        return;
                    }
                    {
                        std::lock_guard<std::mutex> lock(st.settingsMutex);
                        st.pendingSettings = settings;
                    }
                    st.settingsPending.store(true, std::memory_order_release);
                    LOG_INFO(SERVER_LOG_ID, "client {} set: {}", peer,
                             describeVisionSettings(settings));
                    break;
                }

                case DartMsg::Bye:
                    LOG_INFO(SERVER_LOG_ID, "client {} said goodbye", peer);
                    st.linkDown = true;
                    st.frameReady.notify_all();
                    return;

                default:
                    LOG_WARNING(SERVER_LOG_ID, "ignoring unexpected message {} from {}",
                                header.type, peer);
                    break;
            }
        }

        st.linkDown = true;
        st.frameReady.notify_all();
    }


    /**
     * Tell a client arriving mid-session to come back later, and close.
     *
     * Its Hello is read first rather than replying blind: closing a socket with
     * unread data queued makes the stack send an RST, which can discard the
     * reply we just wrote. Draining it first means the client reliably sees the
     * Busy answer instead of a connection reset it would have to guess about.
     */
    void rejectBusy(NetSocket sock, const std::string& activePeer)
    {
        const std::string peer = sock.peerName();

        sock.setReadTimeout(1000);
        DartMsgHeader        header;
        std::vector<uint8_t> payload;
        if(dartRecvHeader(sock, header))
        {
            dartRecvPayload(sock, header, payload);
        }

        DartHelloAck ack;
        ack.status  = DartHandshake::Busy;
        ack.message = "server is already serving " + activePeer;
        dartSendHelloAck(sock, ack);

        LOG_INFO(SERVER_LOG_ID, "turned away {} — busy with {}", peer, activePeer);
    }


    /**
     * Serve one connected client until it disconnects or errors out.
     *
     * `resume` keeps the detector's board state instead of clearing it, for a
     * client reconnecting inside the grace window.
     */
    void runSession(NetSocket sock, const std::atomic<bool>& stop, bool resume)
    {
        const std::string peer = sock.peerName();
        LOG_INFO(SERVER_LOG_ID, "client connected from {}{}", peer,
                 resume ? " (resuming, board state kept)" : "");

        sock.setNoDelay(true);
        sock.setReadTimeout(f_config.readTimeoutMs);
        // Room for the whole in-flight frame set. The client pushes set N+1
        // while we are inferring on set N and not reading the socket, so if it
        // does not fit here the client stalls mid-send and we lose the overlap
        // the early credit grant exists to create.
        sock.setBufferSizes(SOCKET_BUFFER_BYTES, SOCKET_BUFFER_BYTES);

        DartMsgHeader        header;
        std::vector<uint8_t> payload;

        // ---- Handshake --------------------------------------------------
        if(!dartRecvHeader(sock, header) || !dartRecvPayload(sock, header, payload))
        {
            LOG_WARNING(SERVER_LOG_ID, "client {} disconnected before Hello", peer);
            return;
        }
        if(static_cast<DartMsg>(header.type) != DartMsg::Hello)
        {
            LOG_ERROR(SERVER_LOG_ID, "client {} sent message {} before Hello",
                      peer, header.type);
            return;
        }

        DartHello hello;
        if(!dartParseHello(payload, hello))
        {
            LOG_ERROR(SERVER_LOG_ID, "client {} sent a malformed Hello", peer);
            return;
        }

        DartHelloAck ack;
        if(hello.protocolVersion != DART_PROTOCOL_VERSION)
        {
            ack.status = DartHandshake::Rejected;
            ack.message  = "protocol version mismatch: server speaks "
                         + std::to_string(DART_PROTOCOL_VERSION)
                         + ", client speaks " + std::to_string(hello.protocolVersion);
            LOG_ERROR(SERVER_LOG_ID, "{}", ack.message);
            dartSendHelloAck(sock, ack);
            return;
        }
        if(!installCalibration(hello))
        {
            ack.status = DartHandshake::Rejected;
            ack.message  = "no camera was fully calibrated — run the calibration screen "
                           "on the client first";
            LOG_ERROR(SERVER_LOG_ID, "{}", ack.message);
            dartSendHelloAck(sock, ack);
            return;
        }

        ack.status      = DartHandshake::Accepted;
        ack.maxInFlight = 1;
        ack.message     = "ok";
        if(!dartSendHelloAck(sock, ack)) return;

        LOG_INFO(SERVER_LOG_ID, "client {} accepted: {} cameras at {}x{}, heatmap={}",
                 peer, hello.cameraCount, hello.nativeWidth, hello.nativeHeight,
                 hello.wantHeatmap ? "on" : "off");

        // ---- Wait for the models, keeping the client's loading screen fed --
        while(!stop.load(std::memory_order_acquire))
        {
            const DartInitState state = f_buildState.load(std::memory_order_acquire);
            if(!sendInitProgress(sock)) return;
            if(state == DartInitState::Ready)  break;
            if(state == DartInitState::Failed) return;  // client shows the error and stops
            std::this_thread::sleep_for(std::chrono::milliseconds(BUILD_POLL_MS));
        }

        // Fresh client, fresh board — otherwise a new client would inherit the
        // darts confirmed during someone else's session. A reconnect inside
        // the grace window deliberately keeps them: a Wi-Fi blip mid-turn
        // shouldn't cost the player darts they already threw.
        if(!resume) f_detector.reset();
        else f_detector.interruptStream();

        // Back to the command-line defaults for every new session. The client
        // states its own preferences within a millisecond or two of here, but
        // until it does, a fresh board should be running on what this server
        // was told to run on — not on whatever the last client left behind.
        f_detector.applyTuning(f_config.settings.tuning);

        // ---- Frame loop ---------------------------------------------------
        //
        // A reader thread owns the socket's read side and drains it
        // continuously, keeping only the newest complete frame set. Inference
        // runs here and takes whatever is newest when it becomes free.
        //
        // Simply granting the next credit early is not enough. That bounds the
        // pipeline but not the staleness: with one set queued, a cycle that
        // runs long leaves the client holding no credit and unable to refresh
        // the set already waiting, so what we score next was captured when the
        // slow cycle *started*. Staleness ends up bounded by the worst cycle
        // time, which is backwards.
        //
        // Re-crediting the moment a set comes off the wire fixes that: the
        // client streams continuously at link rate, the slot keeps being
        // overwritten with fresher data, and inference always picks up the
        // newest thing that has arrived. Staleness is bounded by one transfer,
        // regardless of how long any individual cycle takes. Credits still cap
        // the wire to one set in flight, so nothing queues up in the network.
        SessionState st;
        std::thread reader(readerMain, std::ref(sock), std::ref(st),
                           std::ref(stop), std::cref(peer), f_config.readTimeoutMs);

        std::array<cv::Mat, EXPECTED_CAMERA_COUNT> frames;
        DartDetectorResult result;
        std::chrono::steady_clock::time_point nextPreview{};
        uint64_t cycles = 0;

        // Session-scoped rather than written back into f_config: a client's
        // preferences belong to that client. Leaving them behind would have the
        // next board silently inherit them, and would make the server's own
        // command line mean something different after the first connection.
        bool captureOnDetect = f_config.settings.captureOnDetect;

        while(!stop.load(std::memory_order_acquire))
        {
            // Turn away anyone trying to connect while we are busy.
            NetSocket extra = f_listener.accept(0);
            if(extra.isOpen()) rejectBusy(std::move(extra), peer);

            DartFrames msg;
            uint64_t   skipped = 0;
            {
                std::unique_lock<std::mutex> lock(st.mutex);
                st.frameReady.wait_for(lock, std::chrono::milliseconds(BUSY_POLL_MS),
                                       [&]{ return st.hasFrame || st.linkDown; });
                if(st.linkDown) break;
                if(!st.hasFrame) continue;   // nothing yet — go poll the listener again

                msg          = std::move(st.latest);
                st.hasFrame  = false;
                skipped      = st.dropped;
                st.dropped   = 0;
            }

            if(st.resetPending.exchange(false, std::memory_order_acq_rel))
            {
                // Applied here rather than on the reader thread so it can never
                // land in the middle of a run().
                f_detector.reset();
            }

            if(st.settingsPending.exchange(false, std::memory_order_acq_rel))
            {
                DartVisionSettings settings;
                {
                    std::lock_guard<std::mutex> lock(st.settingsMutex);
                    settings = st.pendingSettings;
                }
                f_detector.applyTuning(settings.tuning);
                captureOnDetect = settings.captureOnDetect;
            }

            const auto t0 = std::chrono::steady_clock::now();

            DartDetectionMsg reply;
            reply.sequence = msg.sequence;

            decodeFrames(msg, frames);
            const auto tDecoded   = std::chrono::steady_clock::now();

            const bool detected = f_detector.run(frames, nullptr, result);
            if(detected)
            {
                reply.status     = result.status;
                reply.darts = result.newDarts;
                for(const DartDetection& d : reply.darts)
                {
                    LOG_INFO(SERVER_LOG_ID, "dart: angle={:.1f} r={:.3f}",
                             d.angle, d.normalizedRadius);
                }
            }
            else
            {
                // A dropped frame emits no collection. Keep the detector's
                // latched level for older clients that infer the event.
                reply.status     = "no usable frames";
            }
            reply.boardClear = f_detector.isBoardClear();
            reply.collected = detected && result.collected;

            {
                std::lock_guard<std::mutex> sendLock(st.sendMutex);
                if(!dartSendDetection(sock, reply)) break;
            }
            if(detected && msg.previewCamera && f_config.allowHeatmap && t0 >= nextPreview)
            {
                // Bound preview bandwidth while detection keeps its full cadence.
                nextPreview = t0 + std::chrono::milliseconds(100);
                DartPreview preview;
                if(f_detector.makePreview(frames, msg.sequence, *msg.previewCamera, preview))
                {
                    std::lock_guard<std::mutex> lock(st.sendMutex);
                    {
                        std::lock_guard<std::mutex> history(st.previewsMutex);
                        if(st.previews.size()==8) st.previews.pop_front();
                        st.previews.push_back(std::move(msg));
                    }
                    if(!dartSendPreview(sock, preview)) break;
                }
            }
            if(!sendHeatmapIfWanted(sock, hello.wantHeatmap, st.sendMutex)) break;

            // Auto-capture on a confirmed dart. Uses the same path as a manual
            // request, so it writes the very frames the detection was made on
            // rather than whatever arrives after someone notices a bad score.
            if(detected && captureOnDetect && !result.newDarts.empty())
            {
                bool autoOk = false;
                const std::string where = saveInferenceCapture(frames,captureCameraTransforms(),f_config.captureDir,reply.sequence,false,autoOk);
                if(!autoOk) LOG_ERROR(SERVER_LOG_ID, "Automatic capture failed: {}", where);
                if(autoOk)
                {
                    LOG_INFO(SERVER_LOG_ID, "capture-on-detect: {} (angle={:.1f} r={:.3f})",
                             where, result.newDarts.front().angle,
                             result.newDarts.front().normalizedRadius);
                }
            }

            if(st.savePending.exchange(false, std::memory_order_acq_rel))
            {
                DartCaptureSaved saved;
                saved.message = saveInferenceCapture(frames,captureCameraTransforms(),f_config.captureDir,reply.sequence,false,saved.ok);
                std::lock_guard<std::mutex> sendLock(st.sendMutex);
                if(!dartSendCaptureSaved(sock, saved)) break;
            }

            // Reported per stage: "is the pipeline fast enough" is a question
            // about where the time actually goes, and a single total invites
            // guessing.
            const auto now      = std::chrono::steady_clock::now();
            const auto decodeUs = std::chrono::duration_cast<std::chrono::microseconds>(
                tDecoded - t0).count();
            const auto totalUs  = std::chrono::duration_cast<std::chrono::microseconds>(
                now - t0).count();
            if(++cycles % 30 == 0)
            {
                LOG_INFO(SERVER_LOG_ID,
                         "cycle {}: {:.1f} ms total = {:.1f} decode + {:.1f} detect+reply "
                         "({:.1f} Hz), {} newer set(s) skipped — {}",
                         cycles, totalUs / 1000.0, decodeUs / 1000.0,
                         (totalUs - decodeUs) / 1000.0,
                         totalUs > 0 ? 1e6 / static_cast<double>(totalUs) : 0.0,
                         skipped, reply.status);
            }
        }

        st.linkDown = true;
        st.frameReady.notify_all();
        sock.close();          // unblocks the reader if it is parked in recv
        if(reader.joinable()) reader.join();

        LOG_INFO(SERVER_LOG_ID, "client {} disconnected after {} cycles", peer, cycles);
    }
}


// ============================================================================
// Lifecycle
// ============================================================================

Status initializeServerModule(const DartServerConfig& config)
{
    f_config = config;

    if(IS_STATUS_NOT_OK(f_listener.listen(config.port)))
    {
        LOG_CRITICAL(SERVER_LOG_ID, "could not listen on port {}", config.port);
        return STATUS_ERROR_GENERIC;
    }

    // Models load in the background so a client connecting during a first-run
    // engine build gets a progress bar instead of a refused connection.
    f_buildState.store(DartInitState::Building, std::memory_order_release);
    setBuildStatus("Loading models");
    f_buildThread = std::thread(buildThreadMain);

    LOG_INFO(SERVER_LOG_ID, "server listening on port {}, models from {}",
             config.port, config.modelDir);
    return STATUS_OK;
}


void runServer(const std::atomic<bool>& stop)
{
    // Board state is held briefly after a session ends so the same machine can
    // reconnect and carry on mid-turn. Tracked by address, not by socket: the
    // port changes on every reconnect, the machine does not.
    std::string lastPeer;
    std::chrono::steady_clock::time_point endedAt{};
    bool graceHeld = false;

    auto graceRemainingMs = [&]() -> long long
    {
        return f_config.reconnectGraceMs
             - std::chrono::duration_cast<std::chrono::milliseconds>(
                   std::chrono::steady_clock::now() - endedAt).count();
    };

    while(!stop.load(std::memory_order_acquire))
    {
        NetSocket client = f_listener.accept(ACCEPT_POLL_MS);

        if(!client.isOpen())
        {
            // Poll timeout. Expire a stale grace window here rather than on the
            // next connect, so the board doesn't silently keep old darts for an
            // arbitrarily long time waiting for someone to show up.
            if(graceHeld && graceRemainingMs() <= 0)
            {
                LOG_INFO(SERVER_LOG_ID,
                         "{} did not return within {} s — clearing the board",
                         lastPeer, f_config.reconnectGraceMs / 1000);
                f_detector.reset();
                graceHeld = false;
            }
            continue;
        }

        const std::string peer = client.peerAddress();
        const bool resume = graceHeld && !peer.empty() && peer == lastPeer
                         && graceRemainingMs() > 0;

        runSession(std::move(client), stop, resume);

        lastPeer  = peer;
        endedAt   = std::chrono::steady_clock::now();
        graceHeld = true;
    }
}


void shutdownServerModule()
{
    f_buildAbort.store(true, std::memory_order_release);
    if(f_buildThread.joinable()) f_buildThread.join();

    f_listener.close();
    f_detector.shutdown();
    shutdownWireCalibration();
    LOG_INFO(SERVER_LOG_ID, "server shut down");
}


// ============================================================================
// Offline modes
// ============================================================================

Status runServerSelfTest(const DartServerConfig& config)
{
    f_config = config;

    LOG_INFO(SERVER_LOG_ID, "selftest: loading models from {}", config.modelDir);

    std::atomic<bool> noAbort{false};
    auto onProgress = [](float pct, uint64_t, const std::string& phase)
    {
        LOG_INFO(SERVER_LOG_ID, "  [{:3.0f}%] {}", pct * 100.0f, phase);
    };

    if(IS_STATUS_NOT_OK(f_detector.build(detectorConfig(), onProgress, noAbort)))
    {
        LOG_CRITICAL(SERVER_LOG_ID, "selftest FAILED: models did not load");
        return STATUS_ERROR_GENERIC;
    }

    // Run the whole pipeline, not just the loads. A synthetic calibration is
    // enough: the frames are noise, so the geometry is meaningless, but every
    // stage still executes — seg forward, mask, warp, 21-channel pack, AR
    // forward, decode, state machine. That is what actually catches a changed
    // model contract, which loading alone would not.
    LOG_INFO(SERVER_LOG_ID, "selftest: running on {}", f_detector.backendName());
    LOG_INFO(SERVER_LOG_ID, "selftest: models loaded, exercising the full pipeline");

    initializeWireCalibration();
    installSyntheticCalibration();

    std::array<cv::Mat, EXPECTED_CAMERA_COUNT> frames;
    for(auto& f : frames)
    {
        f.create(720, 1280, CV_8UC3);
        cv::randu(f, cv::Scalar::all(0), cv::Scalar::all(255));
    }

    DartDetectorResult result;
    constexpr int SELFTEST_CYCLES = 6;
    bool ran = false;
    bool completedInference = false;
    int64_t lastMs = 0;

    for(int i = 0; i < SELFTEST_CYCLES; i++)
    {
        const auto t0 = std::chrono::steady_clock::now();
        ran = f_detector.run(frames, nullptr, result);
        lastMs = std::chrono::duration_cast<std::chrono::milliseconds>(
            std::chrono::steady_clock::now() - t0).count();
        if(!ran) break;
        completedInference |= result.status.find("Detector loop")!=std::string::npos;
        LOG_INFO(SERVER_LOG_ID, "selftest: cycle {} took {} ms — {}", i + 1, lastMs, result.status);
    }

    if(!ran || !completedInference)
    {
        LOG_CRITICAL(SERVER_LOG_ID, "selftest FAILED: the pipeline did not complete a cycle");
        f_detector.shutdown();
        shutdownWireCalibration();
        return STATUS_ERROR_GENERIC;
    }

    LOG_INFO(SERVER_LOG_ID,
             "selftest PASSED — last synthetic cycle {} ms", lastMs);
    f_detector.shutdown();
    shutdownWireCalibration();
    return STATUS_OK;
}


Status runVisitReplay(const DartServerConfig& config, const std::string& input)
{
    std::ifstream in(input);
    std::string version;
    int visits=0;
    if(!(in>>version>>visits) || version!="TEMPORAL_V1" || visits<1) return STATUS_ERROR_GENERIC;
    f_config=config;
    auto cfg=detectorConfig();
    cfg.enableHandFilter=false;
    // Captures contain stable exposures only. Each is a fresh observation.
    cfg.tuning.confirmHoldMs=0;
    std::atomic<bool> abort{false};
    if(IS_STATUS_NOT_OK(f_detector.build(cfg,{},abort))) return STATUS_ERROR_GENERIC;
    initializeWireCalibration();
    bool ok=true;
    try
    {
        for(int v=0;v<visits;++v)
        {
            int frames=0;
            in>>frames;
            board::Models rig;
            for(auto& m:rig)
            {
                for(auto& x:m.A.val) in>>x;
                in>>m.k;
            }
            if(!in || frames<2) throw std::runtime_error("Invalid visit");
            activateBoardAlignment(rig,board::prepare(rig));
            f_detector.reset();
            for(int i=0;i<frames;++i)
            {
                CameraImages images;
                std::string id,path;
                in>>id;
                for(auto& frame:images)
                {
                    if(!(in>>std::quoted(path))) throw std::runtime_error("Missing path");
                    auto bgr=cv::imread(path,cv::IMREAD_COLOR);
                    if(bgr.size()!=cv::Size(1280,720)) throw std::runtime_error("Bad camera image");
                    cv::cvtColor(bgr,frame,cv::COLOR_BGR2RGB);
                }
                DartDetectorResult result;
                const auto start=std::chrono::steady_clock::now();
                if(!f_detector.run(images,nullptr,result)) throw std::runtime_error("Inference failed at "+id);
                const auto ms=std::chrono::duration<double,std::milli>(
                    std::chrono::steady_clock::now()-start).count();
                if(i==0 && result.status!="Empty reference saved")
                    throw std::runtime_error("Need temporal detector and empty frame");
                double x=0,y=0;
                if(!result.newDarts.empty())
                {
                    const auto& d=result.newDarts.front();
                    const double r=d.normalizedRadius*DartBoardGeometry::Template::DOUBLE_OUTER_PX;
                    x=360+r*std::cos(d.angle*CV_PI/180);
                    y=360+r*std::sin(d.angle*CV_PI/180);
                }
                std::printf("VISIT %s %zu %.6f %.6f %.3f\n",id.c_str(),result.newDarts.size(),x,y,ms);
                if(i>0)
                {
                    DartPreview preview;
                    if(!f_detector.makePreview(images,i,i%3,preview) || preview.heat.empty())
                        throw std::runtime_error("Missing debug preview");
                }
            }
        }
        std::string extra;
        if(in>>extra) throw std::runtime_error("Unexpected trailing data");
    }
    catch(const std::exception& e)
    {
        LOG_ERROR(SERVER_LOG_ID,"Visit replay failed: {}",e.what());
        ok=false;
    }
    f_detector.shutdown();
    shutdownWireCalibration();
    return ok ? STATUS_OK : STATUS_ERROR_GENERIC;
}

Status runServerReplay(const DartServerConfig& config,
                       const std::string& captureDir,
                       const std::string& calibrationPath)
{
    namespace fs = std::filesystem;
    f_config = config;

    initializeWireCalibration();
    if(IS_STATUS_NOT_OK(loadWireCalibration(calibrationPath)))
    {
        LOG_CRITICAL(SERVER_LOG_ID, "replay: could not load calibration from {}",
                     calibrationPath);
        return STATUS_ERROR_GENERIC;
    }

    uint32_t calibrated = 0;
    for(uint32_t cam = 0; cam < EXPECTED_CAMERA_COUNT; cam++)
    {
        if(isCameraCalibrated(cam)) calibrated++;
    }
    if(calibrated == 0)
    {
        LOG_CRITICAL(SERVER_LOG_ID, "replay: {} has no fully-calibrated camera",
                     calibrationPath);
        return STATUS_ERROR_GENERIC;
    }

    // Group the capture directory into {uuid} -> per-camera paths. The layout
    // is what saveAllCameraFrames() writes: {uuid}_cam0.png, _cam1, _cam2.
    std::map<std::string, std::array<std::string, EXPECTED_CAMERA_COUNT>> sets;
    std::error_code ec;
    for(const auto& entry : fs::directory_iterator(captureDir, ec))
    {
        if(ec) break;
        if(!entry.is_regular_file()) continue;

        const std::string stem = entry.path().stem().string();
        const size_t marker = stem.rfind("_cam");
        if(marker == std::string::npos || marker + 4 >= stem.size()) continue;

        const char camChar = stem[marker + 4];
        if(camChar < '0' || camChar >= static_cast<char>('0' + EXPECTED_CAMERA_COUNT)) continue;

        sets[stem.substr(0, marker)][static_cast<size_t>(camChar - '0')] =
            entry.path().string();
    }

    if(sets.empty())
    {
        LOG_CRITICAL(SERVER_LOG_ID, "replay: no {{uuid}}_camN.* files found in {}", captureDir);
        return STATUS_ERROR_GENERIC;
    }
    LOG_INFO(SERVER_LOG_ID, "replay: {} capture sets in {}", sets.size(), captureDir);

    std::atomic<bool> noAbort{false};
    auto onProgress = [](float pct, uint64_t, const std::string& phase)
    {
        LOG_INFO(SERVER_LOG_ID, "  [{:3.0f}%] {}", pct * 100.0f, phase);
    };

    // The hold gate rejects a dart that is still in flight, which a still image
    // cannot contain. Left at its live value it would just make every replay
    // wait 300 ms of wall clock per dart for no information.
    DartDetectorConfig replayConfig = detectorConfig();
    replayConfig.tuning.confirmHoldMs = 0;

    // A capture is one frozen instant, so there is no "what changed since the
    // last dart" for the conditioning to be built from. See the field's comment
    // — without this a three-dart capture replays as one dart.
    replayConfig.stillFrameConditioning = true;

    if(IS_STATUS_NOT_OK(f_detector.build(replayConfig, onProgress, noAbort)))
    {
        LOG_CRITICAL(SERVER_LOG_ID, "replay: models did not load");
        return STATUS_ERROR_GENERIC;
    }

    LOG_INFO(SERVER_LOG_ID, "replay: running on {}", f_detector.backendName());

    std::array<cv::Mat, EXPECTED_CAMERA_COUNT> frames;
    DartDetectorResult result;

    for(const auto& [uuid, paths] : sets)
    {
        uint32_t loaded = 0;
        for(uint32_t cam = 0; cam < EXPECTED_CAMERA_COUNT; cam++)
        {
            frames[cam] = cv::Mat();
            if(paths[cam].empty()) continue;
#if CV_VERSION_MAJOR > 4 || (CV_VERSION_MAJOR == 4 && CV_VERSION_MINOR >= 11)
            frames[cam] = cv::imread(paths[cam], cv::IMREAD_COLOR_RGB);
#else
            frames[cam] = cv::imread(paths[cam], cv::IMREAD_COLOR);
            if(!frames[cam].empty()) cv::cvtColor(frames[cam], frames[cam], cv::COLOR_BGR2RGB);
#endif
            if(frames[cam].empty()) continue;
            loaded++;
        }
        if(loaded == 0) continue;

        // Each set is an independent board, so it starts from an empty one.
        // Without this, darts confirmed in the previous capture stay in the
        // conditioning and the next capture is scored against someone else's
        // board.
        f_detector.reset();

        // A capture is one still frame of a board that may hold several darts,
        // and the detector finds at most one per cycle — it has to see the
        // first one, condition on it, and look again. Replaying a set once
        // therefore only ever reports the first dart, and never exercises the
        // conditioning channels at all, which is precisely the part of the
        // pipeline a replay is worth running to check.
        //
        // Repeat until a pass produces nothing: the confirm streak needs a few
        // identical passes per dart, and the run stops on its own once the
        // model says there is nothing left.
        std::string darts;
        uint32_t    found  = 0;
        uint32_t    passes = 0;
        long long   totalMs = 0;

        for(uint32_t pass = 0; pass < REPLAY_MAX_PASSES; pass++)
        {
            const auto t0 = std::chrono::steady_clock::now();
            const bool ran = f_detector.run(frames, nullptr, result);
            totalMs += std::chrono::duration_cast<std::chrono::milliseconds>(
                std::chrono::steady_clock::now() - t0).count();
            passes++;

            if(!ran)
            {
                LOG_WARNING(SERVER_LOG_ID, "{}: inference did not run ({} images loaded)",
                            uuid, loaded);
                break;
            }

            for(const DartDetection& d : result.newDarts)
            {
                char buf[64];
                std::snprintf(buf, sizeof(buf), " (angle %.1f r %.3f)",
                              static_cast<double>(d.angle),
                              static_cast<double>(d.normalizedRadius));
                darts += buf;
                found++;
            }
            if(found >= MAX_REPLAY_DARTS) break;
        }

        LOG_INFO(SERVER_LOG_ID, "{}: {} dart(s) in {} passes, {} ms clear={}{} — {}",
                 uuid, found, passes, totalMs, result.boardClear ? "Y" : "N",
                 darts.empty() ? std::string(" none") : darts,
                 result.status);
    }

    f_detector.shutdown();
    shutdownWireCalibration();
    LOG_INFO(SERVER_LOG_ID, "replay complete");
    return STATUS_OK;
}
