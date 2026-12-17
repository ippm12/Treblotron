#pragma once

#include "detect/board_geometry.hpp"
#include <filesystem>
#include <functional>
#include <optional>

namespace alignment
{
using namespace board;

struct Quality
{
    int boundaries=0, triple=0, doubles=0, sectors=0, iterations=0;
    double residual=0;
};
struct Fit
{
    Model model;
    std::vector<Quality> passes;
    double correlation=0, margin=0;
    cv::Mat descriptor;
    std::string camera;
};
using Rig = std::array<Fit,3>;
using Images = std::array<cv::Mat,3>; // native BGR
using Ids = std::array<std::string,3>;
struct Candidate
{
    Rig rig;
    Images preview, coverage;
    bool oriented=false;
    std::string reason;
};
struct Match { int shift; double score, margin; };

cv::Mat descriptor(const cv::Mat& preview, const cv::Mat& coverage);
Match match(const cv::Mat& reference, const cv::Mat& other);
int clickShift(const cv::Mat& preview, Point click);
Candidate fit(const Images& raw, const Ids& ids, const Rig* prior,
              const std::function<void(int)>& progress = {});
void orient(Candidate& result, const Images& raw, int shift);
Images render(const Images& raw, const Rig& rig, double scale);
std::array<double,2> disagreement(const Images& aligned);
Models models(const Rig& rig);
bool consistent(const Rig& rig, const Images& raw, const Ids& ids);

struct Saved
{
    bool automatic=false;
    std::optional<Rig> rig;
};
Saved read(const std::filesystem::path& file);
void save(const std::filesystem::path& file, const Saved& state);
std::filesystem::path configPath();
bool cameraSetupPending();
bool scoringReady();
bool setupFailed();
void setSetupFailed(bool failed);
bool snapshot(Images& raw, Ids& ids);
Candidate fitFresh(const Images& raw, const Ids& ids, const std::filesystem::path& file,
                   bool fromScratch, const std::function<void(int)>& progress={});
}
