#include "cricket.hpp"
#include "players/players.hpp"
#ifdef TREBLOTRON_USE_SIM
#include "game_lib/game_manager.hpp"
#include "vision/vision.hpp"
#include <SDL3/SDL.h>
#include <string_view>
#endif
#include <cassert>
#include <iostream>

static void testTeamOrder()
{
    // Interleaved registration. A has One and Three, B has Two and Four.
    assert(createPlayer("Four")!=INVALID_PLAYER_ID);
    const auto a=createTeam("A"), b=createTeam("B");
    assert(a!=INVALID_TEAM_ID && b!=INVALID_TEAM_ID);
    assert(setPlayerTeam(getPlayerByIndex(1),b)==STATUS_OK);
    assert(setPlayerTeam(getPlayerByIndex(3),b)==STATUS_OK);

    // Dartfleet uses the same tracker, but either team can win the toss.
    TeamTurnTracker tracker;
    tracker.init(1);
    for(int player : {1,0,3,2,1,0}) {
        assert(tracker.currentTeam()==player%2 && tracker.currentPlayerIndex()==player);
        tracker.advance();
    }

    for(auto scoring : {CricketScoring::Standard,CricketScoring::CutThroat,CricketScoring::NoScore})
    {
        CricketGame game(scoring,false,true);
        assert(game.init(INVALID_FRAME_ID)==STATUS_OK);
        for(const char* name : {"One","Two","Three","Four","One","Two","Three","Four"})
        {
            assert(game.getBarInfo().playerName==name && game.getBarInfo().throwsRemaining==3);
            for(int i=0;i<3;++i) game.onMissedThrow();
            assert(game.awaitingCollection() && game.getBarInfo().playerName==name);
            game.onDartsCollected();
        }
        assert(game.getBarInfo().playerName=="One");
        // A hand before a throw, or a second pickup after a real visit,
        // must not forfeit a fresh team turn.
        game.onDartsCollected();
        assert(game.getBarInfo().playerName=="One");
        game.onDartPositionCalculated(-90.f,.6f);
        game.update(0);
        game.onDartsCollected();
        game.onDartsCollected();
        assert(game.getBarInfo().playerName=="Two" && game.getBarInfo().throwsRemaining==3);
        game.shutdown();
    }
    // One player against two. Each team rotates at its own pace.
    assert(removePlayer(getPlayerByIndex(2))==STATUS_OK);
    CricketGame game(CricketScoring::Standard,false,true);
    assert(game.init(INVALID_FRAME_ID)==STATUS_OK);
    for(const char* name : {"One","Two","One","Four","One","Two"}) {
        assert(game.getBarInfo().playerName==name);
        game.onDartPositionCalculated(0,1.2f);
        game.update(0);
        game.onDartsCollected();
    }
    game.shutdown();
    std::cout << "PASS Cricket: two full pairs, uneven teams, early and duplicate pickups\n";
}

