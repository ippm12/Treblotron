#include "../vision_debug.hpp"
#include "frame/render_queue.hpp"
#include "game_lib/game_manager.hpp"
#include "players/players.hpp"
#include <SDL3/SDL.h>
#include <cassert>
#include <iostream>

struct SinglePlayerScreen : VisionDebugScreen {
    uint8_t getMaxPlayers() const override { return 1; }
};

int main()
{
    assert(initializeFrameModule() == STATUS_OK);
    assert(initializePlayersModule() == STATUS_OK);
    for(const char* name : {"One","Two"}) assert(createPlayer(name)!=INVALID_PLAYER_ID);
    assert(getPlayerCount()==2);
    assert(initializeGameManager() == STATUS_OK);
    auto screen = std::make_shared<VisionDebugScreen>();
    assert(loadGame(screen) == STATUS_OK);
    assert(loadGame(std::make_shared<SinglePlayerScreen>())==STATUS_ERROR_TOO_MANY_PLAYERS);
    if(!screen->m_simMode)
    {
        // Rejecting an incompatible game must leave the debug UI active.
        assert(screen->m_compositeTexture);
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
        for(const char* name : {"Three","Four","Five","Six"}) assert(createPlayer(name)!=INVALID_PLAYER_ID);
        screen->onKeyDown(SDLK_ESCAPE);
        tickGameManager();
        assert(loadGame(std::make_shared<VisionDebugScreen>())==STATUS_OK);
        tickGameManager();
        std::cout << "PASS Vision Debug: 2 and 6 players, failed load preserves UI, three throws, pickup and reset\n";
    }
    else std::cout << "SKIP Vision Debug unavailable in simulation mode\n";
    shutdownGameManager();
    shutdownPlayersModule();
    shutdownFrameModule();
}
