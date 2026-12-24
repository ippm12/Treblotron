#pragma once

#include "detect/inference_backend.hpp"
#include "dart/dart_detection.hpp"
#include "detect/inference_capture.hpp"
#include "heatmap_peak.hpp"
#include <opencv2/imgproc.hpp>
#include <algorithm>
#include <cmath>
#include <cstring>

// One ordered three-camera stream. Only confirmed frames advance the cache.
// The original empty reference is also retained for the pickup check.
class TemporalPipeline
{
    using Model = InferenceBackend::Model;
    using Spec = InferenceBackend::ModelSpec;
    static constexpr int P=720*720, M=160*90, I=320*180, T=360*360;
    std::unique_ptr<Model> encoder, decoder;
    std::array<std::vector<float>,5> emptyFeatures;
    board::Maps rgbGrid, maskGrid;
    cv::Mat previewGrid;
    CameraTransforms installed;
    uint64_t revision = 0;
    unsigned slot = 0;
    static_assert(DARTS_PER_VISIT == 3, "The exported models have three history slots");

    static float canonical(int i, int size) { return (i+.5f)*(896.f/size)-88.5f; }

    // Equivalent to grid_sample with zero padding and align_corners=False.
    // Preserve fractional offsets at the tip rather than rounding to a cell.
    static float sample(const float* plane, int w, int h, cv::Point2f p)
    {
        if(!(p.x>-1 && p.x<w && p.y>-1 && p.y<h)) return 0;
        const int x=int(std::floor(p.x)), y=int(std::floor(p.y));
        const float dx=p.x-x, dy=p.y-y;
        auto at=[&](int i,int j){ return i>=0 && j>=0 && i<w && j<h ? plane[j*w+i] : 0.f; };
        return (1-dy)*((1-dx)*at(x,y)+dx*at(x+1,y))
                  +dy*((1-dx)*at(x,y+1)+dx*at(x+1,y+1));
    }

    bool grids()
    {
        const auto generation=calibrationGeneration();
        if(!rgbGrid[0].empty() && revision==generation) return true;
        const auto transforms=captureCameraTransforms();
        board::Maps rgb, mask;
        for(int c=0;c<3;++c)
        {
            auto& t=transforms[c];
            if(!t.automatic && !t.calibrated) return false;
            cv::Mat raw;
            if(t.automatic) raw=t.automatic->locatorMap();
            else
            {
                const auto inv=board::Matrix(t.homography.data()).inv();
                raw.create(720,720,CV_32FC2);
                for(int y=0;y<720;++y)
                    for(int x=0;x<720;++x)
                        raw.at<cv::Point2f>(y,x)=cv::Point2f(board::project(inv,
                            {canonical(x,720),canonical(y,720)}));
            }
            raw.convertTo(rgb[c],CV_32FC2,.25,-.375);
            raw.convertTo(mask[c],CV_32FC2,.125,-.4375);
        }
        if(generation!=calibrationGeneration()) return false;
        installed=transforms;
        revision=generation;
        rgbGrid=std::move(rgb);
        maskGrid=std::move(mask);
        previewGrid.create(360,360,CV_32FC2);
        for(int y=0;y<360;++y)
            for(int x=0;x<360;++x)
                previewGrid.at<cv::Point2f>(y,x)={(2*x+89.f)*360/896-.5f,(2*y+89.f)*360/896-.5f};
        return true;
    }

    bool stage(size_t first)
    {
        for(size_t i=0;i<5;++i)
            if(!decoder->stageFeature(first+i,*encoder,i)) return false;
        return true;
    }

public:
    std::unique_ptr<Model> locator;
    bool seeded=false;
    std::string precision;

