// Exercise the production detector, substituting only the model backend.
#include "detect/dart_detector.hpp"
#include <opencv2/core.hpp>
#include <cassert>
#include <chrono>
#include <iostream>
#include <thread>

namespace {
struct Calls {
    int encoder{}, decoder{}, locator{}, palm{}, landmark{};
} calls;
bool hand = false, event = false;
int leftovers = 0, visibleCamera = 0, views = 2;
bool deviceOnly=false;
bool checkingPickup=false;

class Model : public InferenceBackend::Model {
    std::string name;
    std::vector<std::vector<float>> inputs, outputs;
public:
    explicit Model(const InferenceBackend::ModelSpec& spec) : name(spec.outputs.front().name) {
        for(const auto& t : spec.inputs) inputs.emplace_back(t.floats());
        for(const auto& t : spec.outputs) outputs.emplace_back(t.floats());
    }
    float* input(size_t i) override { return inputs.at(i).data(); }
    const float* output(size_t i) const override { return outputs.at(i).data(); }
    size_t inputFloats(size_t i) const override { return inputs.at(i).size(); }
    size_t outputFloats(size_t i) const override { return outputs.at(i).size(); }
    bool wait() override { return true; }
    void deviceOutputsOnly(bool enable) override { deviceOnly=enable; }
    bool submit() override {
        if(name=="level_0") ++calls.encoder;
        else if(name=="mask_logits") {
            ++calls.decoder;
            if(checkingPickup)
                assert(std::all_of(inputs[0].begin(),inputs[0].end(),[](float v){return v==0;}));
            auto& mask=outputs[0];
            std::fill(mask.begin(),mask.end(),-10.f);
            // Isolated specks must not block a clear board.
            for(int i=0;i<20;++i) mask[3*i]=8.f;
            for(int v=0;v<views;++v)
                for(int i=0;i<leftovers;++i)
                    std::fill_n(mask.begin()+((visibleCamera+v)%3)*160*90+160*(i+3),32,8.f);
        }
        else if(name=="event") {
            ++calls.locator;
            if(checkingPickup) {
                // No prior tips or prior dart masks may hide a leftover.
                assert(std::all_of(inputs[2].begin(),inputs[2].end(),[](float v){return v==0;}));
                for(int c=0;c<3;++c) {
                    auto entry=inputs[1].begin()+c*4*720*720;
                    assert(std::all_of(entry+720*720,entry+4*720*720,[](float v){return v==0;}));
                }
            }
            outputs[0][0]=event ? 10.f : -10.f;
            outputs[1][180*360+180]=10.f;
        } else if(name=="classificators") {
            ++calls.palm;
            outputs[0][0]=hand ? 10.f : -10.f;
            outputs[1][2]=outputs[1][3]=40.f;
            outputs[1][5]=12.f;
        } else {
            assert(name=="landmarks");
            ++calls.landmark;
            outputs[1][0]=1.f;
        }
        return true;
    }
};

class Backend : public InferenceBackend {
public:
    Status init() override { return STATUS_OK; }
    void shutdown() override {}
    const char* name() const override { return "counting"; }
    std::unique_ptr<InferenceBackend::Model> load(const ModelSpec& spec, const ProgressFn&,
                                                   const std::atomic<bool>&) override {
        return std::make_unique<::Model>(spec);
    }
};
}

InferenceBackendPtr createInferenceBackend() { return std::make_unique<Backend>(); }

