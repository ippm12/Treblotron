#include "dart/dart_board_geometry.hpp"
#include "dart/dart_defs.hpp"
#include "vision/board_alignment.hpp"
#include "detect/inference_capture.hpp"
#include "alignment_screen.hpp"
#include "games/main_menu.hpp"
#include "game_lib/game_registry.hpp"
#include "players/players.hpp"
#include "vision/vision.hpp"
#include "../../training_manifest.hpp"
#include "net/dart_protocol.hpp"
#include "frame/render_queue.hpp"
#include <opencv2/imgproc.hpp>
#include <SDL3/SDL.h>
#include <cassert>
#include <fstream>
#include <iostream>

using namespace alignment;
namespace T = DartBoardGeometry::Template;
namespace fs = std::filesystem;

static void rejects(auto action)
{
    bool rejected=false;
    try { action(); }
    catch(const std::exception&) { rejected=true; }
    assert(rejected);
}

static void geometry()
{
    // Independent probes just beyond each old edge, in the saved 720 grid.
    auto ring=[](double px){return polarToRing(float(px/T::DOUBLE_OUTER_PX));};
    assert(ring(167)==DartRing::InnerSingle && ring(168)==DartRing::Triple);
    assert(ring(184)==DartRing::Triple && ring(185)==DartRing::OuterSingle);
    assert(ring(274)==DartRing::OuterSingle && ring(275)==DartRing::Double);
    assert(ring(291)==DartRing::Double && !ring(292));
    assert(polarToRing(1.0f)==DartRing::Double);
    assert(std::abs(T::DOUBLE_OUTER_PX-291.71441176)<1e-6);
    Model model{Matrix(640./290,0,0, 0,640./290,0, 0,0,1),0};
    assert(cv::norm(model.forward({640,70})-Point(360,70))<1e-6);
    assert(cv::norm(model.forward({640,70},256)-Point(360,104))<1e-6);
    for(double k : {0.,.06,-.07})
    {
        model.k=k;
        model.A(2,0)=.12;
        model.validate();
        for(auto p : {origin,Point(0,0),Point(1279,719),Point(600,80),Point(510,230)})
            for(double scale : {290,256})
                assert(cv::norm(model.source(model.forward(p,scale),scale)-p)<1e-4);
    }
    Model bad=model;
    bad.k=-.4;
    rejects([&] { bad.validate(); });
    bad=model;
    bad.A(0,0)*=-1;
    rejects([&] { bad.validate(); });
    cv::Mat signal(14,1000,CV_32F);
    cv::randn(signal,0,1);
    signal/=cv::norm(signal);
    cv::Mat twice;
    cv::hconcat(signal,signal,twice);
    for(int m=0;m<10;++m)
    {
        auto other=twice.colRange(1000-m*100,2000-m*100);
        auto score=match(signal,other);
        assert(score.shift==m && score.margin>.8);
    }
    cv::Mat blank(720,720,CV_8UC3,cv::Scalar::all(20));
    assert(clickShift(blank,center+200*Point(sin(CV_PI/5),-cos(CV_PI/5)))==1);
    rejects([&] { clickShift(blank,center); });
    rejects([&] { clickShift(blank,{360,110}); });
    rejects([&] { descriptor(blank,cv::Mat(720,720,CV_8U,cv::Scalar(255))); });
}