    bool load(InferenceBackend& backend, const std::string& dir, bool quantized,
              const InferenceBackend::ProgressFn& progress, const std::atomic<bool>& abort)
    {
        precision=quantized ? "INT8" : "FP32";
        auto spec=[&](const std::string& name) {
            Spec s;
            s.onnxPath=dir+"/"+name+(quantized ? ".trt-qdq.onnx" : ".fp32.onnx");
            s.prebuiltPaths={dir+"/engines/"+name+".int8.plan"};
            return s;
        };
        auto enc=spec("encoder"), dec=spec("decoder"), loc=spec("locator");
        enc.inputs={{"rgb",{3,3,180,320}}};
        enc.outputs={{"level_0",{3,32,90,160}},{"level_1",{3,32,45,80}},
                     {"level_2",{3,64,23,40}},{"level_3",{3,160,12,20}},{"level_4",{3,400,6,10}}};
        dec.inputs={{"prior",{3,3,90,160}}};
        for(auto prefix:{"live_","ref_"})
            for(const auto& t:enc.outputs) dec.inputs.push_back({prefix+t.name,t.shape});
        dec.outputs={{"mask_logits",{3,1,90,160}}};
        loc.inputs={{"rgb",{1,3,3,720,720}},{"context",{1,3,4,720,720}},{"tips",{1,3,360,360}}};
        loc.outputs={{"event",{1}},{"heat",{1,360,360}}};
        auto build=[&](const Spec& s,float start,const char* name) {
            return backend.load(s,[=](float f,uint64_t i,const std::string&){
                if(progress) progress(start+.19f*f,i,name);
            },abort);
        };
        encoder=build(enc,.02f,"Loading temporal encoder");
        if(!encoder || abort.load()) return false;
        decoder=build(dec,.21f,"Loading temporal decoder");
        if(!decoder || abort.load()) return false;
        locator=build(loc,.40f,"Loading temporal locator");
        if(!locator || abort.load()) return false;
        reset();
        return true;
    }

    void clearSlots()
    {
        slot=0;
        std::fill_n(decoder->input(0),9*M,0.f);
        std::fill_n(locator->input(1),12*P,0.f);
        std::fill_n(locator->input(2),3*T,0.f);
    }

    void reset()
    {
        seeded=false;
        clearSlots();
    }

    bool changed()
    {
        const auto generation=calibrationGeneration();
        if(!seeded || revision==generation) return false;
        // A network reconnect republishes the same transforms. It must not
        // turn an occupied board into a fresh empty reference.
        const auto active=captureCameraTransforms();
        for(int i=0;i<3;++i)
        {
            const auto& a=active[i];
            const auto& b=installed[i];
            if(a.calibrated!=b.calibrated || a.homography!=b.homography ||
               bool(a.automatic)!=bool(b.automatic)) return true;
            if(a.automatic && (a.automatic->k!=b.automatic->k ||
               a.automatic->A!=b.automatic->A)) return true;
        }
        revision=generation;
        return false;
    }

    // On pickup, compare with the empty board so remaining darts are visible.
    void removing()
    {
        clearSlots();
        for(int i=0;i<5;++i)
        {
            decoder->restoreHostInput(6+i);
            std::copy(emptyFeatures[i].begin(),emptyFeatures[i].end(),decoder->input(6+i));
        }
    }

    bool refresh() { return stage(6) && decoder->wait(); }

    bool seed()
    {
        clearSlots();
        for(int i=0;i<5;++i)
        {
            auto features=encoder->output(i);
            emptyFeatures[i].assign(features,features+encoder->outputFloats(i));
        }
        seeded=stage(6) && decoder->wait();
        return seeded;
    }

    bool encode(const CameraImages& frames)
    {
        if(!grids()) return false;
        for(int c=0;c<3;++c)
        {
            if(frames[c].size()!=cv::Size(1280,720) || frames[c].type()!=CV_8UC3) return false;
            cv::Mat small;
            cv::resize(frames[c],small,{320,180},0,0,cv::INTER_AREA);
            auto dst=encoder->input(0)+3*c*I;
            for(int i=0;i<I;++i)
                for(int k=0;k<3;++k) dst[k*I+i]=small.data[3*i+k]/255.f;
        }
        encoder->deviceOutputsOnly(seeded);
        return encoder->run();
    }

