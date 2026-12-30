#include "cricket.hpp"
#include "dartfleet.hpp"
#include "minigolf.hpp"
#include "x01.hpp"
#include "game_lib/game_manager.hpp"
#include "frame/render_queue.hpp"
#include "players/players.hpp"
#include <SDL3/SDL.h>
#include <cassert>
#include <algorithm>
#include <cmath>
#include <iostream>

static void hit(Game& game, int section, float radius)
{
    const float angle = section ? getSectionPositionIndex(section) * 18.0f - 90.0f : 0;
    game.onDartPositionCalculated(angle, radius);
    game.update(0);
}

static void passSecondPlayer(Game& game, bool markMisses=false)
{
    assert(game.awaitingCollection() && game.getBarInfo().playerName == "One");
    game.onDartsCollected();
    assert(game.getBarInfo().playerName == "Two" && game.getBarInfo().throwsRemaining == 3);
    if(markMisses) for(int i=0;i<3;++i) game.onMissedThrow();
    game.onDartsCollected();
    assert(game.getBarInfo().playerName == "One" && game.getBarInfo().throwsRemaining == 3);
}

static void testCricket()
{
    CricketGame game;
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    for(int section = 20; section >= 15; --section)
    {
        hit(game, section, 0.60f); // Triple closes the target.
        if(game.awaitingCollection()) passSecondPlayer(game,true);
    }
    hit(game, 0, 0.0f); // Two bull marks.
    assert(!game.awaitingCollection());
    hit(game, 0, 0.06f); // Third mark wins.
    assert(game.awaitingCollection());
    game.onDartsCollected();
    assert(game.getBarInfo().state == GameState::Blank);
    game.shutdown();
}

static void testCricketFeedback()
{
    // Test each ring from zero, one, two and three existing marks. Target
    // indices come from the game so the same checks cover random boards.
    for(auto mode : {CricketScoring::Standard, CricketScoring::CutThroat, CricketScoring::NoScore})
    {
        CricketGame game(mode, true);
        assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
        struct Ring { float radius; int marks; bool bull; };
        for(const auto ring : {Ring{.3f,1,false}, Ring{.8f,1,false}, Ring{.98f,2,false},
                               Ring{.6f,3,false}, Ring{.06f,1,true}, Ring{0.f,2,true}})
        {
            const int target = ring.bull ? 6 : 3;
            const int section = game.m_targets[target];
            for(int previous = 0; previous <= 3; ++previous)
            {
                game.m_players.assign(2, {});
                game.m_throwsRemaining = 3;
                game.m_waitingForCollect = false;
                game.m_hitSegments.clear();
                game.m_firstToClose[target] = previous == 3 ? 0 : -1;
                auto& player = game.m_players[0];
                player.marks[target] = previous;
                hit(game, section, ring.radius);
                const int count = std::min(3, previous + ring.marks);
                assert(player.marks[target] == previous + ring.marks);
                const int added = count - previous;
                const float animation = .11f*added + (added && count == 3 ? .34f : 0.f);
                assert(std::abs(player.chalkTime[target] - animation) < .001f);
                assert(game.m_firstToClose[target] == (count == 3 ? 0 : -1));
                const int points = previous == 3 && mode != CricketScoring::NoScore
                    ? ring.marks * (ring.bull ? 25 : section) : 0;
                for(int i = 0; i < 2; ++i)
                {
                    const auto& recipient = game.m_players[i];
                    const int expected = i == (mode == CricketScoring::CutThroat ? 1 : 0) ? points : 0;
                    assert(recipient.score == expected && recipient.floatingPoints == expected);
                    assert((recipient.pointsTime > 0) == (expected > 0));
                }
                game.update(1.2f);
                assert(player.chalkTime[target] == 0 && game.m_hitTime == 0);
            }
        }
        game.shutdown();
    }

    CricketGame game;
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    for(int i = 0; i < 3; ++i) game.onDartPositionCalculated(-90, .8f);
    game.update(0);
    assert(game.awaitingCollection() && game.m_players[0].marks[0] == 3);
    assert(std::abs(game.m_players[0].chalkTime[0] - .67f) < .001f);
    game.onDartsCollected();
    hit(game, 20, .6f);
    assert(game.m_firstToClose[0] == 0 && game.isNumberClosedByAll(0));
    assert(game.m_hitResult == "Off the board");
    game.update(.8f);
    hit(game, 20, .98f);
    assert(game.m_players[1].score == 0 && game.m_players[1].chalkTime[0] == 0);
    for(int i = 0; i < DART_NUM_SEGMENTS; ++i)
        if(getSegmentSection(static_cast<DartSegment>(i)) == 20) assert(game.m_board.m_dimmed[i]);
    hit(game, 1, .8f);
    assert(game.m_hitTime == 0);
    game.shutdown();
    std::cout << "PASS Cricket mark and point animations for every ring, rapid hits and dead numbers\n";
}