// Draw a front-facing board analytically, including a non-repeating printed
// band separate from the geometry. Generate the camera poses independently.
static Images boards(int dx=0, int turns=0)
{
    cv::Mat image(720,720,CV_8UC3,cv::Scalar(25,25,25));
    const cv::Vec3b red(12,20,210),green(40,160,32);
    for(int y=0; y<720; ++y)
    for(int x=0; x<720; ++x)
    {
        Point d=Point(x,y)-center;
        double r=cv::norm(d)/256;
        int j=cvRound((atan2(d.y,d.x)+CV_PI/2)*10/CV_PI);
        if(r<=T::DOUBLE_OUTER) image.at<cv::Vec3b>(y,x)=r<T::BULL_INNER ? red : r<T::BULL_OUTER ? green :
            (r>T::DOUBLE_INNER || (r>T::TRIPLE_INNER && r<T::TRIPLE_OUTER)) ? (j%2 ? green : red) :
            (j%2 ? cv::Vec3b(196,196,196) : cv::Vec3b(28,28,28));
    }
    for(int j=0;j<20;++j)
    {
        double a=j*CV_PI/10;
        cv::putText(image,std::to_string(j+1),center+282*Point(sin(a),-cos(a))+Point(-12,9),
                    cv::FONT_HERSHEY_SIMPLEX,.8,cv::Scalar::all(240),2,cv::LINE_AA);
    }
    Images raw;
    for(int i=0; i<3; ++i)
    {
        Matrix h=Matrix(1,0,640+dx,0,1,360,0,0,1)*rotation((turns+3*i)*CV_PI/5)*
                 Matrix(1,0,-360,0,1,-360,0,0,1);
        cv::warpPerspective(image,raw[i],h,{1280,720});
    }
    return raw;
}

static void legacy(const Rig& rig)
{
    initializeWireCalibration();
    for(unsigned i=0;i<40;++i)
    {
        double a=(279+18*i)*CV_PI/180;
        Point p=origin+256*(i<20 ? T::TRIPLE_OUTER : T::DOUBLE_OUTER)*Point(cos(a),sin(a));
        addWirePoint(0,float(p.x),float(p.y));
    }
    double h[9];
    assert(getCameraHomography(0,h));
    auto m=models(rig);
    m[0].k=.04;
    DartHello hello,parsed;
    auto& payload=hello.alignment.emplace();
    for(int i=0;i<3;++i)
    {
        std::copy_n(m[i].A.val,9,payload[i].data());
        payload[i][9]=m[i].k;
    }
    auto bytes=dartHelloPayload(hello);
    assert(dartParseHello(bytes,parsed) && parsed.alignment==hello.alignment);
    bytes.pop_back();
    assert(!dartParseHello(bytes,parsed));
    hello.alignment.reset();
    hello.wirePointsXY={{10,20,30,40}};
    assert(dartParseHello(dartHelloPayload(hello),parsed));
    assert(!parsed.alignment && parsed.wirePointsXY==hello.wirePointsXY);
    activateBoardAlignment(m,prepare(m));
    assert(!getCameraHomography(0,h));
    cv::Mat raw(720,1280,CV_8U,cv::Scalar(0)),result;
    cv::circle(raw,{640,360},120,cv::Scalar(73),-1);
    assert(warpCameraMask(0,raw,result));
    assert(cv::countNonZero((result!=0) & (result!=73))==0);
    auto snapshot=captureCameraTransforms();
    assert(snapshot[0].automatic->k==.04 && !snapshot[0].calibrated);
    training::Setup setup("absent.json",snapshot);
    assert(!setup.missing.empty() && !setup.metadata["calibrations"]["c0"].isMember("H720"));
    assert(setup.metadata["dartlens_alignment"]["c0"]["k"].asDouble()==.04);
    selectWireCalibration();
    assert(getCameraHomography(0,h) && getWirePointCount(0)==40);
    shutdownWireCalibration();
}

