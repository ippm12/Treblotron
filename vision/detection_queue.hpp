#pragma once

#include "dart/dart_detection.hpp"
#include <mutex>
#include <queue>
#include <utility>
#include <vector>

// Keep confirmed throws and collections in inference order. If the UI
// falls behind, let the game score each result before the next handoff.
class DetectionQueue
{
public:
    struct Frame
    {
        std::vector<DartDetection> darts;
        bool collected = false;
    };

    void publish(const std::vector<DartDetection>& darts, bool collected)
    {
        if(darts.empty() && !collected) return;
        std::lock_guard<std::mutex> lock(m_mutex);
        if(m_resetRequested) return;
        if(!darts.empty() && !m_collectionOnly) m_pending.push({darts, false});
        // Positions are consumed in game update(). Even if both arrive in one
        // packet, give the game a tick to score them before ending that turn.
        if(collected)
        {
            m_pending.push({{}, true});
            ++m_pickups;
            m_collectionOnly = false;
        }
    }

    // The worker can already have seen pickup while the game is still
    // scoring its final dart. Never apply that request to the next visit.
    void setCollectionOnly(bool enabled)
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_collectionOnly = enabled && !m_pickups && !m_resetRequested;
    }

    bool collectionOnly()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return m_collectionOnly;
    }

    // The UI never waits for an in-flight inference. Discard both queued
    // and late results until the worker takes the reset between frames.
    void requestReset()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_pending = {};
        m_pickups = 0;
        m_collectionOnly = false;
        m_resetRequested = true;
    }

    bool consumeReset()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        return std::exchange(m_resetRequested,false);
    }

    Frame take()
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if(m_pending.empty()) return {};
        Frame next = std::move(m_pending.front());
        m_pending.pop();
        if(next.collected) --m_pickups;
        return next;
    }

private:
    std::mutex m_mutex;
    bool m_resetRequested = false;
    unsigned m_pickups = 0;
    bool m_collectionOnly = false;
    std::queue<Frame> m_pending;
};
