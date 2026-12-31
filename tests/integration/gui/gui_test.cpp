// Exercise the actual game renderers with a deterministic set of scores.
#include "../../../game_lib/game_manager_class.hpp"
#include "games/main_menu.hpp"
#include "game_lib/game_registry.hpp"
#include "game_lib/palette.hpp"
#include "frame/render_queue.hpp"
#include "x01.hpp"
#include "cricket.hpp"
#include "curling.hpp"
#include "territory.hpp"
#include "dartfleet.hpp"
#include "minigolf.hpp"
#include "players/players.hpp"
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <algorithm>
#include <cassert>
#include <cstdio>
#include <cmath>

static void capture(GameManager& manager, const char* name, bool benchmark = true)
{
    const auto frame = manager.m_frameId;
    auto draw = [&] {
        renderQueueClearFrame(frame, Palette::BG.r, Palette::BG.g, Palette::BG.b);
        if(!manager.m_paused) manager.m_currentGame->render();
        if(manager.m_paused) manager.renderPauseMenu();
        else manager.enqueueBar(manager.m_currentGame->getBarInfo());
        assert(renderQueueDrawFlush(frame) == STATUS_OK);
        assert(SDL_FlushRenderer(getFrameRenderer(frame)));
    };
    draw();
    auto* image = SDL_RenderReadPixels(getFrameRenderer(frame), nullptr);
    assert(image && IMG_SavePNG(image, (std::string(name) + ".png").c_str()));
    SDL_DestroySurface(image);
    if(!benchmark) return;

    // Measure warmed draw work only, without physics, input, presentation or image capture.
    std::vector<Uint64> times;
    for(int i = 0; i < 65; ++i)
    {
        auto start = SDL_GetTicksNS();
        draw();
        if(i >= 5) times.push_back(SDL_GetTicksNS() - start);
    }
    std::sort(times.begin(), times.end());
    std::printf("%s median %.3f ms   p95 %.3f ms\n", name, times[30] / 1e6, times[56] / 1e6);
}

