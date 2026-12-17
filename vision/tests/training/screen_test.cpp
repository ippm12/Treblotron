#include "training_screen.hpp"
#include "frame/render_queue.hpp"
#include "game_lib/game_manager.hpp"
#include "players/players.hpp"
#include <SDL3/SDL.h>
#include <cassert>
#include <iostream>
#include <thread>

int main()
{
    assert(initializeFrameModule()==STATUS_OK);
    assert(initializePlayersModule()==STATUS_OK);
    assert(initializeGameManager()==STATUS_OK);
    auto screen = std::make_shared<TrainingScreen>();
    assert(loadGame(screen)==STATUS_OK);
    auto feed = screen->buffer;
    std::jthread producer([&](std::stop_token stop) {
        for(uint64_t n=1; !stop.stop_requested(); ++n)
        {
            for(int i=0; i<3; ++i)
            {
                training::Frame sample;
                sample.sequence = n;
                sample.device = i;
                sample.backend = "synthetic";
                sample.pixels = cv::Mat(720,1280,CV_8UC3,cv::Scalar(20,i*40+50,80));
                sample.received = training::nowNs();
                feed->publish(i,std::move(sample));
            }
            SDL_Delay(28);
        }
    });
    SDL_Delay(120);
    tickGameManager();
    assert(screen->ready);
    auto& c = *screen->capture;
    auto wait = [&] {
        while(c.busy()) { SDL_Delay(20); tickGameManager(); }
    };
    auto key = [&](bool repeated) {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        auto window = SDL_GetRenderWindow(getFrameRenderer(screen->getFrameId()));
        event.key.windowID = SDL_GetWindowID(window);
        event.key.key = SDLK_SPACE;
        event.key.repeat = repeated;
        assert(SDL_PushEvent(&event));
        assert(pollFrames());
    };
    key(false);
    assert(c.busy());
    screen->onMouseClick(1650,650,1); // disabled during repeat
    wait();
    assert(c.nextPress()==1);
    key(true);
    assert(!c.busy());
    screen->onGamepadButton(SDL_GAMEPAD_BUTTON_SOUTH,true);
    wait();
    assert(c.nextPress()==2);
    screen->onMouseClick(1650,650,1);
    wait();
    assert(c.nextPress()==0 && !c.collecting());
    for(int n=0; n<4; ++n)
    {
        assert(c.nextPress()==n);
        screen->onMouseClick(200,650,1);
        wait();
    }
    assert(c.collecting());
    screen->onDartsCollected();
    assert(!c.collecting());
    key(false);
    wait();
    assert(c.nextPress()==1);
    producer.request_stop();
    shutdownGameManager();
    shutdownPlayersModule();
    shutdownFrameModule();
    std::cout << "PASS training screen including keyboard repeat, gamepad, Reset and collection\n";
}
