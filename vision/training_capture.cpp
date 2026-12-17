#include "training_manifest.hpp"
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <chrono>
#include <fstream>
#include <random>
#include <stdexcept>
#ifdef _WIN32
#include <windows.h>
#include <bcrypt.h>
#else
#include <openssl/sha.h>
#endif

namespace training
{
namespace fs = std::filesystem;
using Json::Value;

namespace
{
std::string digest(std::vector<unsigned char>& bytes)
{
    unsigned char hash[32];
#ifdef _WIN32
    BCRYPT_ALG_HANDLE algorithm = nullptr;
    BCRYPT_HASH_HANDLE handle = nullptr;
    bool ok = BCryptOpenAlgorithmProvider(&algorithm,BCRYPT_SHA256_ALGORITHM,nullptr,0)==0 &&
              BCryptCreateHash(algorithm,&handle,nullptr,0,nullptr,0,0)==0 &&
              BCryptHashData(handle,bytes.data(),static_cast<ULONG>(bytes.size()),0)==0 &&
              BCryptFinishHash(handle,hash,sizeof hash,0)==0;
    if(handle) BCryptDestroyHash(handle);
    if(algorithm) BCryptCloseAlgorithmProvider(algorithm,0);
    if(!ok) throw std::runtime_error("SHA-256 failed");
#else
    if(!SHA256(bytes.data(),bytes.size(),hash)) throw std::runtime_error("SHA-256 failed");
#endif
    constexpr char hex[] = "0123456789abcdef";
    std::string out;
    for(auto b : hash) { out += hex[b >> 4]; out += hex[b & 15]; }
    return out;
}

void writeBytes(const fs::path& path, const void* data, size_t size)
{
    std::ofstream file(path,std::ios::binary);
    file.write(static_cast<const char*>(data),size);
    file.close();
    if(!file) throw std::runtime_error("Write failed for "+path.filename().string());
}

std::string savePng(const fs::path& path, const cv::Mat& pixels, cv::Size& size)
{
    cv::Mat bgr;
    if(pixels.type()==CV_8UC1)
        bgr = cv::imdecode(pixels,cv::IMREAD_COLOR | cv::IMREAD_IGNORE_ORIENTATION);
    else if(pixels.type()==CV_8UC3)
        cv::cvtColor(pixels,bgr,cv::COLOR_RGB2BGR);
    std::vector<unsigned char> bytes;
    if(bgr.empty() || !cv::imencode(".png",bgr,bytes,{cv::IMWRITE_PNG_COMPRESSION,1}))
        throw std::runtime_error("Image encoding failed");
    size = bgr.size();
    writeBytes(path,bytes.data(),bytes.size());
    return digest(bytes);
}

std::string eventName(Event e)
{
    switch(e)
    {
        case Event::Miss: return "miss";
        case Event::Bounce: return "bounce";
        case Event::Uncertain: return "uncertain";
        case Event::Reset: return "reset";
        case Event::Interrupt: return "interrupted";
        default: return "hit";
    }
}
}

// Accessed by one job at a time. Never publish a directory until its final
// manifest and every image have been closed successfully.
struct Capture::Writer
{
    fs::path root, stage;
    Setup setup;
    std::shared_ptr<Buffer> buffer;
    Value manifest, anchor, session;
    Triplet previous{};
    unsigned index = 0;
    int next = 0;
    bool collect = false;
    std::string problem, missing;

    Writer(fs::path path, const fs::path& config, const CameraTransforms& transforms,
           std::shared_ptr<Buffer> source)
        : root(std::move(path)), setup(config,transforms), buffer(std::move(source))
    {
        startSession();
    }