int main(int argc, char**)
{
    const bool bench = argc > 1;
    assert(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    assert(initializeFrameModule() == STATUS_OK);
    assert(initializePlayersModule() == STATUS_OK);
    for(auto name : {"Morgan", "Riley"}) assert(createPlayer(name) != INVALID_PLAYER_ID);
    GameManager gm;
    assert(gm.initialize() == STATUS_OK);
    auto menu = std::make_shared<MainMenu>();
    assert(gm.loadGame(menu) == STATUS_OK);
    capture(gm, "home", bench);
    assert(menu->m_gameCount >= 6);
    assert(menu->m_logo != INVALID_IMAGE_ID);
    for(int i = 0; i < menu->m_gameCount; ++i)
        assert(menu->m_cards[i].cover != INVALID_IMAGE_ID);
    for(int i = 0; i < menu->m_gameCount; ++i)
    {
        menu->m_cursorRow = i / menu->GAME_COLUMNS;
        menu->m_cursorCol = i % menu->GAME_COLUMNS;
        menu->handleCardGridKey(SDLK_RETURN);
        assert(menu->m_state == MenuState::GameSettings);
        assert(menu->m_selectedGameIndex == static_cast<size_t>(i));
        const auto name = "setup-" + std::to_string(i);
        capture(gm, name.c_str(), false);
        if(getRegisteredGames()[i].name == "Territory Wars")
        {
            menu->m_settingChoices[6]=2;
            menu->m_settingsCursor=6;
            capture(gm,"territory-setup",false);
            menu->m_settingChoices[6]=3;
            capture(gm,"territory-random",false);
        }
        if(getRegisteredGames()[i].name == "Curling")
        {
            capture(gm, "curling-setup", false);
            menu->m_settingsCursor = 3;
            menu->onKeyDown(SDLK_RIGHT);
            menu->onKeyDown(SDLK_RIGHT);
            capture(gm,"curling-power",false);
            menu->onKeyDown(SDLK_LEFT);
            menu->onKeyDown(SDLK_LEFT);
            menu->m_settingsCursor = 0;
            menu->onKeyDown(SDLK_RIGHT);
            capture(gm, "curling-teams", false);
            menu->onKeyDown(SDLK_RIGHT);
            capture(gm, "curling-practice", false);
        }
        menu->onKeyDown(SDLK_ESCAPE);
        assert(menu->m_state == MenuState::CardGrid);
    }
    menu->m_cursorRow = menu->gameRows()-1;
    menu->m_cursorCol = 0;
    menu->handleCardGridKey(SDLK_DOWN);
    assert(menu->m_cards[menu->cardIndexAt(menu->m_cursorCol, menu->m_cursorRow)].type == CardType::PlayerSettings);
    const auto audio = std::find_if(menu->m_cards.begin(), menu->m_cards.end(),
        [](const MenuCard& c){ return c.type == CardType::Audio; });
    assert(audio != menu->m_cards.end());
    int n = int(audio - menu->m_cards.begin()) - menu->m_gameCount;
    menu->m_cursorRow = menu->gameRows() + n / menu->COLUMNS;
    menu->m_cursorCol = n % menu->COLUMNS;
    menu->openCard();
    capture(gm, "settings", false);
    menu->onKeyDown(SDLK_ESCAPE);
    menu->m_cursorRow = menu->gameRows();
    menu->m_cursorCol = 0;
    menu->handleCardGridKey(SDLK_RETURN);
    assert(menu->m_state == MenuState::PlayerSettings);
    capture(gm, "players", false);

    {
        Territory::Rules options;
        options.bonus=Territory::Bonus::Ring;
        options.rounds=3;
        auto match=std::make_shared<Territory::Match>(options);
        assert(gm.loadGame(match)==STATUS_OK);
        capture(gm,"territory-opening",false);
        auto dart = [&](float angle,float radius) {
            match->onDartPositionCalculated(angle,radius);
            match->update(0);
            match->update(.55f);
        };
        dart(-35,.53f);
        capture(gm,"territory-bull",false);
        dart(2,.13f);
        dart(130,.79f);
        match->onDartsCollected();
        dart(28,.78f); dart(-160,.39f);
        capture(gm,"territory",bench);
        match->onDartPositionCalculated(-42,.52f);
        match->update(0);
        match->update(.21f);
        assert(match->hit.removed==1);
        capture(gm,"territory-blast",bench);
        match->onDartsCollected();
        dart(-128,.72f); dart(90,.22f); dart(-10,.89f);
        match->onDartsCollected();
        dart(-60,.7f); dart(5,.84f); dart(125,.29f);
        match->onDartsCollected();
        dart(29,.78f); dart(44,.66f); dart(-177,.44f);
        match->onDartsCollected();
        dart(40,.54f); dart(0,.05f); dart(15,.09f);
        match->onDartsCollected();
        match->update(.9f);
        assert(match->finished);
        capture(gm,"territory-finish",false);
        match->onKeyDown(SDLK_S);
        capture(gm,"territory-stats",false);
        match->onGamepadButton(SDL_GAMEPAD_BUTTON_NORTH,true);
        assert(match->replay.playing && !match->showStats);
        capture(gm,"territory-replay-start",false);
        for(int i=0;i<29;++i) match->update(.1f);
        capture(gm,"territory-replay",bench);
        match->onKeyDown(SDLK_ESCAPE);
        assert(!match->replay.playing && match->finished);
        gm.unloadGame();
    }
    {
        Territory::Rules options;
        options.bonus=Territory::Bonus::Random;
        auto match=std::make_shared<Territory::Match>(options);
        assert(gm.loadGame(match)==STATUS_OK);
        auto dart=[&](float angle,float radius) {
            match->onDartPositionCalculated(angle,radius);
            match->update(0);
            match->update(.29f);
        };
        dart(90,.6f);
        capture(gm,"territory-lost",bench);
        dart(0,.08f);
        match->onDartsCollected();
        dart(180,.08f);
        capture(gm,"territory-return",false);
        dart(0,0);
        assert(match->hit.removed==2);
        capture(gm,"territory-multi",false);
        gm.unloadGame();
    }

    {
        auto match = std::make_shared<Curling::Match>(Curling::Mode::Singles,3,4,Curling::Layout::Standard);
        assert(gm.loadGame(match) == STATUS_OK);
        capture(gm,"curling-opening",false);
        for(int i=0;i<3;++i)
        {
            assert(match->protectedShot());
            match->onMissedThrow();
            match->onDartsCollected();
            for(int j=0;j<24;++j) match->update(.1f);
            if(i==1) capture(gm,"curling-protected",false);
        }
        assert(!match->protectedShot());
        capture(gm,"curling-takeouts",false);
        gm.unloadGame();
        match=std::make_shared<Curling::Match>(Curling::Mode::Singles,3,4,Curling::Layout::Standard);
        assert(gm.loadGame(match)==STATUS_OK);
        match->end = 2;
        match->sides[0].ends = {2};
        match->sides[1].ends = {0};
        match->sides[0].score = 2;
        match->sides[0].used = match->sides[1].used = 3;
        match->ice.stones = {{{-74, -98}, {}, 0, .9f}, {{-14,-6}, {}, 1, -.38f},
                             {{85,50}, {}, 0, .45f}, {{-22,191}, {}, 1, 1.15f},
                             {{143, -62}, {}, 0, .32f}, {{32,245}, {}, 1, -.64f}};
        match->count = match->ice.count();
        const bool frames = SDL_getenv("CURLING_CAPTURE") != nullptr;
        bool impact = false;
        for(int i=0;i<222;++i)
        {
            if(i == 26) match->onDartPositionCalculated(198,.42f);
            if(i == 71) match->onDartPositionCalculated(0,.94f);
            if(i == 93) match->onKeyDown(SDLK_SPACE);
            if(i == 119) match->onKeyUp(SDLK_SPACE);
            match->update(1.f/30);
            if(i==16) capture(gm,"curling-line",false);
            if(i==52) capture(gm,"curling",bench);
            if(i==106)
            {
                assert(match->ice.sweeping);
                capture(gm,"curling-sweep",bench);
            }
            if(!impact && !match->ice.bursts.empty())
            {
                capture(gm,"curling-impact",bench);
                impact = true;
            }
            if(frames) capture(gm, ("curling-frame-" + std::to_string(i)).c_str(), false);
        }
        assert(impact && match->ice.contact && match->sheet && match->awaitingCollection());
        capture(gm,"curling-result",false);
        match->onKeyDown(SDLK_R);
        match->onKeyUp(SDLK_R);
        assert(match->replaying);
        match->update(1.4f);
        capture(gm,"curling-replay",bench);
        match->onGamepadButton(SDL_GAMEPAD_BUTTON_NORTH,true);
        assert(!match->replaying && match->awaitingCollection());
        match->onDartsCollected();
        match->update(.1f);
        match->onMissedThrow();
        match->onDartsCollected();
        match->scheduled = 2;
        match->update(2.3f);
        match->update(.45f);
        assert(match->phase == Curling::Match::Phase::Finished);
        capture(gm,"curling-finish",false);
        gm.unloadGame();
        auto draw = std::make_shared<Curling::Match>(Curling::Mode::Singles,3,4,Curling::Layout::Standard,
            GameAudioOptions{},Curling::Rules{Curling::Hammer::Draw});
        assert(gm.loadGame(draw)==STATUS_OK);
        draw->onDartPositionCalculated(90,.12f);
        draw->onDartPositionCalculated(0,0);
        draw->onDartsCollected();
        for(int i=0;i<70;++i) draw->update(.1f);
        assert(draw->contest && draw->active==1);
        capture(gm,"curling-contest",false);
        gm.unloadGame();
    }

    auto fleet = std::make_shared<DartfleetGame>(false,FleetSize::Default,FleetSize::Default,VolleySize::Three);
    assert(gm.loadGame(fleet) == STATUS_OK);
    fleet->m_phase = DartfleetPhase::PlacementTeam0;
    capture(gm, "placement", false);
    fleet->m_phase = DartfleetPhase::PlayerTurn;
    fleet->m_throwsRemainingInVolley = 3;
    for(auto hull : fleet->m_hulls) assert(hull != INVALID_IMAGE_ID);
    assert(fleet->m_hitMarker != INVALID_IMAGE_ID && fleet->m_missMarker != INVALID_IMAGE_ID);
    auto& left = fleet->m_teams[1];
    auto& right = fleet->m_teams[0];
    auto place = [&](int team, int index, float dx, float dy, float angle, int hits) {
        auto& ship = fleet->m_teams[team].ships[index];
        fleet->polarToBoardPixels(team, 0, 0, ship.centerX, ship.centerY);
        ship.centerX += dx;
        ship.centerY += dy;
        ship.rotation = angle;
        for(int i = 0; i < hits; ++i) ship.cells[i].hit = true;
        ship.sunk = hits == ship.size;
    };
    place(1, 0, 0, -97, -.38f, 2);
    place(1, 1, -100, 75, -.75f, 0);
    place(1, 2, 105, 94, .53f, 2);
    place(0, 0, -48, -92, .41f, 1);
    place(0, 1, 64, 63, -1.05f, 3);
    place(0, 2, -109, 73, .25f, 0);
    right.misses.push_back({fleet->boardCenterX(0) + 132, 405});
    const bool saveFrames = SDL_getenv("DARTFLEET_CAPTURE") != nullptr;
    for(int frame = 0; frame < 66; ++frame)
    {
        if(frame == 6) fleet->processDart({166,.68f});
        fleet->update(1.f/30);
        if(frame == 16)
        {
            assert(left.misses.size() == 1 && left.misses.front().splashLeft > 0);
            capture(gm, "fleet-splash", bench);
        }
        if(saveFrames) capture(gm, ("fleet-frame-" + std::to_string(frame)).c_str(), false);
    }
    assert(left.misses.front().splashLeft == 0);
    capture(gm, "dartfleet", bench);

    auto fire = [&](const DartfleetShip& ship, int cell) {
        float cx, cy, edge, x, y;
        const int defender = 1 - fleet->m_attackingTeam;
        fleet->polarToBoardPixels(defender, 0, 0, cx, cy);
        fleet->polarToBoardPixels(defender, 0, 1, edge, y);
        fleet->shipCellWorldCenter(ship, cell, x, y);
        fleet->processDart({std::atan2(y-cy, x-cx)*180.f/3.14159265f, std::hypot(x-cx, y-cy)/(edge-cx)});
    };
    auto& battleship = left.ships[0];
    for(int frame = 0; frame < 150; ++frame)
    {
        if(frame == 15) fire(battleship, 2);
        if(frame == 66) fire(battleship, 3);
        fleet->update(1.f/30);
        if(frame == 24)
        {
            assert(!battleship.sunk && battleship.cells[2].impactLeft > 0);
            assert(battleship.cells[0].impactLeft == 0 && !battleship.cells[3].hit);
            capture(gm, "fleet-hit", bench);
        }
        if(frame == 60) assert(battleship.cells[2].impactLeft == 0);
        if(frame == 79)
        {
            assert(battleship.sunk && fleet->awaitingCollection());
            capture(gm, "fleet-blast", bench);
        }
        if(frame == 113) capture(gm, "fleet-sunk", false);
        if(saveFrames) capture(gm, ("fleet-frame-" + std::to_string(frame + 66)).c_str(), false);
    }
    assert(fleet->m_shipSunkTimer == 0);
    for(const auto& cell : battleship.cells) assert(cell.impactLeft == 0);
    capture(gm, "fleet-wrecks", bench);

    assert(battleship.revealedHull && right.ships[1].revealedHull && !right.ships[0].revealedHull);
    fleet->onDartsCollected();
    fire(right.ships[0], 1);
    fleet->update(.25f);
    assert(right.ships[0].cells[1].impactLeft > 0);
    capture(gm, "fleet-right", false);
    const float remaining = right.ships[0].cells[1].impactLeft;
    fire(right.ships[0], 1);
    assert(right.ships[0].cells[1].impactLeft == remaining && right.misses.size() == 2);
    assert(right.misses.back().splashLeft == 0); // Ricochet.
    fleet->onMissedThrow();
    fleet->update(.25f);
    assert(fleet->m_unlocatedSplash > 0 && right.misses.size() == 2);
    capture(gm, "fleet-manual-miss", false);
    fleet->onDartsCollected();
    fire(left.ships[1], 0);
    fire(left.ships[1], 1);
    fire(left.ships[1], 2);
    assert(fleet->m_phase == DartfleetPhase::GameOver && fleet->showingFinalImpact());
    fleet->update(.25f);
    capture(gm, "fleet-victory-hit", false);
    for(int i = 0; i < 5; ++i) fleet->update(.25f);
    assert(!fleet->showingFinalImpact());
    assert(!right.ships[0].revealedHull && !right.ships[2].revealedHull);
    capture(gm, "fleet-victory", bench);
    for(const auto& team : fleet->m_teams)
        for(const auto& ship : team.ships) assert(ship.revealedHull);
    assert(!right.ships[0].sunk && !right.ships[0].cells[2].hit && !right.ships[2].sunk);
    assert(left.misses.size() == 1 && right.misses.size() == 2);
    fleet->onKeyDown(SDLK_DOWN);
    assert(fleet->m_gameOverCursor == 1);
    fleet->onGamepadButton(SDL_GAMEPAD_BUTTON_DPAD_UP, true);
    assert(fleet->m_gameOverCursor == 0);

    for(auto name : {"Jamie", "Alex"}) assert(createPlayer(name) != INVALID_PLAYER_ID);
    auto x = std::make_shared<X01Game>(X01Variant::V501,X01InOutRule::Double,X01InOutRule::Any,3);
    assert(gm.loadGame(x) == STATUS_OK);
    x->m_currentLeg = 3;
    x->m_playerLegs = {1,0,1,0};
    x->m_playerScores = {181,270,146,320};
    x->m_turnStartScore = 181;
    x->m_playerTotalPoints = {821,662,856,582};
    x->m_playerTotalDarts = {33,30,33,30};
    x->onDartPositionCalculated(-90,.6f);
    x->onDartPositionCalculated(getSectionPositionIndex(19)*18.f-90,.8f);
    x->update(0);
    capture(gm, "x01", bench);
    gm.m_paused = true;
    capture(gm, "pause", false);
    gm.m_paused = false;
    x->onMissedThrow();
    capture(gm, "collect", false);
    x->m_gameOver = true;
    capture(gm, "winner", false);

    auto c = std::make_shared<CricketGame>();
    assert(gm.loadGame(c) == STATUS_OK);
    const int marks[4][7]={{3,2,3,1,0,0,1},{1,3,0,3,2,1,0},{3,1,2,0,0,1,0},{2,1,3,0,1,0,0}};
    for(int i = 0; i < 4; ++i)
        for(int t = 0; t < 7; ++t)
        {
            c->m_players[i].marks[t] = marks[i][t];
            if(marks[i][t] == 3 && c->m_firstToClose[t] < 0) c->m_firstToClose[t] = i;
        }
    c->m_players[0].score = 58;
    c->m_players[1].score = 38;
    c->m_players[2].score = 20;
    c->updateBoardColors();
    c->onDartPositionCalculated(-90,.8f);
    c->update(0);
    capture(gm, "cricket-points", bench);
    c->update(1.2f);
    capture(gm, "cricket", bench);

    // Run real throws through the regular Cricket update path. Exercise
    // partial strokes and the final settle even without recording the clip.
    c = std::make_shared<CricketGame>();
    assert(gm.loadGame(c) == STATUS_OK);
    for(int i = 1; i < 4; ++i) c->m_players[i].marks[4] = 3;
    c->m_firstToClose[4] = 1;
    c->updateBoardColors();
    const bool captureCricket = SDL_getenv("CRICKET_CAPTURE") != nullptr;
    const float sixteen = getSectionPositionIndex(16)*18.f-90;
    for(int frame = 0; frame < 244; ++frame)
    {
        if(frame == 12) c->onDartPositionCalculated(sixteen, .8f);
        if(frame == 45) c->onDartPositionCalculated(sixteen, .98f);
        if(frame == 88) c->onDartPositionCalculated(getSectionPositionIndex(15)*18.f-90, .60f);
        if(frame == 121) c->onDartsCollected();
        if(frame == 134) c->onDartPositionCalculated(110, .06f);
        if(frame == 165) c->onDartPositionCalculated(-90, .01f);
        if(frame == 204) c->onDartPositionCalculated(35, .02f);
        c->update(1.f/30);
        if(frame == 49) capture(gm, "cricket-double", false);
        if(frame == 69) capture(gm, "cricket-dead", false);
        if(frame == 96) capture(gm, "cricket-treble", false);
        if(frame == 100) capture(gm, "cricket-ring", false);
        if(frame == 211) capture(gm, "cricket-bull", false);
        if(captureCricket) capture(gm, ("cricket-frame-" + std::to_string(frame)).c_str(), false);
    }
    assert(c->m_players[1].score == 50 && c->isNumberClosedByAll(4));
    assert(c->m_firstToClose[5] == 0 && c->m_firstToClose[6] == 1);

    c = std::make_shared<CricketGame>(CricketScoring::CutThroat);
    assert(gm.loadGame(c) == STATUS_OK);
    c->m_players[0].marks[0] = c->m_players[2].marks[0] = 3;
    c->m_firstToClose[0] = 0;
    c->onDartPositionCalculated(-90, .60f);
    c->update(0);
    c->update(.18f);
    assert(c->m_players[0].pointsTime == 0 && c->m_players[2].pointsTime == 0);
    assert(c->m_players[1].floatingPoints == 60 && c->m_players[3].floatingPoints == 60);
    capture(gm, "cricket-cut", false);

    MiniGolf::GameOptions options;
    options.courseDirectory = appAssetPath("assets/games/minigolf/courses/treble-beach");
    auto golf = std::make_shared<MiniGolf::MiniGolfGame>(MiniGolf::CourseId::TestHole,options);
    assert(gm.loadGame(golf) == STATUS_OK);
    // A previous round and independent hole bests, including one to beat
    // and one to tie on this card. Keep the preview independent of saved games.
    const int holeBests[] = {3,2,1,3,2,2,2,2,3};
    for(int h = 0; h < 9; ++h)
        golf->m_previousRecords.holes[h] = {holeBests[h], h%2 ? "Casey" : "Sam"};
    golf->m_previousRecords.round = {25, "Casey"};
    for(int h = 0; h < 3; ++h)
    {
        for(int p = 0; p < 4; ++p)
        {
            golf->m_players[p].strokes[h] = 2 + (p+h)%4;
            golf->m_players[p].finishedHole[h] = true;
        }
        golf->advanceToNextHole();
    }
    golf->beginNextTurn();
    capture(gm, "minigolf", bench);
    golf->m_scorecardOpen = true;
    capture(gm, "scorecard", false);
    const auto live = golf->courseRecords();
    assert(live.holes[0].holder == "Morgan" && live.holes[1].holder == "Casey");
    assert(live.round.strokes == 25 && live.round.holder == "Casey");
    for(int h = 3; h < 9; ++h)
    {
        for(int p = 0; p < 4; ++p)
        {
            golf->m_players[p].strokes[h] = p ? 3+(h+p)%2 : 2+h%2;
            golf->m_players[p].finishedHole[h] = true;
        }
        golf->advanceToNextHole();
    }
    assert(golf->courseRecords().round.strokes == 24 && golf->courseRecords().round.holder == "Morgan");
    capture(gm, "scorecard-final", false);
    gm.unloadGame();
    golf.reset(); c.reset(); x.reset(); fleet.reset(); menu.reset();
    {
        for(const auto* name:{"Jordan","Taylor"}) assert(createPlayer(name)!=INVALID_PLAYER_ID);
        for(int i=0;i<6;++i)
        {
            auto id=getPlayerByIndex(i);
            auto team=createTeam(getPlayerName(id));
            assert(team!=INVALID_TEAM_ID && setPlayerTeam(id,team)==STATUS_OK);
        }
        Territory::Rules rules;
        rules.teams=true;
        rules.starts=3;
        rules.rounds=15;
        rules.bonus=Territory::Bonus::Random;
        rules.blastMM=10;
        auto game=std::make_shared<Territory::Match>(rules);
        assert(gm.loadGame(game)==STATUS_OK && game->count==6);
        for(int i=0;i<90;++i)
        {
            for(int j=0;j<3;++j)
                game->onDartPositionCalculated((i*3+j)*137.51f,.98f*std::sqrt((i*3+j)/270.f));
            game->onDartsCollected();
            game->update(.8f);
            if(i==84) capture(gm,"territory-six",bench);
        }
        assert(game->finished && game->history.size()==15);
        capture(gm,"territory-six-finish",false);
        game->onKeyDown(SDLK_S);
        capture(gm,"territory-six-stats",false);
        game->onKeyDown(SDLK_R);
        game->onKeyDown(SDLK_RIGHT);
        game->onKeyDown(SDLK_RIGHT);
        for(int i=0;i<500 && game->replay.cursor<game->log.size();++i) game->update(.25f);
        assert(game->replay.cursor==270 && game->replay.total==game->total);
        for(int i=0;i<6;++i)
            assert(game->replay.map.scores[i].points()==game->map.scores[i].points());
        gm.unloadGame();
    }
    gm.shutdown();
    shutdownPlayersModule();
    shutdownFrameModule();
    std::puts("PASS game and menu renders");
}
