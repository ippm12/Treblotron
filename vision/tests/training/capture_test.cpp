#include "vision/training_capture.hpp"
#include <json/json.h>
#include <atomic>
#include <cassert>
#include <fstream>
#include <iostream>
#include <sstream>
#include <thread>

namespace fs = std::filesystem;
using namespace std::chrono_literals;
using namespace training;

static Json::Value read(const fs::path& file)
{
    std::ifstream stream(file);
    Json::Value value;
    stream >> value;
    return value;
}

static fs::path onlySession(const fs::path& bucket)
{
    auto it = fs::directory_iterator(bucket);
    auto path = it->path();
    assert(++it == fs::directory_iterator());
    return path;
}

static void wait(Capture& capture)
{
    while(capture.busy())
    {
        capture.poll();
        std::this_thread::sleep_for(2ms);
    }
    std::cout << capture.message() << std::endl;
}

int main(int argc, char** argv)
{
    assert(argc==2);
    const fs::path root = argv[1];
    const fs::path config = root/"test.json";
    Json::Value input;
    for(auto k : {"setup","operator","lighting","dart_set"}) input[k]="synthetic";
    CameraTransforms transforms;
    for(unsigned i=0; i<3; ++i)
    {
        auto id = "c"+std::to_string(i);
        auto& cam = input["cameras"][id];
        cam["serial"] = "test-"+id;
        cam["settings"] = "synthetic RGB";
        auto& cal = input["calibrations"][id];
        cal["camera"] = id;
        std::istringstream points("[[640,360],[640,70],[930,360],[640,650],[350,360]]");
        points >> cal["landmarks"];
        if(i==0)
        {
            transforms[i].calibrated = true;
            transforms[i].homography = {1,0,-280,0,1,0,0,0,1};
        }
        else
        {
            cal["method"] = "synthetic test";
            std::istringstream matrix("[[1,0,-280],[0,1,0],[0,0,1]]");
            matrix >> cal["H720"];
            cal["lens"] = i==1 ? "none" : "opencv";
            cal["K"] = Json::Value();
            cal["D"] = Json::Value(Json::arrayValue);
            if(i==2)
            {
                std::istringstream k("[[800,0,640],[0,800,360],[0,0,1]]");
                k >> cal["K"];
                for(int j=0; j<5; ++j) cal["D"].append(0);
            }
        }
    }
    std::ofstream(config) << input;
    auto buffer = std::make_shared<Buffer>();
    std::atomic<int> count{3};
    std::atomic<bool> clocks{true};
    std::jthread producer([&](std::stop_token stop) {
        for(uint64_t n=1; !stop.stop_requested(); ++n)
        {
            for(int i=0; i<count; ++i)
            {
                Frame f;
                f.sequence = n;
                f.device = i;
                f.backend = "synthetic";
                f.pixels = cv::Mat(720,1280,CV_8UC3,cv::Scalar(i,2,n%255));
                f.received = nowNs();
                if(clocks) f.deviceNs = f.received;
                buffer->publish(i,std::move(f));
            }
            std::this_thread::sleep_for(25ms);
        }
    });
    {
        Capture c(root,config,transforms,buffer);
        assert(c.evidence().empty());
        assert(!c.press(Event::Bounce));
        for(int i=0; i<4; ++i)
        {
            assert(c.nextPress()==i);
            assert(c.press(i==2 ? Event::Bounce : i==3 ? Event::Miss : Event::Hit));
            assert(!c.press() && !c.press(Event::Reset));
            wait(c);
            if(i==0)
            {
                auto stage = onlySession(root/"staging");
                assert(read(stage/"v1/visit.json")["states"].size()==2);
                assert(!fs::exists(root/"data"));
            }
        }
        assert(c.collecting());
        c.collected();
        assert(!c.collecting() && c.nextPress()==0);
        for(int i=0; i<4; ++i) { assert(c.press()); wait(c); }
        assert(c.collecting());
        assert(c.press()); // missed pickup, still saves empty
        c.collected(); // late event cannot eat that press
        wait(c);
        assert(c.nextPress()==1);
        assert(c.press(Event::Reset));
        wait(c);
        assert(c.nextPress()==0 && !c.collecting());
        assert(c.press()); wait(c);
        assert(c.press(Event::Uncertain)); wait(c);
        assert(c.nextPress()==0);
        assert(c.press()); // destructor joins and interrupts after repeat
    }
    auto data = onlySession(root/"data");
    auto first = read(data/"v1/visit.json");
    assert(first["states"].size()==8 && first["states"][6]["anchor"]=="s002");
    assert(first["states"][6]["dart_id"]=="d3");
    assert(read(data/"v2/visit.json")["end_reason"]=="complete");
    assert(read(data/"v3/visit.json")["end_reason"]=="reset");
    assert(read(data/"v4/visit.json")["states"].size()==3);
    assert(read(data/"v5/visit.json")["end_reason"]=="interrupted");
    {
        Capture c(root/"deferred",config,{},buffer);
        assert(!c.evidence().empty());
        assert(c.press()); wait(c);
        assert(c.press(Event::Reset)); wait(c);
        assert(!fs::exists(root/"deferred/data"));
        auto m = read(onlySession(root/"deferred/pending")/"v1/visit.json");
        const auto key = m["states"][0]["frames"][0]["cal"].asString();
        assert(!m["calibrations"][key].isMember("H720"));
    }
    {
        clocks = false;
        Capture c(root/"clock",config,transforms,buffer);
        assert(c.press()); wait(c);
        assert(c.press(Event::Reset)); wait(c);
        auto m = read(onlySession(root/"clock/pending")/"v1/visit.json");
        assert(m["states"][0]["frames"][0]["device_ts"].isNull());
    }
    {
        count = 2;
        std::this_thread::sleep_for(60ms);
        Capture c(root/"partial",config,transforms,buffer);
        assert(c.press()); wait(c);
        assert(c.nextPress()==0 && c.collecting());
        auto folder = onlySession(root/"partial/quarantine")/"v1";
        assert(read(folder/"visit.json")["states"][0]["frames"].size()==2);
        assert(fs::exists(folder/"s000/c0.png") && !fs::exists(root/"partial/data"));
    }
    {
        auto stalled = std::make_shared<Buffer>();
        Capture c(root/"skew",config,transforms,stalled);
        assert(c.press());
        for(int i=0; i<3; ++i)
        {
            if(i==2) std::this_thread::sleep_for(75ms);
            Frame f;
            f.pixels = cv::Mat::zeros(720,1280,CV_8UC3);
            f.sequence = 1;
            f.received = nowNs();
            f.deviceNs = f.received;
            stalled->publish(i,std::move(f));
        }
        wait(c);
        auto folder = onlySession(root/"skew/quarantine")/"v1";
        assert(read(folder/"visit.json")["capture_error"]=="Triplet skew over 50 ms");
        assert(!fs::exists(root/"skew/data"));
    }
    {
        input["calibrations"]["c2"]["landmarks"][0][0] = 200;
        std::ofstream(config) << input;
        Capture c(root/"invalid",config,transforms,buffer);
        assert(!c.evidence().empty());
    }
    std::cout << "PASS real capture writer, rearm, reset, shutdown and failures\n";
}
