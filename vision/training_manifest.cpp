#include "dart/dart_board_geometry.hpp"
#include "training_manifest.hpp"
#include "treblotron_version.hpp"
#include <opencv2/calib3d.hpp>
#include <cmath>
#include <fstream>
#include <set>

namespace training
{
namespace
{
using Json::Value;

bool present(const Value& value)
{
    return value.isString() && value.asString().find_first_not_of(" \r\n\t") != std::string::npos;
}

double number(const Value& value)
{
    if(!value.isNumeric() || !std::isfinite(value.asDouble()))
        throw std::invalid_argument("Expected finite coordinate");
    return value.asDouble();
}

cv::Matx33d matrix(const Value& rows)
{
    cv::Matx33d m;
    if(!rows.isArray() || rows.size() != 3) throw std::invalid_argument("Expected matrix");
    for(int i = 0; i < 3; ++i)
    {
        if(!rows[i].isArray() || rows[i].size() != 3) throw std::invalid_argument("Expected row");
        for(int j = 0; j < 3; ++j) m(i,j) = number(rows[i][j]);
    }
    return m;
}

// Validate measured evidence only. No fitting or generation of check points.
bool validGeometry(const Value& c)
{
    try
    {
        if(!present(c["method"]) || c["method"]=="illustrative front view") return false;
        auto h = matrix(c["H720"]);
        cv::Matx33d inv;
        if(cv::invert(h, inv, cv::DECOMP_SVD) <= 1e-10) return false;
        const bool lens = c["lens"] == "opencv";
        cv::Matx33d k;
        cv::Vec<double,5> d;
        if(lens)
        {
            k = matrix(c["K"]);
            if(k(0,0)<=0 || k(1,1)<=0 || k(0,1)!=0 || k(1,0)!=0 ||
               k(2,0)!=0 || k(2,1)!=0 || k(2,2)!=1 ||
               !c["D"].isArray() || c["D"].size()!=5) return false;
            for(int i=0; i<5; ++i) d[i] = number(c["D"][i]);
        }
        else if(c["lens"]!="none" || !c.isMember("K") || !c["K"].isNull() ||
                !c["D"].isArray() || !c["D"].empty()) return false;

        using Points = std::vector<cv::Point2d>;
        auto check = [&](Points raw, const Points& target, double limit) {
            for(auto p : raw)
                if(!(p.x>=0 && p.y>=0 && p.x<1280 && p.y<720)) return false;
            if(lens) cv::undistortPoints(raw,raw,k,d,cv::noArray(),k);
            for(unsigned i=0; i<raw.size(); ++i)
            {
                auto v = h * cv::Vec3d(raw[i].x,raw[i].y,1);
                if(!(std::abs(v[2]) > 1e-10 &&
                     std::hypot(v[0]/v[2]-target[i].x,v[1]/v[2]-target[i].y)<=limit))
                    return false;
            }
            return true;
        };
        Points points;
        if(!c["landmarks"].isArray() || c["landmarks"].size()!=5) return false;
        for(const auto& p : c["landmarks"])
        {
            if(!p.isArray() || p.size()!=2) return false;
            points.emplace_back(number(p[0]),number(p[1]));
        }
        constexpr double r = DartBoardGeometry::Template::DOUBLE_OUTER_PX;
        if(!check(points,{{360,360},{360,360-r},{360+r,360},{360,360+r},{360-r,360}},6)) return false;
        Points ring, pixels;
        for(int i=0; i<180; ++i)
        {
            double a = i*2*CV_PI/179;
            ring.emplace_back(360+r*std::sin(a),360+r*std::cos(a));
        }
        cv::perspectiveTransform(ring,pixels,inv);
        if(lens)
        {
            std::vector<cv::Point3d> rays;
            for(auto p : pixels)
                rays.emplace_back((p.x-k(0,2))/k(0,0),(p.y-k(1,2))/k(1,1),1);
            cv::projectPoints(rays,cv::Vec3d::all(0),cv::Vec3d::all(0),k,d,pixels);
        }
        return check(pixels,ring,std::nextafter(1.,0.));
    }
    catch(const std::exception&) { return false; }
}
}

Setup::Setup(const std::filesystem::path& config, const CameraTransforms& transforms)
{
    Value input;
    std::ifstream file(config);
    Json::CharReaderBuilder reader;
    reader["rejectDupKeys"] = true;
    reader["failIfExtra"] = true;
    std::string error;
    if(!file || !Json::parseFromStream(reader,file,&input,&error) || !input.isObject())
    {
        input = Value(Json::objectValue);
        missing = "Missing or invalid training.json. ";
    }
    metadata["version"] = 1;
    metadata["time_source"] = "host_receive";
    metadata["software_version"] = TREBLOTRON_PRODUCT_NAME " " TREBLOTRON_VERSION_STRING " capture-v1";
    for(const auto* key : {"setup","operator","lighting","dart_set"})
    {
        metadata[key] = input[key];
        if(!present(input[key])) missing += std::string(key)+" ";
    }
    std::set<std::string> ids;
    bool geometry = true, cameras = true;
    for(unsigned i=0; i<transforms.size(); ++i)
    {
        const auto id = cameraId(i);
        auto& cam = metadata["cameras"][id];
        for(const auto* key : {"serial","settings"})
        {
            cam[key] = Value();
            if(input["cameras"].isObject() && input["cameras"][id].isObject())
                cam[key] = input["cameras"][id][key];
        }
        if(!present(cam["serial"]) || !present(cam["settings"]) ||
           cam["serial"].asString().starts_with("REPLACE-") ||
           !ids.insert(cam["serial"].asString()).second) cameras = false;
        auto& cal = metadata["calibrations"][id];
        const auto& supplied = input["calibrations"];
        if(supplied.isObject())
        {
            for(const auto& key : supplied.getMemberNames())
            {
                const auto& entry = supplied[key];
                if(!entry.isObject() || entry["camera"]!=id) continue;
                if(!cal.isNull()) { geometry = false; break; }
                cal = entry;
            }
        }
        const auto& wire = transforms[i];
        cal["camera"] = id;
        if(wire.automatic)
        {
            // Retain the actual setup separately. A supplied independent v1
            // mapping can still be used with the native, uncorrected pixels.
            auto& model=metadata["dartlens_alignment"][id];
            model["model"]="raw_radial_v1";
            model["k"]=wire.automatic->k;
            for(int n=0; n<9; ++n) model["A"][n/3][n%3]=wire.automatic->A.val[n];
            if(!cal.isMember("H720") && wire.automatic->k!=0 &&
               missing.find("radial")==std::string::npos)
                missing+="Nonzero radial fit needs separate v1 evidence. ";
        }
        if(!cal.isMember("H720") && wire.calibrated &&
           (!cal.isMember("lens") || cal["lens"]=="none"))
        {
            cal["method"] = wire.automatic ? "DartLens automatic k=0" : "Treblotron wire calibration";
            cal["lens"] = "none";
            cal["K"] = Value();
            cal["D"] = Value(Json::arrayValue);
            for(int n=0; n<9; ++n) cal["H720"][n/3][n%3] = wire.homography[n];
            for(auto p : wire.points)
            {
                Value pair;
                pair.append(p.x);
                pair.append(p.y);
                cal["wire_points"].append(pair);
            }
        }
        if(!validGeometry(cal)) geometry = false;
    }
    if(!cameras) missing += "Camera IDs/settings missing. ";
    if(!geometry) missing += "Calibration or measured landmarks missing/invalid.";
}
}