static void testCricketTeamScoring()
{
    // The first team receives existing players when it is created.
    assert(createPlayer("Three")!=INVALID_PLAYER_ID);
    assert(createPlayer("Four")!=INVALID_PLAYER_ID);
    assert(createTeam("A")!=INVALID_TEAM_ID);
    const auto b=createTeam("B");
    assert(b!=INVALID_TEAM_ID);
    for(int i : {2,3}) assert(setPlayerTeam(getPlayerByIndex(i),b)==STATUS_OK);
    CricketGame game(CricketScoring::Standard,false,true);
    assert(game.init(INVALID_FRAME_ID)==STATUS_OK);
    int turn=0;
    for(const char* name : {"One","Three","Two","Four"}) {
        game.onDartsCollected(); // Spurious or duplicate signal.
        assert(game.getBarInfo().playerName==name);
        const int team=turn%2;
        assert(game.m_currentPlayerIndex==team);
        hit(game,20-team,turn<2 ? .60f : .75f);
        if(turn < 2) assert(game.m_players[team].chalkTime[team] > 0);
        else assert(game.m_players[team].floatingPoints == 20-team);
        game.onMissedThrow();
        game.onMissedThrow();
        assert(game.awaitingCollection() && game.getBarInfo().playerName==name);
        game.onDartsCollected();
        ++turn;
    }
    // Each second teammate scored on the number closed by their first.
    assert(game.m_players[0].score==20 && game.m_players[1].score==19);
    assert(game.getBarInfo().playerName=="One");
    game.shutdown();
}

static void testX01()
{
    X01Game game(X01Variant::V301);
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    for(int i = 0; i < 3; ++i) hit(game, 20, 0.60f);
    passSecondPlayer(game); // 121 remaining.
    hit(game, 20, 0.60f); // 61 remaining.
    // A batch can contain a dart after the bust. It belongs to this visit.
    game.onDartPositionCalculated(-90.0f, 0.60f); // Leaves 1, bust.
    game.onDartPositionCalculated(-90.0f, 0.60f);
    game.update(0);
    assert(game.awaitingCollection());
    game.onDartsCollected();
    game.update(0);
    assert(game.getBarInfo().playerName == "Two" && game.getBarInfo().throwsRemaining == 3);
    game.onDartsCollected();
    hit(game, 20, 0.60f);
    hit(game, 19, 0.60f);
    hit(game, 2, 0.98f); // 121 = T20 + T19 + D2.
    assert(game.awaitingCollection());
    game.onDartsCollected();
    assert(game.getBarInfo().state == GameState::Blank);
    game.shutdown();
}

static void testMissScoring()
{
    X01Game x01(X01Variant::V301, X01InOutRule::Double, X01InOutRule::Double);
    assert(x01.init(INVALID_FRAME_ID) == STATUS_OK);
    x01.onMissedThrow();
    assert(!x01.m_playerStarted[0] && x01.m_hitPositions.empty());
    hit(x01, 20, .98f);
    hit(x01, 20, 1.01f);
    x01.onMissedThrow(); // No fourth throw, even when called directly.
    assert(x01.awaitingCollection() && x01.m_playerScores[0]==261);
    assert((x01.m_turnScoreProgression == std::vector<uint16_t>{301,261,261}));
    x01.onDartsCollected();
    assert(x01.m_playerTotalDarts[0]==3 && x01.m_playerTotalPoints[0]==40);
    assert(x01.getBarInfo().playerName=="Two" && x01.getBarInfo().throwsRemaining==3);
    x01.shutdown();

    for(auto scoring : {CricketScoring::Standard,CricketScoring::CutThroat,CricketScoring::NoScore})
    {
        CricketGame game(scoring);
        assert(game.init(INVALID_FRAME_ID)==STATUS_OK);
        hit(game,20,.60f);
        game.onMissedThrow();
        hit(game,20,1.01f);
        game.onMissedThrow();
        assert(game.awaitingCollection() && game.m_hitPositions.size()==2);
        assert(game.m_players[0].marks[0]==3);
        for(int t=1;t<CRICKET_NUM_TARGETS;++t) assert(game.m_players[0].marks[t]==0);
        for(const auto& p : game.m_players) assert(p.score==0);
        game.onDartsCollected();
        assert(game.getBarInfo().playerName=="Two" && game.getBarInfo().throwsRemaining==3);
        game.shutdown();
    }
    std::cout << "PASS X01 double-in, scoring and averages, all three Cricket scoring modes\n";
}

