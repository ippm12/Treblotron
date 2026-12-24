#include "dart/dart_board_geometry.hpp"
#include "alignment_screen.hpp"
#include "calibration.hpp"
#include "detect/inference_capture.hpp"
#include "game_lib/game_manager.hpp"
#include "game_lib/game_helpers.hpp"
#include "games/main_menu.hpp"
#include "game_lib/components/render_cached_texture.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/components/render_text.hpp"
#include "frame/render_queue.hpp"
#include <opencv2/imgproc.hpp>
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <thread>

namespace
{
constexpr float left=68, top=132, size=720;
constexpr Color white{244,247,251}, muted{191,200,213}, amber{255,198,104};
struct Button { float x,y,w; const char* label; SDL_Keycode key; };
constexpr Button controls[] = {
    {880,478,444,"Accept all    Enter",SDLK_RETURN},
    {1344,478,444,"Identify 20 again    C",SDLK_C},
    {880,574,444,"Next view    Tab",SDLK_TAB},
    {1344,574,444,"Toggle guides    G",SDLK_G},
    {880,670,444,"Fresh frames    R",SDLK_R},
    {1344,670,444,"Manual wires    M",SDLK_M},
    {880,766,444,"Back    Esc",SDLK_ESCAPE},
    {1344,766,444,"Start over    S",SDLK_S}
};
}

Status AlignmentScreen::init(FrameID id)
{
    m_frameId=id;
    title=loadFont("assets/fonts/Roboto-Regular.ttf",52);
    body=loadFont("assets/fonts/Roboto-Regular.ttf",29);
    texture=SDL_CreateTexture(getFrameRenderer(id),SDL_PIXELFORMAT_BGR24,SDL_TEXTUREACCESS_STREAMING,720,720);
    if(!texture || title==INVALID_FONT_ID || body==INVALID_FONT_ID) return STATUS_ERROR_GENERIC;
    setFrameKeyRepeat(id,false);
    retry();
    return STATUS_OK;
}

void AlignmentScreen::retry(bool scratch)
{
    fromScratch=scratch;
    candidate={};
    raw={};
    phase=Phase::Waiting;
    elapsed=0;
    status="Clear the board and keep all three cameras still.";
    for(unsigned i=0; i<3; ++i) baseline[i]=getCameraFrameSequence(i);
}

void AlignmentScreen::update(float dt)
{
    using namespace alignment;
    if(phase==Phase::Waiting)
    {
        if(cameraSetupPending()) return;
        if(getCameraCount()!=3)
        {
            phase=Phase::Failed;
            status="Auto fit needs three cameras. Connect them and restart, or use Manual wires.";
            return;
        }
        elapsed+=dt;
        for(unsigned i=0; i<3; ++i)
            if(getCameraFrameSequence(i)<=baseline[i])
            {
                if(elapsed>3)
                {
                    phase=Phase::Failed;
                    setSetupFailed(true);
                    status="Camera "+std::to_string(i)+" has no fresh image. Check the connection.";
                }
                return;
            }
        // Keep the existing camera threads alive through worker shutdown.
        // Application teardown can release the vision source before the game.
        if(!cameraLease)
        {
            initializeCameraSystem();
            cameraLease=true;
        }
        phase=Phase::Fitting;
        progress=0;
        worker=std::async(std::launch::async,[this] {
            Ids ids;
            if(!snapshot(raw,ids)) throw std::runtime_error("Camera unavailable. Retry with three live views.");
            candidate=fitFresh(raw,ids,configPath(),fromScratch,[this](int n){progress=n;});
        });
    }
    if(!worker.valid() || worker.wait_for(std::chrono::seconds(0))!=std::future_status::ready) return;
    try
    {
        worker.get();
        if(phase==Phase::Saving) setSetupFailed(false);
        if(phase==Phase::Saving || leave)
        {
            resetVisionDarts();
            loadGame(std::make_shared<MainMenu>());
            return;
        }
        phase=candidate.oriented ? Phase::Review : Phase::Identify;
        status=candidate.reason;
        view=0;
        display();
    }
    catch(const std::exception& e)
    {
        setSetupFailed(true);
        if(leave) { loadGame(std::make_shared<MainMenu>()); return; }
        phase=Phase::Failed;
        status=e.what();
    }
}

