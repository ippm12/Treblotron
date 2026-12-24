#include "dart/dart_board_geometry.hpp"
#include "vision/board_alignment.hpp"
#include <opencv2/imgcodecs.hpp>
#include <json/json.h>
#include <fstream>
#include <iostream>
#include <algorithm>
#include <chrono>

using namespace alignment;
namespace fs = std::filesystem;

static double median(std::vector<double> v)
{
    std::sort(v.begin(),v.end());
    return v.empty() ? -1 : (v[v.size()/2]+v[(v.size()-1)/2])/2;
}

// Recorded DartLens snapshots are external, read-only fixtures. Wire labels
// enter only after the cold fit, to simulate the click and evaluate accuracy.
int main(int argc,char** argv)
{
    std::vector<double> boundaries,bands,wires,margins,times;
    int failures=0,retries=0,warm=0,warmFailures=0;
    std::optional<Rig> previous;
    for(int folder=1; folder<argc; ++folder)
    for(const auto& file : fs::directory_iterator(argv[folder]))
    {
        if(file.path().extension()!=".json") continue;
        try
        {
            Json::Value meta;
            std::ifstream(file.path()) >> meta;
            auto& cams=meta["cameras"];
            Images raw;
            for(int i=0; i<3; ++i)
                raw[i]=cv::imread((file.path().parent_path()/cams[std::to_string(i)]["image"].asString()).string());
            auto start=std::chrono::steady_clock::now();
            auto c=fit(raw,{"cam0","cam1","cam2"},nullptr);
            Matrix H;
            for(int n=0; n<9; ++n) H.val[n]=cams["0"]["homography"][n].asDouble();
            std::optional<int> shift;
            for(double y : {130.,235.,155.,250.})
            {
                auto click=c.rig[0].model.forward(project(H.inv(),{360,y}),256);
                try { shift=clickShift(c.preview[0],click); }
                catch(const std::runtime_error&) { continue; }
                if(y!=130.) ++retries;
                break;
            }
            if(!shift) throw std::runtime_error("No clear simulated click");
            orient(c,raw,*shift);
            times.push_back(std::chrono::duration<double>(std::chrono::steady_clock::now()-start).count());
            for(int i=0; i<3; ++i)
            {
                auto& f=c.rig[i];
                if(i) margins.push_back(f.margin);
                std::vector<double> errors;
                const auto& pts=cams[std::to_string(i)]["wire_points"];
                for(int j=0; j<40; ++j)
                {
                    double a=(279+18*j)*CV_PI/180;
                    namespace T = DartBoardGeometry::Template;
                    Point q=center+T::SCALE_PX*(j<20 ? T::TRIPLE_OUTER : T::DOUBLE_OUTER)*Point(cos(a),sin(a));
                    errors.push_back(cv::norm(f.model.forward({pts[j][0].asDouble(),pts[j][1].asDouble()})-q));
                }
                wires.push_back(median(errors));
                if(wires.back()>12) std::cout<<"Check orientation "<<file.path()<<" camera "<<i<<" error "<<wires.back()<<"\n";
            }
            auto err=disagreement(render(raw,c.rig,290));
            boundaries.push_back(err[0]);
            bands.push_back(err[1]);
            if(boundaries.size()==1)
            {
                cv::Mat preview;
                cv::hconcat(c.preview.data(),3,preview);
                cv::imwrite("alignment-preview.png",preview);
                for(auto& f : c.rig) std::cout<<f.camera<<" k="<<f.model.k<<" margin="<<f.margin<<"\n";
            }
            if(previous)
            {
                try
                {
                    auto next=fit(raw,{"cam0","cam1","cam2"},&*previous);
                    if(next.oriented)
                    {
                        ++warm;
                        for(int i=0;i<3;++i)
                        {
                            Point top(360,70);
                            if(cv::norm(next.rig[i].model.forward(c.rig[i].model.source(top))-top)>10)
                                throw std::runtime_error("Warm fit diverged from independent cold fit");
                        }
                    }
                }
                catch(const std::exception& ex) { ++warmFailures; std::cout<<ex.what()<<std::endl; }
            }
            previous=c.rig;
        }
        catch(const std::exception& e) { ++failures; std::cout<<file.path()<<" "<<e.what()<<std::endl; }
    }
    std::cout<<boundaries.size()<<" completed ("<<retries<<" alternate clicks), "<<failures<<" failed. Median boundary "<<median(boundaries)
             <<" rings "<<median(bands)<<" wire "<<median(wires)<<" min margin "
             <<(margins.empty()?0:*std::min_element(margins.begin(),margins.end()))
             <<" median seconds "<<median(times)<<std::endl;
    std::cout<<warm<<" subsequent fits retained orientation, "<<warmFailures<<" warm errors\n";
    return boundaries.empty() || warmFailures;
}
