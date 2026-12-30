#include "game_lib/palette.hpp"
#include "training_screen.hpp"
#include "vision/vision.hpp"
#include "game_lib/game_manager.hpp"
#include "game_lib/game_helpers.hpp"
#include "games/main_menu.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/components/render_text.hpp"
#include "game_lib/components/render_cached_texture.hpp"
#include "frame/render_queue.hpp"
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <opencv2/imgcodecs.hpp>
#include <opencv2/imgproc.hpp>
#include <algorithm>

namespace
{
using training::Event;
constexpr Color white=Palette::TEXT, muted=Palette::TEXT_DIM, amber=Palette::WARNING, green=Palette::SELECT;
struct Button
{
    float x, width;
    const char* text;
    SDL_Keycode key;
    SDL_GamepadButton pad;
    Event event;
};
constexpr Button buttons[] = {
    {60, 678, "Capture    Space / A", SDLK_SPACE, SDL_GAMEPAD_BUTTON_SOUTH, Event::Hit},
    {758, 240, "Miss    M / X", SDLK_M, SDL_GAMEPAD_BUTTON_WEST, Event::Miss},
    {1018, 240, "Bounce    B / Y", SDLK_B, SDL_GAMEPAD_BUTTON_NORTH, Event::Bounce},
    {1278, 302, "Uncertain    U / LB", SDLK_U, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, Event::Uncertain},
    {1600, 260, "Reset    R / RB", SDLK_R, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, Event::Reset}
};
constexpr float buttonY = 612, buttonH = 98;
}

Status TrainingScreen::init(FrameID id)
{
    m_frameId = id;
    title = loadFont("assets/fonts/Roboto-Regular.ttf",52);
    body = loadFont("assets/fonts/Roboto-Regular.ttf",28);
    if(title==INVALID_FONT_ID || body==INVALID_FONT_ID) return STATUS_ERROR_GENERIC;
    root = appDataPath("training");
    buffer = std::make_shared<training::Buffer>();
    capture = std::make_unique<training::Capture>(root,appDataPath("config/training.json"),
                                                  captureCameraTransforms(),buffer);
    setFrameKeyRepeat(id,false);
    training::setTrainingBuffer(buffer);
    resetVisionDarts();
    return STATUS_OK;
}

void TrainingScreen::update(float dt)
{
    capture->poll();
    refresh -= dt;
    if(refresh>0) return;
    refresh = 0.1f;
    const auto frames = buffer->latest();
    ready = true;
    clockMissing = false;
    for(unsigned i=0; i<frames.size(); ++i)
    {
        const auto& f = frames[i];
        labels[i] = "c"+std::to_string(i)+"    ";
        if(f.pixels.empty() || training::nowNs()-f.received>700'000'000)
        {
            labels[i] += "Waiting for camera";
            ready = false;
            continue;
        }
        labels[i] += f.backend+"  /  device "+std::to_string(f.device);
        if(!f.deviceNs) { clockMissing = true; labels[i] += "  /  no device time"; }
        auto rgb = f.pixels;
        if(rgb.type()==CV_8UC1)
        {
            rgb = cv::imdecode(rgb,cv::IMREAD_COLOR | cv::IMREAD_IGNORE_ORIENTATION);
            if(rgb.empty()) continue;
            cv::cvtColor(rgb,rgb,cv::COLOR_BGR2RGB);
        }
        if(!previews[i])
            previews[i] = SDL_CreateTexture(getFrameRenderer(m_frameId),SDL_PIXELFORMAT_RGB24,
                                            SDL_TEXTUREACCESS_STREAMING,rgb.cols,rgb.rows);
        if(previews[i] && previews[i]->w==rgb.cols && previews[i]->h==rgb.rows)
            SDL_UpdateTexture(previews[i],nullptr,rgb.data,static_cast<int>(rgb.step[0]));
    }
}

