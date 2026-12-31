#include "../collection_state.hpp"
#include "../hand_crop.hpp"
#include <cassert>
#include <iostream>

constexpr bool testCollection() {
    using State = DartCollectionState;
    using Action = State::Action;
    using Hand = State::Hand;
    State state;
    const State::Clock::time_point start{};
    auto tick = [&](int ms, bool hand, bool peak) {
        return state.update(hand ? Hand::Observed : Hand::Absent, peak,
                            start + std::chrono::milliseconds(ms), 100, 1000);
    };
    // Intermittent candidates cannot create gameplay collection edges.
    for(int i=0;i<100;++i) {
        assert(tick(i*10,false,i%2==0)==Action::TrackDarts);
        assert(state.boardClear);
    }
    state.confirmDart();
    for(int i=100;i<200;++i) {
        assert(tick(i*10,false,i%2==0)==Action::TrackDarts);
        assert(!state.boardClear);
    }
    // No dart tracking even during hand-entry debounce. A brief hand does
    // not discard confirmed darts or turn into a collection.
    assert(tick(2000,true,true)==Action::SuppressDarts);
    assert(!state.needsDartInference(Hand::Observed,start,1000));
    assert(!state.needsDartInference(Hand::Cached,start,1000));
    assert(state.needsDartInference(Hand::Absent,start,1000));
    assert(tick(2050,false,false)==Action::TrackDarts);
    assert(!state.boardClear && state.mode==State::Mode::Detecting);
    assert(tick(2100,true,true)==Action::SuppressDarts);
    assert(tick(2200,true,true)==Action::StartedRemoving);
    assert(tick(5000,true,false)==Action::SuppressDarts);
    assert(!state.boardClear);
    // One full delay after withdrawal. Subsequent checks wait only 200 ms.
    assert(tick(5100,false,false)==Action::SuppressDarts);
    assert(tick(6099,false,false)==Action::SuppressDarts);
    assert(tick(6100,false,true)==Action::SuppressDarts);
    assert(tick(6299,false,false)==Action::SuppressDarts);
    assert(!state.boardClear);
    assert(state.update(Hand::Absent,std::nullopt,start+std::chrono::milliseconds(6300),
                        100,1000)==Action::SuppressDarts);
    assert(tick(6301,false,false)==Action::FinishedRemoving);
    assert(state.boardClear);
    // One round-robin observation held in the camera cache is not a gesture.
    assert(tick(8200,true,false)==Action::SuppressDarts);
    assert(state.update(Hand::Cached, false, start + std::chrono::milliseconds(8450),
                        100, 1000)==Action::SuppressDarts);
    assert(tick(8500,false,false)==Action::TrackDarts);
    assert(state.boardClear);
    // Deliberate empty-board gesture after bounce-outs. A long inference gap
    // before the first quiet sample must not use up any of the quiet delay.
    assert(tick(9000,true,false)==Action::SuppressDarts);
    assert(tick(9099,true,false)==Action::SuppressDarts);
    assert(tick(9100,true,false)==Action::StartedRemoving);
    assert(!state.boardClear);
    assert(tick(12000,false,false)==Action::SuppressDarts);
    assert(tick(12999,true,false)==Action::SuppressDarts);
    assert(tick(13000,false,false)==Action::SuppressDarts);
    assert(tick(13999,false,false)==Action::SuppressDarts);
    assert(tick(14000,false,false)==Action::FinishedRemoving);
    assert(tick(15000,false,false)==Action::TrackDarts);
    assert(state.boardClear);
    return true;
}

