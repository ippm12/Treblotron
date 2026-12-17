#pragma once

#include "detect/inference_capture.hpp"
#include <condition_variable>
#include <deque>
#include <future>
#include <mutex>
#include <optional>

namespace training
{
using Time = int64_t;
Time nowNs();

struct Frame
{
    cv::Mat pixels; // immutable native RGB or original MJPEG bytes
    uint64_t sequence = 0;
    Time received = 0;
    std::optional<Time> deviceNs;
    int device = -1;
    std::string backend;
};
using Triplet = std::array<Frame, EXPECTED_CAMERA_COUNT>;

// Only attached while the screen is open. Retaining Mat references costs
// no additional RGB copy and the writer never holds a camera lock.
class Buffer
{
public:
    void publish(unsigned camera, Frame frame);
    Triplet select(Time earliest);
    Triplet latest();
private:
    std::mutex mutex;
    std::condition_variable changed;
    std::array<std::deque<Frame>, EXPECTED_CAMERA_COUNT> queues;
};

void setTrainingBuffer(std::shared_ptr<Buffer> buffer);
bool active();

enum class Event { Hit, Miss, Bounce, Uncertain, Reset, Interrupt };

class Capture
{
public:
    Capture(std::filesystem::path root, const std::filesystem::path& config,
            const CameraTransforms& transforms, std::shared_ptr<Buffer> buffer);
    ~Capture();
    Capture(const Capture&) = delete;
    Capture& operator=(const Capture&) = delete;

    // UI thread only. A regular press after collection always records empty,
    // even if the hand detector is late or unavailable.
    bool press(Event event = Event::Hit);
    void poll();
    void collected();
    bool busy() const { return pending.valid(); }
    int nextPress() const { return next; }
    bool collecting() const { return collect; }
    const std::string& message() const { return status; }
    const std::string& evidence() const;
private:
    struct Writer;
    std::unique_ptr<Writer> writer;
    std::future<std::string> pending;
    std::string status;
    int next = 0;
    bool collect = false;
    bool pickupDuringWrite = false;
    void finish();
};
}