int main()
{
    using namespace std::chrono_literals;
    initializeWireCalibration();
    std::array<cv::Mat, EXPECTED_CAMERA_COUNT> frames;
    for(unsigned c=0;c<frames.size();++c) {
        WireTarget target;
        assert(getNextWireTarget(c,target));
        frames[c]=cv::Mat::zeros(720,1280,CV_8UC3);
        for(float r : {300.f*WIRE_TRIPLE_RADIUS_RATIO,300.f})
            for(unsigned i=0;i<WIRE_POINTS_PER_RING;++i) {
                const auto a=(WIRE_START_ANGLE_DEG+i*WIRE_SEGMENT_ANGLE_DEG)*CV_PI/180;
                addWirePoint(c,640+r*std::cos(a),360+r*std::sin(a));
            }
        assert(isCameraCalibrated(c));
    }
    DartDetector detector;
    DartDetectorConfig config;
    config.tuning.confirmFrames=1;
    config.tuning.confirmHoldMs=config.tuning.handEnterMs=0;
    config.tuning.clearHoldMs=200;
    std::atomic<bool> abort{false};
    assert(detector.build(config,{},abort)==STATUS_OK);
    DartDetectorResult result;
    auto tick=[&] { assert(detector.run(frames,result)); };
    auto handOnly=[&] {
        const auto before=calls;
        tick();
        assert(calls.palm==before.palm+1 && calls.landmark==before.landmark+int(hand));
        assert(calls.encoder==before.encoder && calls.decoder==before.decoder && calls.locator==before.locator);
        assert(result.newDarts.empty() && !result.collected);
    };
    // Include one-dart visits, a two-dart delivery and an early manual miss.
    for(int pattern=0;pattern<11;++pattern) {
        detector.reset();
        event=false;
        views=2;
        for(int i=0;i<3;++i) tick();
        assert(result.status=="Empty reference saved");
        event=true;
        const int throws=pattern<8 ? 3 : pattern==10 ? 2 : 1;
        const int misses=pattern==10 ? 0 : pattern;
        for(int i=0;i<throws;++i) {
            if(misses & (1<<i)) detector.recordMiss();
            else { tick(); assert(result.newDarts.size()==1); }
        }
        if(throws<3) detector.setCollectionOnly(true);
        // A persistent extra event must never reach the dart models.
        for(int i=0;i<10;++i) handOnly();
        hand=true;
        for(int i=0;i<4;++i) handOnly();
        hand=false;
        for(int i=0;i<5;++i) handOnly();
        // Check existence after the quiet delay, without scoring the result.
        checkingPickup=true;
        leftovers=1+pattern%3;
        visibleCamera=pattern%3;
        std::this_thread::sleep_for(220ms);
        const auto before=calls;
        tick();
        assert(calls.encoder==before.encoder+1 && calls.decoder==before.decoder+1);
        assert(calls.locator==before.locator+1 && !result.collected && result.newDarts.empty());
        assert(result.status.find("Dart remaining")!=std::string::npos);
        assert(!deviceOnly);
        handOnly();
        DartPreview preview;
        assert(detector.makePreview(frames,1,visibleCamera,preview));
        assert(std::any_of(preview.maskBits.begin(),preview.maskBits.end(),[](auto b){return b!=0;}));
        // The event head still sees a dart even if only one mask is clear.
        views=1;
        std::this_thread::sleep_for(220ms);
        tick();
        assert(!result.collected && result.newDarts.empty() && result.status.find("Dart remaining")!=std::string::npos);
        handOnly(); // No extra locator call between retries.
        // Even large masks across all three cameras cannot veto a negative
        // decision from the locator.
        views=3;
        event=false;
        std::this_thread::sleep_for(220ms);
        tick();
        assert(calls.encoder==before.encoder+3 && calls.decoder==before.decoder+3);
        assert(calls.locator==before.locator+3);
        assert(result.collected && result.newDarts.empty());
        checkingPickup=false;
        leftovers=0;
        event=true;
        tick();
        assert(deviceOnly);
        assert(!result.collected && result.newDarts.size()==1);
    }
    // Full visit, one brief positive, no second positive at the debounce
    // deadline. Verify clearance even when all three throws were manual.
    config.tuning.handEnterMs=100;
    detector.applyTuning(config.tuning);
    detector.reset();
    for(int i=0;i<3;++i) tick();
    for(int i=0;i<3;++i) detector.recordMiss();
    hand=true;
    handOnly();
    hand=false;
    for(int i=0;i<4;++i) handOnly();
    DartPreview preview;
    assert(detector.makePreview(frames,2,0,preview));
    event=false;
    std::this_thread::sleep_for(220ms);
    tick();
    assert(result.collected);
    event=true;
    tick();
    assert(!result.collected && result.newDarts.size()==1);
    detector.shutdown();
    shutdownWireCalibration();
    std::cout << "PASS pickup: short visits, all 8 hit/miss orders, hand-only wait, reach and quiet delay, "
                 "locator clearance, leftovers block handoff, next throw accepted\n";
}