    void startSession()
    {
        using namespace std::chrono;
        const auto mono = nowNs();
        const auto utc = duration_cast<nanoseconds>(system_clock::now().time_since_epoch()).count();
        session = setup.metadata;
        session["session_mono_ns"] = std::to_string(mono);
        session["session_utc_ns"] = std::to_string(utc);
        const auto id = "dl_"+std::to_string(utc)+"_"+std::to_string(std::random_device{}());
        session["session"] = id;
        // A physical camera can move between visits in different sessions.
        session["calibrations"] = Value(Json::objectValue);
        for(const auto& cam : setup.metadata["calibrations"].getMemberNames())
            session["calibrations"][id+"_"+cam] = setup.metadata["calibrations"][cam];
        previous = {};
        next = index = 0;
    }

    void begin()
    {
        manifest = session;
        manifest["visit_index"] = ++index;
        manifest["visit"] = "v"+std::to_string(index);
        manifest["states"] = Value(Json::arrayValue);
        anchor = Value();
        missing = setup.missing;
        problem.clear();
        auto dir = root/"staging"/manifest["session"].asString()/manifest["visit"].asString();
        if(!fs::create_directories(dir)) throw std::runtime_error("Visit already exists");
        stage = dir;
    }

    void checkpoint()
    {
        const auto bytes = Json::writeString(Json::StreamWriterBuilder(),manifest);
        writeBytes(stage/"visit.tmp",bytes.data(),bytes.size());
        fs::rename(stage/"visit.tmp",stage/"visit.json");
    }

    std::string close(const std::string& end)
    {
        manifest["end_reason"] = end;
        const std::string bucket = !problem.empty() ? "quarantine" :
                                   !missing.empty() ? "pending" : "data";
        if(!problem.empty()) manifest["capture_error"] = problem;
        if(!missing.empty()) manifest["missing_evidence"] = missing;
        checkpoint();
        auto dest = root/bucket/stage.parent_path().filename()/stage.filename();
        fs::create_directories(dest.parent_path());
        if(fs::exists(dest)) throw std::runtime_error("Visit already exists");
        fs::rename(stage,dest);
        stage.clear();
        next = 0;
        collect = end=="complete" || end=="uncertain" || !problem.empty();
        return end+"  /  "+bucket+"  /  "+dest.filename().string();
    }

    void packet(const Triplet& frames, const std::string& event, Time trigger)
    {
        auto& states = manifest["states"];
        const auto id = "s00"+std::to_string(states.size()); // v1 has at most eight states
        auto& s = states.append(Value(Json::objectValue));
        s["id"] = id;
        s["event"] = event;
        s["press"] = next;
        s["previous"] = states.size()==1 ? Value() : states[states.size()-2]["id"];
        s["anchor"] = anchor;
        s["trigger_ns"] = std::to_string(trigger);
        const bool retained = event=="hit" || event=="miss";
        s["dart_id"] = retained ? Value("d"+std::to_string(next)) : Value();
        if(retained || event=="empty") anchor = id;
        Time lo = INT64_MAX, hi = 0;
        fs::create_directory(stage/id);
        s["frames"] = Value(Json::arrayValue);
        for(unsigned i=0; i<frames.size(); ++i)
        {
            const auto& frame = frames[i];
            if(frame.pixels.empty()) { problem = "Incomplete triplet"; continue; }
            const auto cam = cameraId(i);
            auto& f = s["frames"].append(Value(Json::objectValue));
            f["camera"] = cam;
            f["cal"] = session["session"].asString()+"_"+cam;
            f["frame_id"] = std::to_string(frame.sequence);
            f["capture_ns"] = std::to_string(frame.received);
            f["device_ts"] = frame.deviceNs ? Value(std::to_string(*frame.deviceNs)) : Value();
            f["exposure_us"] = f["gain_db"] = f["white_balance_k"] = Value();
            lo = std::min(lo,frame.received);
            hi = std::max(hi,frame.received);
            cv::Size size;
            try { f["sha256"] = savePng(stage/id/(cam+".png"),frame.pixels,size); }
            catch(const std::exception& e) { problem = e.what(); continue; }
            auto& meta = manifest["cameras"][cam];
            meta["size"][0] = size.width;
            meta["size"][1] = size.height;
            meta["device_index"] = frame.device;
            meta["backend"] = frame.backend;
            meta["device_clock"] = frame.deviceNs ? Value("OpenCV POS_MSEC sample timestamp in ns") : Value();
            if(!frame.deviceNs && missing.find("device timestamp")==std::string::npos)
                missing += " Missing device timestamp.";
            if(size != cv::Size(1280,720)) problem = "Native size is not 1280x720";
            const auto& old = previous[i];
            if(frame.received < trigger || (old.sequence &&
                (frame.sequence<=old.sequence || frame.received<=old.received ||
                 frame.device!=old.device || frame.backend!=old.backend ||
                 frame.deviceNs.has_value()!=old.deviceNs.has_value() ||
                 (frame.deviceNs && *frame.deviceNs<=*old.deviceNs) ||
                 (event=="repeat" ? frame.received-old.received<200'000'000 : trigger<=old.received))))
                problem = "Camera or clock discontinuity";
            previous[i] = frame;
            previous[i].pixels.release();
        }
        if(hi>=lo)
        {
            s["skew_ns"] = std::to_string(hi-lo);
            if(hi-lo>50'000'000) problem = "Triplet skew over 50 ms";
        }
        checkpoint();
    }