void AlignmentScreen::display()
{
    cv::Mat picture;
    if(view==3)
    {
        cv::Mat channels[3];
        for(unsigned i=0; i<3; ++i)
            cv::cvtColor(candidate.preview[i],channels[2-i],cv::COLOR_BGR2GRAY);
        cv::merge(channels,3,picture);
        for(auto& footprint : candidate.coverage) picture.setTo(cv::Scalar(50,50,50),footprint==0);
    }
    else
    {
        picture=candidate.preview[view].clone();
        picture.setTo(cv::Scalar(50,50,50),candidate.coverage[view]==0);
    }
    if(grid && phase==Phase::Review)
    {
        cv::Mat overlay=picture.clone();
        const cv::Scalar guide(245,230,0);
        namespace T = DartBoardGeometry::Template;
        for(double r : {T::BULL_INNER,T::BULL_OUTER,T::TRIPLE_INNER,T::TRIPLE_OUTER,
                        T::DOUBLE_INNER,T::DOUBLE_OUTER})
            cv::circle(overlay,{360*16,360*16},cvRound(256*r*16),guide,1,cv::LINE_AA,4);
        for(int j=0;j<20;++j)
        {
            double a=(279+18*j)*CV_PI/180;
            board::Point unit(cos(a),sin(a));
            cv::line(overlay,board::center+256*T::BULL_OUTER*unit,
                     board::center+256*T::DOUBLE_OUTER*unit,guide,1,cv::LINE_AA);
        }
        cv::addWeighted(overlay,.75,picture,.25,0,picture);
    }
    SDL_UpdateTexture(texture,nullptr,picture.data,static_cast<int>(picture.step[0]));
}

void AlignmentScreen::accept()
{
    phase=Phase::Saving;
    status.clear();
    worker=std::async(std::launch::async,[this] {
        std::array<uint64_t,3> sequences{};
        for(unsigned i=0;i<3;++i) sequences[i]=getCameraFrameSequence(i);
        auto models=alignment::models(candidate.rig);
        auto maps=board::prepare(models);
        const auto deadline=std::chrono::steady_clock::now()+std::chrono::seconds(1);
        for(unsigned i=0;i<3;++i)
            while(getCameraFrameSequence(i)<=sequences[i])
            {
                if(std::chrono::steady_clock::now()>=deadline)
                    throw std::runtime_error("Camera "+std::to_string(i)+" stopped. Retry before saving.");
                std::this_thread::sleep_for(std::chrono::milliseconds(5));
            }
        alignment::Images live;
        alignment::Ids ids;
        if(!alignment::snapshot(live,ids) || !alignment::consistent(candidate.rig,live,ids))
            throw std::runtime_error("The live rig no longer matches. Clear the board and retry.");
        alignment::save(alignment::configPath(),{true,candidate.rig});
        activateBoardAlignment(models,std::move(maps));
    });
}

void openManualWireCalibration()
{
    // Keep the accepted automatic rig as a seed even when wires are active.
    try
    {
        auto saved=alignment::read(alignment::configPath());
        if(saved.automatic)
        {
            saved.automatic=false;
            alignment::save(alignment::configPath(),saved);
        }
    }
    catch(const std::exception& e)
    {
        LOG_WARNING(VISION_LOG_ID,"Manual wires for this run only: {}",e.what());
    }
    selectWireCalibration();
    alignment::setSetupFailed(false);
    resetVisionDarts();
    loadGame(std::make_shared<CalibrationScreen>());
}