static void screen(const Images& raw,const Candidate& provisional,Point click)
{
    assert(initializeFrameModule()==STATUS_OK);
    FrameID id;
    assert(createNewFrame("Alignment",1920,1080,id)==STATUS_OK);
    assert(initializePlayersModule()==STATUS_OK);
    if(visionHasDetector())
    {
        MainMenu menu;
        assert(menu.init(id)==STATUS_OK);
        menu.update(0);
        assert(menu.m_showFirstRun && !alignment::scoringReady());
        renderQueueClearFrame(id,40,40,40);
        menu.render();
        assert(renderQueueDrawFlush(id)==STATUS_OK);
        menu.onKeyDown(SDLK_ESCAPE);
        assert(!menu.m_showFirstRun);
        menu.openCard();
        assert(menu.m_state==MenuState::PlayerSettings);
        menu.m_state=MenuState::GameSettings;
        menu.m_selectedGameIndex=0;
        auto game=getRegisteredGames().front();
        menu.m_settingChoices.assign(game.settings.size(),0);
        if(game.updateSettings) game.updateSettings(game.settings,menu.m_settingChoices);
        menu.m_settingsCursor=static_cast<int>(game.settings.size());
        menu.onKeyDown(SDLK_RETURN);
        assert(menu.m_state==MenuState::CardGrid && menu.m_showFirstRun);
        menu.shutdown();
    }
    AlignmentScreen ui;
    assert(ui.init(id)==STATUS_OK);
    ui.update(4);
    assert(ui.phase==AlignmentScreen::Phase::Failed);
    assert(!ui.worker.valid()); // missing cameras never initiate fitting
    ui.onMouseClick(1430,805,1);
    assert(ui.fromScratch && ui.phase==AlignmentScreen::Phase::Waiting);
    ui.onKeyDown(SDLK_R);
    assert(!ui.fromScratch && ui.phase==AlignmentScreen::Phase::Waiting);
    ui.raw=raw;
    ui.candidate=provisional;
    ui.phase=AlignmentScreen::Phase::Identify;
    ui.display();
    ui.onMouseClick(68+360,132+360,1);
    assert(!ui.worker.valid());
    ui.onMouseClick(68+click.x,132+click.y,1);
    assert(ui.worker.valid());
    ui.worker.wait();
    ui.update(0);
    assert(ui.phase==AlignmentScreen::Phase::Review);
    ui.onKeyDown(SDLK_4);
    assert(ui.view==3);
    renderQueueClearFrame(id,40,40,40);
    ui.render();
    assert(renderQueueDrawFlush(id)==STATUS_OK);
    ui.onKeyDown(SDLK_C);
    assert(ui.phase==AlignmentScreen::Phase::Identify);
    ui.onMouseClick(1430,805,1);
    assert(ui.fromScratch && !ui.candidate.oriented && ui.raw[0].empty());
    ui.shutdown();
    deleteFrame(id);
    shutdownPlayersModule();
    shutdownFrameModule();
}

int main()
{
    geometry();
    Ids ids={"a","b","c"};
    auto raw=boards();
    auto c=fit(raw,ids,nullptr);
    assert(!c.oriented);
    Point click=c.rig[0].model.forward({640,160},256);
    screen(raw,c,click);
    orient(c,raw,clickShift(c.preview[0],click));
    assert(c.oriented && consistent(c.rig,raw,ids));
    const fs::path path="fixture.json";
    save(path,{true,c.rig});
    auto state=read(path);
    assert(state.automatic && state.rig);
    auto& saved=*state.rig;
    auto moved=boards(4);
    auto next=fitFresh(moved,ids,path,false);
    assert(next.oriented);
    assert(cv::norm(next.rig[0].model.source(center)-Point(644,360))<1);
    assert(cv::norm(next.rig[0].model.source(center)-saved[0].model.source(center))>3);
    auto restarted=fitFresh(moved,ids,path,true);
    assert(!restarted.oriented && cv::norm(restarted.rig[0].model.source(center)-Point(644,360))<1);
    assert(read(path).rig->at(0).model.A==saved[0].model.A);
    assert(!fit(raw,{"b","a","c"},&saved).oriented);
    assert(!fit(boards(40),ids,&saved).oriented);
    assert(!fit(boards(0,1),ids,&saved).oriented);
    assert(!consistent(saved,boards(0,1),ids));
    auto corrupt=saved;
    corrupt[1].model.k=-1;
    rejects([&] { save(path,{true,corrupt}); });
    assert(read(path).automatic);
    save(path,{false,saved});
    assert(!read(path).automatic && read(path).rig);
    legacy(saved);
    cv::flip(raw[1],raw[1],1);
    rejects([&] { auto bad=fit(raw,ids,nullptr); orient(bad,raw,0); });
    raw[0].setTo(cv::Scalar::all(0));
    rejects([&] { fit(raw,ids,&saved); });
    std::cout<<"PASS geometry, orientation, refit, restore, rollback, legacy, masks, capture and screen\n";
}