static void testDartfleet(VolleySize volley, int budget)
{
    DartfleetGame game(false, FleetSize::Small, FleetSize::Small, volley);
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    for(int team = 0; team < 2; ++team)
    {
        game.onDartsCollected(); // A pickup during setup cannot advance a volley.
        game.onKeyDown(SDLK_RETURN);
        for(int ship = 0; ship < 3; ++ship) game.onKeyDown(SDLK_RETURN);
        game.onKeyDown(SDLK_SPACE);
    }
    for(int frame = 0; frame < 180; ++frame) game.update(1.0f / 60); // First-team reveal.
    const auto attacker = game.getBarInfo().playerName;
    assert(!attacker.empty() && game.getBarInfo().throwsRemaining == budget);
    const auto& defender = game.m_teams[1-game.m_attackingTeam];
    game.onMissedThrow();
    assert(game.getBarInfo().throwsRemaining == budget-1 && defender.misses.empty());
    for(int i = 1; i < budget; ++i) hit(game, 20, 1.01f);
    assert(int(defender.misses.size())==budget-1);
    for(const auto& ship : defender.ships)
        for(const auto& cell : ship.cells) assert(!cell.hit);
    assert(game.awaitingCollection());
    for(int i = 0; i < 120; ++i) game.update(1.0f / 60);
    assert(game.getBarInfo().playerName == attacker);
    game.onDartsCollected();
    assert(game.getBarInfo().playerName != attacker && game.getBarInfo().throwsRemaining == budget);
    game.onDartsCollected();
    assert(game.getBarInfo().playerName == attacker && game.getBarInfo().throwsRemaining == budget);
    game.shutdown();
}

static void testDartfleetRadius()
{
    for(auto size : {FleetSize::Small, FleetSize::Default, FleetSize::Large})
    {
        DartfleetGame game(false, size, size, VolleySize::Three);
        assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
        game.m_phase = DartfleetPhase::PlayerTurn;
        game.m_throwsRemainingInVolley = 3;
        auto& board = game.m_teams[1];
        auto& ship = board.ships[0];
        float cx, cy, edge, unused;
        game.polarToBoardPixels(1, 0, 0, cx, cy);
        game.polarToBoardPixels(1, 0, 1, edge, unused);
        ship.centerX = cx;
        ship.centerY = cy;
        ship.rotation = .63f;
        // Keep the other ships clear of the shots near the bow.
        board.ships[1].centerY = cy - 145;
        board.ships[2].centerY = cy - 75;
        const float half = ship.cellSize / 2, radius = game.SHOT_RADIUS;
        auto fire = [&](float x, float y) {
            const float angle = (std::atan2(y, x) + ship.rotation) * 180.f / 3.14159265f;
            game.processDart({angle, std::hypot(x, y) / (edge - cx)});
        };
        // Both axes are within range, but the corner lies outside the circle.
        fire(4*half + .8f*radius, half + .8f*radius);
        assert(board.misses.size() == 1 && !ship.cells[3].hit);
        fire(4*half + .6f*radius, half + .6f*radius);
        assert(board.misses.size() == 1 && ship.cells[3].hit);
        // The earlier section in iteration order is grazed. The direct hit wins.
        fire(3, 0);
        assert(ship.cells[2].hit && !ship.cells[1].hit);
        assert(game.awaitingCollection());
        game.onDartsCollected();
        for(int i = 0; i < 3; ++i) game.onMissedThrow();
        game.onDartsCollected();
        fire(3, 0); // A repeat can reach the neighboring intact section.
        assert(ship.cells[1].hit && !ship.cells[0].hit);
        fire(-3*half, half + radius + .5f);
        assert(board.misses.size() == 2 && !ship.sunk);
        fire(-3*half, half + radius - .5f);
        assert(board.misses.size() == 2 && ship.sunk && game.awaitingCollection());
        game.shutdown();
    }
    std::cout << "PASS Dartfleet shot radius, rotated corners and single-section damage\n";
}

