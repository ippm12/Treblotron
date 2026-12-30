// Exercise the actual game renderers with a deterministic set of scores.
#include "../../../game_lib/game_manager_class.hpp"
#include "games/main_menu.hpp"
#include "game_lib/palette.hpp"
#include "frame/render_queue.hpp"
#include "x01.hpp"
#include "cricket.hpp"
#include "dartfleet.hpp"
#include "minigolf.hpp"
#include "players/players.hpp"
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <algorithm>
#include <cassert>
#include <cstdio>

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
    assert(menu->m_gameCount >= 4);
    assert(menu->m_logo != INVALID_IMAGE_ID);
    for(int i = 0; i < menu->m_gameCount; ++i)
        assert(menu->m_cards[i].cover != INVALID_IMAGE_ID);
    for(int i = 0; i < menu->m_gameCount; ++i)
    {
        menu->m_cursorRow = i / menu->COLUMNS;
        menu->m_cursorCol = i % menu->COLUMNS;
        menu->handleCardGridKey(SDLK_RETURN);
        assert(menu->m_state == MenuState::GameSettings);
        assert(menu->m_selectedGameIndex == static_cast<size_t>(i));
        const auto name = "setup-" + std::to_string(i);
        capture(gm, name.c_str(), false);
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

    auto fleet = std::make_shared<DartfleetGame>(false,FleetSize::Default,FleetSize::Default,VolleySize::Three);
    assert(gm.loadGame(fleet) == STATUS_OK);
    fleet->m_phase = DartfleetPhase::PlacementTeam0;
    capture(gm, "placement", false);
    fleet->m_phase = DartfleetPhase::PlayerTurn;
    fleet->m_throwsRemainingInVolley = 3;
    auto& left = fleet->m_teams[1];
    for(auto& cell : left.ships[2].cells) cell.hit = true;
    left.ships[2].sunk = true;
    left.ships[0].cells[1].hit = true;
    fleet->m_teams[0].ships[1].cells[1].hit = true;
    fleet->processDart({40,.5f});
    capture(gm, "dartfleet", bench);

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
    capture(gm, "cricket", bench);

    MiniGolf::GameOptions options;
    options.courseDirectory = appAssetPath("assets/games/minigolf/courses/treble-beach");
    auto golf = std::make_shared<MiniGolf::MiniGolfGame>(MiniGolf::CourseId::TestHole,options);
    assert(gm.loadGame(golf) == STATUS_OK);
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
    gm.unloadGame();
    golf.reset(); c.reset(); x.reset(); fleet.reset(); menu.reset();
    gm.shutdown();
    shutdownPlayersModule();
    shutdownFrameModule();
    std::puts("PASS game and menu renders");
}
