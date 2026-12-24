#include "../vision_debug.hpp"
#include "frame/render_queue.hpp"
#include "game_lib/game_manager.hpp"
#include "players/players.hpp"
#include <SDL3/SDL.h>
#include <cassert>
#include <iostream>

int main()
{
    assert(initializeFrameModule() == STATUS_OK);
    assert(initializePlayersModule() == STATUS_OK);
    assert(initializeGameManager() == STATUS_OK);
    auto screen = std::make_shared<VisionDebugScreen>();
    assert(loadGame(screen) == STATUS_OK);
    if(!screen->m_simMode)
    {
        // A retained miss uses a slot. A fourth event from an older server
        // must neither displace that miss nor spill into the next visit.
        for(float radius : {1.02f, .60f, .98f, .50f})
            screen->onDartPositionCalculated(-90.f, radius);
        tickGameManager();
        const auto& hits = screen->m_hitPositions;
        assert(hits.size() == 3 && hits.front().normalizedRadius == 1.02f);
        assert(!polarToSegment(hits.front().angle, hits.front().normalizedRadius));
        assert(hits.back().normalizedRadius == .98f);
        screen->onDartsCollected();
        tickGameManager();
        assert(hits.empty());
        screen->onDartPositionCalculated(45.f, .25f);
        tickGameManager();
        assert(hits.size() == 1 && hits.front().angle == 45.f);
        screen->onKeyDown(SDLK_R);
        assert(hits.empty());
        std::cout << "PASS Vision Debug: retained miss, three throws, pickup and reset\n";
    }
    else std::cout << "SKIP Vision Debug unavailable in simulation mode\n";
    shutdownGameManager();
    shutdownPlayersModule();
    shutdownFrameModule();
}