    std::string run(Event event, Time trigger)
    {
        try
        {
            collect = false;
            if(event==Event::Reset || event==Event::Interrupt)
                return next ? close(eventName(event)) : "Ready for empty board";
            if(!next) begin();
            const auto first = buffer->select(trigger);
            const std::string name = next ? eventName(event) : "empty";
            packet(first,name,trigger);
            if(problem.empty() && event!=Event::Uncertain)
            {
                Time last = 0;
                for(const auto& frame : first) last = std::max(last,frame.received);
                packet(buffer->select(last+350'000'000),"repeat",trigger);
            }
            if(!problem.empty())
            {
                auto result = close("interrupted")+"  /  "+problem;
                startSession();
                return result;
            }
            if(event==Event::Uncertain) return close("uncertain");
            if(next==3) return close("complete");
            ++next;
            return "Saved "+name+" and repeat  /  "+(missing.empty() ? "staging" : "pending evidence");
        }
        catch(const std::exception& ex)
        {
            std::string location = "staging";
            if(!stage.empty())
            {
                std::error_code ec;
                auto dest = root/"quarantine"/stage.parent_path().filename()/stage.filename();
                fs::create_directories(dest.parent_path(),ec);
                fs::rename(stage,dest,ec);
                if(!ec) location = "quarantine";
                stage.clear();
            }
            startSession();
            collect = true;
            return "Capture failed ("+location+")  /  "+ex.what();
        }
    }
};

Capture::Capture(fs::path root, const fs::path& config, const CameraTransforms& transforms,
                 std::shared_ptr<Buffer> buffer)
    : writer(std::make_unique<Writer>(std::move(root),config,transforms,std::move(buffer))) {}

Capture::~Capture()
{
    if(busy()) finish();
    if(next) writer->run(Event::Interrupt,nowNs());
}

const std::string& Capture::evidence() const { return writer->setup.missing; }

void Capture::finish()
{
    status = pending.get();
    next = writer->next;
    collect = writer->collect && !pickupDuringWrite;
    pickupDuringWrite = false;
}

void Capture::poll()
{
    if(busy() && pending.wait_for(std::chrono::milliseconds(0))==std::future_status::ready)
        finish();
}

bool Capture::press(Event event)
{
    poll();
    if(busy() || (!next && event!=Event::Hit && event!=Event::Reset)) return false;
    pending = std::async(std::launch::async,&Writer::run,writer.get(),event,nowNs());
    return true;
}

void Capture::collected()
{
    if(busy()) pickupDuringWrite = true;
    collect = false;
}
}