int main() {
    static_assert(testCollection());
    // The landmark crop must follow the fingers for any camera orientation.
    const cv::Point2f palm{300, 250};
    for(cv::Point2f dir : {cv::Point2f{0,-1}, {1,0}, {0,1}, {-1,0}}) {
        const auto wrist = palm - dir*40;
        const auto middle = palm + dir*40;
        const auto transform = handCropTransform(palm, wrist, middle, 100, 224);
        auto map = [&](cv::Point2f p) { return transform * cv::Vec3f(p.x,p.y,1); };
        assert(cv::norm(map(palm + dir*50) - cv::Vec2f(112,112)) < .001);
        assert(map(wrist)[1] > map(middle)[1]);
        assert(std::abs(map(wrist)[0] - map(middle)[0]) < .001);
    }
    {
        // Manual training uses the configured number of fresh palm positives,
        // in addition to the hand and quiet timers, without any dart peaks.
        using State = DartCollectionState;
        using Hand = State::Hand;
        using Action = State::Action;
        State pickup;
        auto sample = [&](int ms, Hand hand) {
            return pickup.update(hand, false, State::Clock::time_point{} +
                                 std::chrono::milliseconds(ms), 100, 500, 3);
        };
        assert(sample(0, Hand::Observed)==Action::SuppressDarts);
        assert(sample(110, Hand::Cached)==Action::SuppressDarts);
        assert(sample(125, Hand::Observed)==Action::SuppressDarts);
        assert(sample(160, Hand::Observed)==Action::StartedRemoving);
        assert(sample(170, Hand::Absent)==Action::SuppressDarts);
        assert(sample(669, Hand::Absent)==Action::SuppressDarts);
        assert(sample(670, Hand::Absent)==Action::FinishedRemoving);
    }
    // Two trips to the board. The leftover dart is visible for three full
    // hold periods between trips; none of those frames may end the turn.
    DartCollectionState collection;
    using Hand = DartCollectionState::Hand;
    using Action = DartCollectionState::Action;
    auto observe = [&](int ms, Hand hand, bool dart) {
        return collection.update(hand, dart, DartCollectionState::Clock::time_point{} +
                                 std::chrono::milliseconds(ms), 100, 1000);
    };
    collection.confirmDart();
    assert(observe(0, Hand::Observed, true) == Action::SuppressDarts);
    assert(observe(100, Hand::Observed, true) == Action::StartedRemoving);
    for(int ms = 200; ms <= 3200; ms += 100)
        assert(observe(ms, Hand::Absent, true) == Action::SuppressDarts);
    assert(observe(3300, Hand::Absent, false) == Action::SuppressDarts);
    assert(observe(4250, Hand::Observed, false) == Action::SuppressDarts);
    assert(observe(4350, Hand::Absent, false) == Action::SuppressDarts);
    collection.interruptObservation(); // Unusable inference during final clearance.
    assert(observe(5500, Hand::Absent, false) == Action::SuppressDarts);
    assert(observe(6499, Hand::Absent, false) == Action::SuppressDarts);
    assert(observe(6500, Hand::Absent, false) == Action::FinishedRemoving);
    assert(observe(8000, Hand::Absent, false) == Action::TrackDarts);
    for(int i=0; i<3; ++i) {
        assert(observe(8100+i*100, Hand::Absent, true) == Action::TrackDarts);
        collection.confirmDart();
    }
    auto needsDarts = [&](int ms, Hand hand = Hand::Absent) {
        return collection.needsDartInference(hand, DartCollectionState::Clock::time_point{} +
                                             std::chrono::milliseconds(ms), 1000);
    };
    assert(!needsDarts(8400));
    for(int ms=8400; ms<9400; ms+=100)
        assert(observe(ms, Hand::Absent, true) == Action::SuppressDarts);
    assert(observe(9400, Hand::Observed, true) == Action::SuppressDarts);
    assert(observe(9500, Hand::Cached, true) == Action::SuppressDarts);
    assert(observe(9600, Hand::Observed, true) == Action::StartedRemoving);
    assert(!needsDarts(9700,Hand::Observed));
    assert(!needsDarts(9700,Hand::Cached));
    assert(!needsDarts(9700));
    assert(observe(9800, Hand::Absent, false) == Action::SuppressDarts);
    assert(collection.full());
    assert(!needsDarts(10799) && needsDarts(10800));
    assert(!needsDarts(10800,Hand::Observed));
    assert(observe(10800, Hand::Absent, false) == Action::FinishedRemoving);
    assert(collection.throwsUsed == 0);
    assert(observe(10900, Hand::Absent, true) == Action::TrackDarts);
    collection.recordMiss();
    assert(collection.boardClear && needsDarts(10900));
    collection.confirmDart();
    assert(!collection.boardClear && !collection.full());
    collection.recordMiss();
    assert(collection.full() && !needsDarts(10900));
    assert(observe(11000, Hand::Observed, false) == Action::SuppressDarts);
    assert(observe(11100, Hand::Observed, false) == Action::StartedRemoving);
    assert(observe(11200, Hand::Absent, false) == Action::SuppressDarts);
    assert(needsDarts(12200));
    assert(observe(12200, Hand::Absent, true) == Action::SuppressDarts);
    assert(!needsDarts(12300) && collection.full());
    assert(observe(12300, Hand::Absent, false) == Action::SuppressDarts);
    assert(needsDarts(12400));
    assert(observe(12400, Hand::Absent, true) == Action::SuppressDarts);
    // A real returning hand still requires a fresh full delay.
    assert(observe(12500, Hand::Observed, false) == Action::SuppressDarts);
    assert(observe(12600, Hand::Absent, false) == Action::SuppressDarts);
    assert(!needsDarts(13599) && needsDarts(13600));
    assert(observe(13600, Hand::Absent, false) == Action::FinishedRemoving);
    assert(needsDarts(13700));
    for(unsigned count : {1u,2u})
    {
        for(unsigned i=0;i<count;++i) collection.confirmDart();
        assert(needsDarts(13800));
        collection.collectionOnly=true;
        assert(!needsDarts(13800) && collection.throwsUsed==count);
        assert(observe(13900,Hand::Observed,false)==Action::SuppressDarts);
        assert(observe(13910,Hand::Absent,false)==Action::StartedRemoving);
        assert(!needsDarts(14909) && needsDarts(14910));
        assert(observe(14910,Hand::Absent,true)==Action::SuppressDarts);
        assert(observe(15110,Hand::Absent,false)==Action::FinishedRemoving);
        assert(!collection.collectionOnly && collection.throwsUsed==0 && needsDarts(15200));
    }
    for(int i=0;i<4;++i) collection.recordMiss();
    assert(collection.boardClear && collection.throwsUsed == 3 && collection.full());
    std::cout << "PASS detect/collection: hand crop, three-dart cap, debounce, remaining darts, quiet delay\n";
}
