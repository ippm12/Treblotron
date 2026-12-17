#include "vision/training_capture.hpp"
#include <algorithm>
#include <chrono>

namespace training
{
Time nowNs()
{
    return std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
}

void Buffer::publish(unsigned camera, Frame frame)
{
    {
        std::lock_guard lock(mutex);
        auto& queue = queues.at(camera);
        queue.push_back(std::move(frame));
        if(queue.size() > 6) queue.pop_front();
    }
    changed.notify_one();
}

Triplet Buffer::latest()
{
    std::lock_guard lock(mutex);
    Triplet result{};
    for(unsigned i = 0; i < queues.size(); ++i)
        if(!queues[i].empty()) result[i] = queues[i].back();
    return result;
}

Triplet Buffer::select(Time earliest)
{
    using namespace std::chrono;
    std::unique_lock lock(mutex);
    const Time deadline = earliest + 900'000'000;
    Triplet best{}, partial{};
    Time skew = INT64_MAX;
    // Keep the best solution across buffer eviction. Allow a few frame
    // periods for a tighter match, then accept up to the v1 skew limit.
    for(;;)
    {
        for(unsigned i = 0; i < queues.size(); ++i)
            for(const auto& frame : queues[i])
                if(frame.received >= earliest && frame.received <= deadline)
                    partial[i] = frame;

        for(const auto& a : queues[0])
        for(const auto& b : queues[1])
        for(const auto& c : queues[2])
        {
            auto [lo, hi] = std::minmax({a.received,b.received,c.received});
            if(lo >= earliest && hi <= deadline && hi - lo < skew)
            {
                best = {a,b,c};
                skew = hi - lo;
            }
        }
        const auto now = nowNs();
        if(skew <= 10'000'000 || (now >= earliest + 100'000'000 && skew <= 50'000'000))
            return best;
        if(now >= deadline) return skew == INT64_MAX ? partial : best;
        changed.wait_for(lock, nanoseconds(deadline - now));
    }
}
}
