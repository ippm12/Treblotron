#include "vision/board_alignment.hpp"
#include <json/json.h>
#include <fstream>
#include <set>

namespace alignment
{
namespace fs = std::filesystem;
using Json::Value;

Candidate fitFresh(const Images& raw,const Ids& ids,const fs::path& file,
                   bool fromScratch,const std::function<void(int)>& progress)
{
    Saved saved;
    if(!fromScratch)
    {
        try { saved=read(file); }
        catch(const std::exception&) { /* Invalid prior. Require a fresh label. */ }
    }
    return fit(raw,ids,saved.rig ? &*saved.rig : nullptr,progress);
}
namespace
{
void check(bool ok)
{
    if(!ok) throw std::runtime_error("Invalid saved alignment. Refit all three views");
}
double number(const Value& v)
{
    check(v.isNumeric() && std::isfinite(v.asDouble()));
    return v.asDouble();
}
}

Saved read(const fs::path& file)
{
    if(!fs::exists(file)) return {};
    std::ifstream in(file,std::ios::binary);
    Value doc;
    in >> doc;
    check(doc["version"]==1 && doc["model"]=="raw_radial_v1" && doc["width"]==1280 &&
          doc["height"]==720 && doc["divisor"]==640 && doc["radius"]==290 &&
          doc["top"]==20 && doc["clockwise"]==true && doc["automatic"].isBool());
    Saved state;
    state.automatic=doc["automatic"].asBool();
    const auto& cams=doc["cameras"];
    if(!state.automatic && cams.isNull()) return state;
    check(cams.isArray() && cams.size()==3);
    auto& rig=state.rig.emplace();
    std::set<std::string> ids;
    for(int i=0;i<3;++i)
    {
        auto& f=rig[i];
        const auto& c=cams[i];
        f.camera=c["camera"].asString();
        check(!f.camera.empty() && ids.insert(f.camera).second);
        for(int n=0;n<9;++n) f.model.A.val[n]=number(c["A"][n]);
        f.model.k=number(c["k"]);
        f.model.validate();
        f.correlation=number(c["correlation"]);
        f.margin=number(c["margin"]);
        check(c["passes"].isArray() && c["passes"].size()==4);
        for(const auto& pass : c["passes"])
            f.passes.push_back({pass["boundaries"].asInt(),pass["triple"].asInt(),pass["double"].asInt(),
                                pass["sectors"].asInt(),pass["iterations"].asInt(),number(pass["residual"])});
        f.descriptor.create(14,1000,CV_32F);
        const auto& features=c["numbers"];
        check(features.isArray() && features.size()==14000);
        for(int n=0; n<14000; ++n) f.descriptor.ptr<float>()[n]=static_cast<float>(number(features[n]));
        check(std::abs(cv::norm(f.descriptor)-1)<.001);
    }
    return state;
}

void save(const fs::path& file,const Saved& state)
{
    Value doc;
    doc["version"]=1;
    doc["model"]="raw_radial_v1";
    doc["width"]=1280;
    doc["height"]=720;
    doc["divisor"]=640;
    doc["radius"]=290;
    doc["top"]=20;
    doc["clockwise"]=true;
    doc["automatic"]=state.automatic;
    if(state.rig)
    {
        for(auto& f : *state.rig)
        {
            auto& c=doc["cameras"].append(Value(Json::objectValue));
            c["camera"]=f.camera;
            c["k"]=f.model.k;
            for(double v : f.model.A.val) c["A"].append(v);
            c["margin"]=f.margin;
            c["correlation"]=f.correlation;
            for(auto q : f.passes)
            {
                auto& pass=c["passes"].append(Value(Json::objectValue));
                pass["boundaries"]=q.boundaries;
                pass["triple"]=q.triple;
                pass["double"]=q.doubles;
                pass["sectors"]=q.sectors;
                pass["residual"]=q.residual;
                pass["iterations"]=q.iterations;
            }
            check(f.descriptor.size()==cv::Size(1000,14) && f.descriptor.type()==CV_32F);
            for(auto v : cv::Mat_<float>(f.descriptor)) c["numbers"].append(v);
        }
    }
    fs::path temp=file;
    temp+=".tmp";
    Json::StreamWriterBuilder builder;
    builder["indentation"]="";
    std::ofstream out(temp,std::ios::binary);
    out << Json::writeString(builder,doc);
    out.close();
    if(!out) throw std::runtime_error("Cannot write calibration file");
    read(temp); // check complete, readable data before replacing the last good rig
    fs::rename(temp,file);
}
}