    bool segment(cv::Mat* masks)
    {
        if(!stage(1) || !decoder->run()) return false;
        for(int c=0;c<3;++c)
        {
            const auto logits=decoder->output(0)+c*M;
            masks[c].create(90,160,CV_32F);
            for(int j=0;j<M;++j)
            {
                if(!std::isfinite(logits[j])) return false;
                masks[c].ptr<float>()[j]=1.f/(1.f+std::exp(-logits[j]));
            }
        }
        return true;
    }

    // A pickup can leave several darts or an out-of-range dart. The locator
    // expects a single new contact, so check the raw segmentations directly.
    static bool occupied(const cv::Mat* masks)
    {
        constexpr int minArea = 16; // connected pixels at 160 x 90
        cv::Mat binary, labels, stats, centroids;
        for(int c=0;c<3;++c)
        {
            cv::compare(masks[c],.5,binary,cv::CMP_GE);
            if(cv::countNonZero(binary)<minArea) continue;
            const int n=cv::connectedComponentsWithStats(binary,labels,stats,centroids,8);
            for(int i=1;i<n;++i)
                if(stats.at<int>(i,cv::CC_STAT_AREA)>=minArea) return true;
        }
        return false;
    }

    bool locate(const cv::Mat* masks)
    {
        const auto rgb=encoder->input(0);
        auto dst=locator->input(0), context=locator->input(1);
        cv::parallel_for_(cv::Range(0,3*720),[&](const cv::Range& range){
            for(int r=range.start;r<range.end;++r)
            {
                const int c=r/720, y=r%720;
                auto a=maskGrid[c].ptr<cv::Point2f>(y);
                auto b=rgbGrid[c].ptr<cv::Point2f>(y);
                for(int x=0;x<720;++x)
                {
                    const int j=y*720+x;
                    const float prob=sample(masks[c].ptr<float>(),160,90,a[x]);
                    context[4*c*P+j]=prob;
                    for(int k=0;k<3;++k)
                        dst[(3*c+k)*P+j]=prob*sample(rgb+(3*c+k)*I,320,180,b[x]);
                }
            }
        });
        return locator->submit();
    }

    bool accept(float tx,float ty,const cv::Mat* masks)
    {
        if(slot >= DARTS_PER_VISIT || !stage(6) || !decoder->wait()) return false;
        for(int c=0;c<3;++c)
        {
            std::copy_n(masks[c].ptr<float>(),M,decoder->input(0)+(3*c+slot)*M);
            auto current=locator->input(1)+4*c*P;
            std::copy_n(current,P,current+(slot+1)*P);
        }
        auto tip=locator->input(2)+slot*T;
        for(int y=0;y<360;++y)
            for(int x=0;x<360;++x)
            {
                const float dx=canonical(x,360)-tx, dy=canonical(y,360)-ty;
                tip[y*360+x]=std::exp(-(dx*dx+dy*dy)/50.f);
            }
        ++slot;
        return true;
    }

    cv::Point2f refine(DartHeatmapPeak peak) const
    {
        const int x=int(peak.index%360),y=int(peak.index/360);
        float sum=0;
        cv::Point2f result{};
        for(int r=std::max(0,y-2);r<=std::min(359,y+2);++r)
            for(int c=std::max(0,x-2);c<=std::min(359,x+2);++c)
            {
                const float w=std::exp(locator->output(1)[360*r+c]-peak.logit);
                result+=cv::Point2f(canonical(c,360),canonical(r,360))*w;
                sum+=w;
            }
        return result*(1.f/sum);
    }

    void unpad(std::vector<float>& heat) const
    {
        cv::Mat raw(360,360,CV_32F,heat.data()), canonicalHeat;
        cv::remap(raw,canonicalHeat,previewGrid,cv::Mat(),cv::INTER_LINEAR);
        canonicalHeat.copyTo(raw);
    }
};