static void testMissControls()
{
    assert(initializeGameManager() == STATUS_OK);
    auto& ui = interfaceSounds();
    assert(ui.ready() && SDL_PauseAudioDevice(ui.m_device));
    auto expectCue = [&](const char* name) {
        assert(SDL_GetAudioStreamQueued(ui.m_streams[0]) == static_cast<int>(ui.m_clips.at(name).size()));
        assert(SDL_ClearAudioStream(ui.m_streams[0]));
        for(auto* stream : ui.m_streams) assert(SDL_GetAudioStreamQueued(stream) == 0);
    };
    auto game = std::make_shared<X01Game>();
    assert(loadGame(game) == STATUS_OK);
    tickGameManager();
    auto* renderer = getFrameRenderer(game->getFrameId());
    const auto windowId = SDL_GetWindowID(SDL_GetRenderWindow(renderer));
    SDL_Event key{};
    key.type = SDL_EVENT_KEY_DOWN;
    key.key.windowID = windowId;
    key.key.key = SDLK_M;
    assert(SDL_PushEvent(&key));
    key.key.repeat = true;
    assert(SDL_PushEvent(&key));
    key.type = SDL_EVENT_KEY_UP;
    key.key.repeat = false;
    assert(SDL_PushEvent(&key) && pollFrames());
    assert(game->getBarInfo().throwsRemaining == 2);
    SDL_Event pad{};
    pad.type = SDL_EVENT_GAMEPAD_BUTTON_DOWN;
    pad.gbutton.button = SDL_GAMEPAD_BUTTON_WEST;
    assert(SDL_PushEvent(&pad) && pollFrames());
    assert(game->getBarInfo().throwsRemaining == 1);
    SDL_Event click{};
    click.type = SDL_EVENT_MOUSE_BUTTON_DOWN;
    click.button.button = SDL_BUTTON_LEFT;
    click.button.windowID = windowId;
    assert(SDL_RenderCoordinatesToWindow(renderer, 1450, 895, &click.button.x, &click.button.y));
    assert(SDL_PushEvent(&click) && pollFrames());
    assert(game->awaitingCollection() && !game->canMarkMiss());
    assert(SDL_PushEvent(&pad) && pollFrames());
    assert(game->awaitingCollection());
    tickGameManager();
    tickGameManager();
    expectCue("collect");
    // Recover a false leftover without restarting the game.
    key.type=SDL_EVENT_KEY_DOWN;
    for(auto code : {SDLK_ESCAPE,SDLK_DOWN,SDLK_RETURN}) {
        key.key.key=code;
        assert(SDL_PushEvent(&key) && pollFrames());
    }
    expectCue("move-a");
    tickGameManager();
    tickGameManager();
    expectCue("collected");
    assert(game->getBarInfo().playerName=="Two");
    assert(game->getBarInfo().throwsRemaining == 3 && game->canMarkMiss());
    // Exercise scorecard press, repeat and release through the frame and manager.
    MiniGolf::GameOptions options;
    options.announcer=options.soundEffects=false;
    auto golf=std::make_shared<MiniGolf::MiniGolfGame>(MiniGolf::CourseId::TestHole,options);
    assert(loadGame(golf)==STATUS_OK);
    key.key.key=SDLK_TAB;
    assert(SDL_PushEvent(&key));
    key.key.repeat=true;
    assert(SDL_PushEvent(&key) && pollFrames());
    assert(golf->m_scorecardOpen);
    key.type=SDL_EVENT_KEY_UP;
    key.key.repeat=false;
    assert(SDL_PushEvent(&key) && pollFrames());
    assert(!golf->m_scorecardPressedAt.has_value());
    tickGameManager();
    assert(SDL_RenderCoordinatesToWindow(renderer,1600,835,&click.button.x,&click.button.y));
    assert(SDL_PushEvent(&click) && pollFrames());
    assert(!golf->m_scorecardOpen);
    pad.gbutton.button=SDL_GAMEPAD_BUTTON_NORTH;
    assert(SDL_PushEvent(&pad) && pollFrames());
    assert(golf->m_scorecardOpen);
    *golf->m_scorecardPressedAt-=500;
    pad.type=SDL_EVENT_GAMEPAD_BUTTON_UP;
    assert(SDL_PushEvent(&pad) && pollFrames());
    assert(!golf->m_scorecardOpen && golf->m_players[0].strokes[0]==0);
    shutdownGameManager();
    std::cout << "PASS mark miss: M, key repeat, controller X, click and collection\n";
}

int main()
{
    assert(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    assert(initializeFrameModule() == STATUS_OK);
    assert(initializePlayersModule() == STATUS_OK);
    for(const char* name : {"One", "Two"}) assert(createPlayer(name) != INVALID_PLAYER_ID);
    testCricket();
    testCricketFeedback();
    testX01();
    testMissScoring();
    testDartfleet(VolleySize::One,1);
    testDartfleet(VolleySize::Two,2);
    testDartfleet(VolleySize::Three,3);
    testDartfleet(VolleySize::Salvo,3);
    testDartfleetRadius();
    testMissControls();
    testCricketTeamScoring();
    shutdownPlayersModule();
    shutdownFrameModule();
    std::cout << "PASS Cricket closing and win, X01 bust and checkout, Dartfleet volleys\n";
}