void TrainingScreen::render()
{
    auto text = [&](const std::string& value, float x, float y, float width,
                    Color color, bool large=false, bool center=false) {
        if(value.empty()) return;
        auto line = std::make_shared<RenderText>();
        line->m_fontId = large ? title : body;
        int w=0,h=0;
        TTF_GetStringSize(getFont(line->m_fontId),value.c_str(),0,&w,&h);
        line->m_scaleX = line->m_scaleY = std::min(1.f,width/std::max(w,1));
        line->m_text = value;
        line->m_color = color;
        line->m_rotation = 0;
        line->m_x = center ? x+(width-w*line->m_scaleX)/2 : x;
        line->m_y = y;
        line->m_z = 12;
        renderQueueAdd(m_frameId,line);
    };
    const bool busy = capture->busy();
    const int press = capture->nextPress();
    text("Training Capture",60,26,880,white,true);
    text("Back    Esc / B",1600,45,248,muted);
    for(unsigned i=0; i<previews.size(); ++i)
    {
        float x = 60+i*608;
        text(labels[i],x,112,584,muted);
        if(!previews[i]) continue;
        auto view = std::make_shared<RenderCachedTexture>();
        view->m_texture = previews[i];
        view->m_x = x;
        view->m_y = 155;
        view->m_z = 10;
        view->m_width = 584;
        view->m_height = 328.5f;
        renderQueueAdd(m_frameId,view);
    }
    std::string instruction;
    if(busy) instruction = "Saving   /   Hold still until ready";
    else if(!ready && press) instruction = "Camera unavailable   /   Capture partial evidence or reset";
    else if(!ready) instruction = "Waiting for three live cameras";
    else if(capture->collecting()) instruction = "Collect darts, then capture the empty board";
    else if(!press) instruction = "Ready   /   Capture the empty board";
    else instruction = "Ready   /   Throw "+std::to_string(press)+" of 3, then capture";
    text(instruction,60,518,1800,busy || !ready || capture->collecting() ? amber : green,true);
    for(auto& button : buttons)
    {
        const bool main = button.event==Event::Hit;
        const bool enabled = !busy && (button.event==Event::Reset || press || (main && ready));
        auto box = std::make_shared<RenderShape>();
        box->m_type = ShapeType::Box;
        box->m_color = !enabled ? Palette::BG_PANEL : main ? Palette::BG_SELECT :
                       button.event==Event::Reset ? Color{121,72,45} : Palette::BG_RAISED;
        box->m_x = button.x;
        box->m_y = buttonY;
        box->m_z = 11;
        box->m_width = button.width;
        box->m_height = buttonH;
        renderQueueAdd(m_frameId,box);
        text(button.text,button.x+8,buttonY+31,button.width-16,enabled ? white : muted,false,true);
    }
    text(capture->message(),60,734,1800,white);
    std::string warning = capture->evidence();
    if(clockMissing) warning += " Missing device time.";
    text(warning.empty() ? "Host receive timing   /   Check each session before training" :
         "Pending only   /   "+warning,60,787,1800,warning.empty() ? muted : amber);
    text(root,60,838,1800,muted);
}

void TrainingScreen::onKeyDown(uint32_t key)
{
    if(key==SDLK_ESCAPE) { loadGame(std::make_shared<MainMenu>()); return; }
    if(key==SDLK_RETURN || key==SDLK_KP_ENTER) key = SDLK_SPACE;
    for(const auto& b : buttons)
        if(key==b.key && (ready || capture->nextPress() || b.event==Event::Reset))
        {
            if(capture->press(b.event) && b.event==Event::Reset) resetVisionDarts();
            return;
        }
}

void TrainingScreen::onMouseClick(float x, float y, uint8_t button)
{
    if(button!=SDL_BUTTON_LEFT || y<buttonY || y>=buttonY+buttonH) return;
    for(const auto& b : buttons)
        if(x>=b.x && x<b.x+b.width) { onKeyDown(b.key); return; }
}

void TrainingScreen::onGamepadButton(uint8_t button, bool pressed)
{
    if(!pressed) return;
    if(button==SDL_GAMEPAD_BUTTON_EAST) { onKeyDown(SDLK_ESCAPE); return; }
    for(const auto& b : buttons)
        if(button==b.pad) { onKeyDown(b.key); return; }
}

void TrainingScreen::onDartsCollected()
{
    capture->collected();
}

void TrainingScreen::shutdown()
{
    capture.reset(); // wait for any press and close a partial visit as interrupted
    training::setTrainingBuffer(nullptr);
    resetVisionDarts();
    setFrameKeyRepeat(m_frameId,true);
    for(auto* texture : previews) if(texture) SDL_DestroyTexture(texture);
    unloadFont(body);
    unloadFont(title);
}