#ifdef TREBLOTRON_USE_SIM
static void testSimulatorHandoff()
{
    assert(initializeGameManager() == STATUS_OK);
    assert(initializeVisionModule() == STATUS_OK);
    auto game = std::make_shared<CricketGame>();
    assert(loadGame(game) == STATUS_OK);
    int count = 0;
    SDL_Window** windows = SDL_GetWindows(&count);
    SDL_WindowID simulator = 0;
    SDL_WindowID scoreboard = 0;
    for(int i = 0; i < count; ++i)
    {
        const std::string_view title(SDL_GetWindowTitle(windows[i]));
        if(title == "Treblotron Simulator") simulator = SDL_GetWindowID(windows[i]);
        if(title == "Treblotron") scoreboard = SDL_GetWindowID(windows[i]);
    }
    SDL_free(windows);
    assert(simulator && scoreboard);
    auto click = [&](float x, float y) {
        SDL_Event event{};
        event.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
        event.button.windowID = simulator;
        event.button.button = SDL_BUTTON_LEFT;
        event.button.x = x;
        event.button.y = y;
        assert(SDL_PushEvent(&event));
    };
    // Queue the final throw, pickup, and next player's first throw before
    // the game can tick. Each must reach the right player through vision.
    game->onMissedThrow();
    game->onMissedThrow();
    click(300, 280);
    click(300, 620);
    click(300, 280);
    assert(pollFrames());
    SDL_Delay(70); // Simulator position delay is 50 ms.
    tickGameManager();
    assert(game->getBarInfo().playerName == "One" && game->awaitingCollection());
    tickGameManager();
    assert(game->getBarInfo().playerName == "Two" && game->getBarInfo().throwsRemaining == 3);
    SDL_Delay(70);
    tickGameManager();
    assert(game->getBarInfo().playerName == "Two" && game->getBarInfo().throwsRemaining == 2);
    click(300, 620);
    assert(pollFrames());
    tickGameManager();
    assert(game->getBarInfo().playerName == "Three");
    // A second empty-board signal must leave Three's fresh visit intact.
    click(300, 620);
    assert(pollFrames());
    tickGameManager();
    tickGameManager();
    assert(game->getBarInfo().playerName == "Three" && game->getBarInfo().throwsRemaining == 3);
    for(int i=0;i<3;++i) game->onMissedThrow();
    click(300,620);
    assert(pollFrames());
    tickGameManager();
    assert(game->getBarInfo().playerName == "One" && game->getBarInfo().throwsRemaining == 3);
    // A pickup during pause can complete a turn already waiting for collection.
    for(int i = 0; i < 3; ++i) game->onMissedThrow();
    auto pressEscape = [&] {
        SDL_Event event{};
        event.type = SDL_EVENT_KEY_DOWN;
        event.key.windowID = scoreboard;
        event.key.key = SDLK_ESCAPE;
        assert(SDL_PushEvent(&event));
        assert(pollFrames());
    };
    pressEscape();
    click(300, 620);
    assert(pollFrames());
    tickGameManager();
    assert(game->getBarInfo().playerName == "One");
    pressEscape();
    tickGameManager();
    assert(game->getBarInfo().playerName == "Two" && game->getBarInfo().throwsRemaining == 3);
    shutdownGameManager();
    shutdownVisionModule();
}
#endif

int main()
{
    assert(initializeFrameModule() == STATUS_OK);
    assert(initializePlayersModule() == STATUS_OK);
    for(const char* name : {"One", "Two", "Three"}) assert(createPlayer(name) != INVALID_PLAYER_ID);
    CricketGame game;
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);

    // Full first turn. Wait for the actual collection before rotating.
    for(int i = 0; i < 3; ++i)
    {
        game.onDartPositionCalculated(0, 1.2f);
        game.update(0);
    }
    assert(game.getBarInfo().state == GameState::CollectDarts);
    for(int frame=0; frame<120; ++frame) game.update(1.0f/60);
    assert(game.getBarInfo().playerName == "One");
    game.onDartsCollected();
    game.update(0);
    assert(game.getBarInfo().playerName == "Two" && game.getBarInfo().throwsRemaining == 3);

    // No detected dart in the second turn. Three manually reported misses
    // still wait for the empty-board gesture before starting the third turn.
    for(int i=0; i<3; ++i) game.onMissedThrow();
    for(int frame=0; frame<120; ++frame) game.update(1.0f/60);
    assert(game.getBarInfo().playerName == "Two");
    game.onDartsCollected();
    game.update(0);
    assert(game.getBarInfo().playerName == "Three" && game.getBarInfo().throwsRemaining == 3);
    // A pickup alone cannot skip Three. A recorded miss starts the visit.
    game.onDartsCollected();
    assert(game.getBarInfo().playerName == "Three" && game.getBarInfo().throwsRemaining == 3);
    game.onMissedThrow();
    game.onDartsCollected();
    game.update(0);
    assert(game.getBarInfo().playerName == "One" && game.getBarInfo().throwsRemaining == 3);
    game.shutdown();
#ifdef TREBLOTRON_USE_SIM
    testSimulatorHandoff();
#endif
    testTeamOrder();
    shutdownPlayersModule();
    shutdownFrameModule();
    std::cout << "PASS cricket/turns\n";
}
