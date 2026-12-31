#pragma once
#include "dart/dart_detection.hpp"
#include <chrono>
#include <optional>

// Only a completed hand-removal cycle emits FinishedRemoving. Keep the
// board level for detector diagnostics and older network clients.
struct DartCollectionState {
    using Clock = std::chrono::steady_clock;
    enum class Hand { Absent, Cached, Observed };
    enum class Mode { Detecting, Removing };
    enum class Action { TrackDarts, SuppressDarts, StartedRemoving, FinishedRemoving };
    Mode mode = Mode::Detecting;
    bool boardClear = true;
    unsigned throwsUsed = 0;
    bool collectionOnly = false;
    bool handWasPresent = false;
    int observations = 0;
    Clock::time_point handSince{};
    std::optional<Clock::time_point> quietSince;
    std::optional<Clock::time_point> retryAt;

    // During removal a hand-only frame has no occupancy result. Only an
    // explicit negative from the board check can finish the pickup.
    constexpr Action update(Hand hand, std::optional<bool> occupied, Clock::time_point now,
                            int handEnterMs, int clearHoldMs, int requiredObservations = 1) {
        if(mode == Mode::Removing) {
            if(hand != Hand::Absent) {
                quietSince.reset();
                retryAt.reset();
                return Action::SuppressDarts;
            }
            if(!quietSince) quietSince = now;
            if(!occupied || !checkDue(now,clearHoldMs)) return Action::SuppressDarts;
            if(*occupied) {
                // The hand is already gone. Limit checks to 5 Hz while a
                // dart remains, without restarting the full hand delay.
                retryAt = now + std::chrono::milliseconds(200);
                return Action::SuppressDarts;
            }
            retryAt.reset();
            mode = Mode::Detecting;
            handWasPresent = false;
            boardClear = true;
            throwsUsed = 0;
            collectionOnly = false;
            return Action::FinishedRemoving;
        }
        if(hand != Hand::Absent) {
            // A previous camera's positive still suppresses tracking while the
            // other views rotate through, but cannot confirm its own debounce.
            if(hand == Hand::Cached) return Action::SuppressDarts;
            if(!handWasPresent) { handWasPresent = true; handSince = now; observations = 0; }
            ++observations;
            if(observations >= requiredObservations &&
               now - handSince >= std::chrono::milliseconds(handEnterMs)) {
                mode = Mode::Removing;
                // A deliberate collection also ends a turn of bounce-outs.
                boardClear = false;
                quietSince.reset();
                return Action::StartedRemoving;
            }
            // Even during hand-entry debounce, never confirm a dart in a hand.
            return Action::SuppressDarts;
        }
        // A quick reach after the last throw can be visible in just one
        // exposure. Still require the full quiet interval and actual board
        // check. Mid-visit and training gestures retain their normal debounce.
        if(full() && handWasPresent && observations >= requiredObservations) {
            mode = Mode::Removing;
            boardClear = false;
            quietSince = now;
            return Action::StartedRemoving;
        }
        handWasPresent = false;
        // A full visit still needs the hand and quiet-board checks above.
        return full() ? Action::SuppressDarts : Action::TrackDarts;
    }

    constexpr bool full() const { return collectionOnly || throwsUsed >= DARTS_PER_VISIT; }
    constexpr bool checkDue(Clock::time_point now, int holdMs) const {
        if(retryAt) return now >= *retryAt;
        return quietSince && now - *quietSince >= std::chrono::milliseconds(holdMs);
    }
    // After the last throw, wait for a complete pickup and hand-free interval.
    // Check for leftover darts only at the handoff, never to score a fourth.
    constexpr bool needsDartInference(Hand hand, Clock::time_point now, int holdMs) const {
        if(hand != Hand::Absent) return false;
        if(mode == Mode::Removing) return checkDue(now,holdMs);
        return !full();
    }
    constexpr void recordMiss() {
        if(mode == Mode::Detecting && !full()) ++throwsUsed;
    }
    constexpr void confirmDart() {
        if(!full()) ++throwsUsed;
        boardClear = false;
    }

    constexpr void interruptObservation() {
        handWasPresent = false;
        quietSince.reset();
        retryAt.reset();
    }
};