void AlignmentScreen::render()
{
    auto text=[&](std::string value,float x,float y,Color color=white,bool heading=false) {
        if(value.empty()) return;
        auto line=std::make_shared<RenderText>();
        line->m_fontId=heading ? title : body;
        int w=0,h=0;
        TTF_GetStringSize(getFont(line->m_fontId),value.c_str(),0,&w,&h);
        line->m_scaleX=line->m_scaleY=std::min(1.f,(1840-x)/std::max(1,w));
        line->m_color=color;
        line->m_text=std::move(value);
        line->m_rotation=0;
        line->m_x=x; line->m_y=y; line->m_z=12;
        renderQueueAdd(m_frameId,line);
    };
    text("Board Alignment",left,32,white,true);
    const bool review=phase==Phase::Review;
    if(review || phase==Phase::Identify)
    {
        auto image=std::make_shared<RenderCachedTexture>();
        image->m_texture=texture;
        image->m_x=left; image->m_y=top; image->m_z=10;
        image->m_width=image->m_height=size;
        renderQueueAdd(m_frameId,image);
    }
    if(review)
    {
        text(view==3 ? "RGB agreement" : "Camera "+std::to_string(view),880,134,white,true);
        text("Verify 20 at the top, then 1 and 18 clockwise.",880,225);
        text("Check 6 right, 3 bottom, 11 left and ring guides in each view.",880,276);
        text("1 / 2 / 3    Cameras      4    RGB agreement      Gray    No coverage",880,337,muted);
        text("Number match margins     c1   "+std::to_string(candidate.rig[1].margin)+
             "      c2   "+std::to_string(candidate.rig[2].margin),880,393,muted);
    }
    else if(phase==Phase::Identify)
    {
        text("Camera 0    /    Find 20",880,134,white,true);
        text("Use the printed number to locate the dark 20 wedge.",880,230);
        text("Click inside its black single bed, away from the wires.",880,285);
        text("Avoid the number itself, the bull and the colored rings.",880,340,muted);
    }
    else
    {
        std::string message;
        switch(phase)
        {
            case Phase::Waiting: message="Waiting for fresh images"; break;
            case Phase::Fitting:
                message=progress<3 ? "Fitting camera "+std::to_string(progress.load()) :
                                     "Checking orientation";
                break;
            case Phase::Orienting: message="Matching printed numbers"; break;
            case Phase::Saving: message="Checking live views and saving"; break;
            default: message="Alignment paused"; break;
        }
        text(message,left,255,phase==Phase::Failed ? amber : white,true);
        text("Keep the entire board in view, including the numbers.",left,360,muted);
        text("Clear the board. All three red bulls must be visible.",left,410,muted);
    }
    text(status,880,400,amber);
    for(const auto& b : controls)
    {
        if(!review && b.y<670) continue;
        if((worker.valid() && b.key!=SDLK_ESCAPE) || phase==Phase::Saving) continue;
        auto box=std::make_shared<RenderShape>();
        box->m_type=ShapeType::Box;
        box->m_color=b.key==SDLK_RETURN ? Color{18,119,96} :
                     b.key==SDLK_S ? Color{24,100,157} : Color{63,77,95};
        box->m_x=b.x; box->m_y=b.y; box->m_z=10;
        box->m_width=b.w; box->m_height=76;
        renderQueueAdd(m_frameId,box);
        text(b.label,b.x+25,b.y+19);
    }
}

void AlignmentScreen::onMouseClick(float x,float y,uint8_t button)
{
    if(button!=SDL_BUTTON_LEFT) return;
    for(auto& control : controls)
        if(x>=control.x && x<control.x+control.w && y>=control.y && y<control.y+76)
        {
            onKeyDown(control.key);
            return;
        }
    if(phase!=Phase::Identify || x<left || x>=left+size || y<top || y>=top+size) return;
    try
    {
        int shift=alignment::clickShift(candidate.preview[0],{(x-left)*720/size,(y-top)*720/size});
        status.clear();
        phase=Phase::Orienting;
        worker=std::async(std::launch::async,[this,shift] { alignment::orient(candidate,raw,shift); });
    }
    catch(const std::exception& e) { status=e.what(); }
}

void AlignmentScreen::onKeyDown(uint32_t key)
{
    if(phase==Phase::Saving) return;
    if(worker.valid()) { if(key==SDLK_ESCAPE) leave=true; return; }
    if(key==SDLK_ESCAPE) { loadGame(std::make_shared<MainMenu>()); return; }
    if(key==SDLK_M && !alignment::cameraSetupPending()) { openManualWireCalibration(); return; }
    if(key==SDLK_S) { retry(true); return; }
    if(key==SDLK_R) { retry(); return; }
    if(phase!=Phase::Review) return;
    if(key==SDLK_RETURN || key==SDLK_KP_ENTER) { accept(); return; }
    if(key==SDLK_C) { phase=Phase::Identify; view=0; }
    else if(key==SDLK_TAB) view=(view+1)%4;
    else if(key>=SDLK_1 && key<=SDLK_4) view=key-SDLK_1;
    else if(key==SDLK_G) grid=!grid;
    display();
}

void AlignmentScreen::onGamepadButton(uint8_t button,bool pressed)
{
    if(!pressed) return;
    switch(button)
    {
        case SDL_GAMEPAD_BUTTON_SOUTH: onKeyDown(SDLK_RETURN); break;
        case SDL_GAMEPAD_BUTTON_EAST: onKeyDown(SDLK_ESCAPE); break;
        case SDL_GAMEPAD_BUTTON_WEST: onKeyDown(SDLK_R); break;
        case SDL_GAMEPAD_BUTTON_NORTH: onKeyDown(SDLK_M); break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER: onKeyDown(SDLK_S); break;
        case SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER: onKeyDown(SDLK_TAB); break;
    }
}

void AlignmentScreen::shutdown()
{
    if(worker.valid()) worker.wait();
    if(cameraLease) shutdownCameraSystem();
    setFrameKeyRepeat(m_frameId,true);
    SDL_DestroyTexture(texture);
    unloadFont(body);
    unloadFont(title);
}
