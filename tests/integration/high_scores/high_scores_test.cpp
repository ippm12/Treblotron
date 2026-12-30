#include "cricket.hpp"
#include "dartfleet.hpp"
#include "minigolf.hpp"
#include "x01.hpp"
#include "games/main_menu.hpp"
#include "game_lib/palette.hpp"
#include "game_lib/high_scores.hpp"
#include "players/players.hpp"
#include "frame/render_queue.hpp"
#include <SDL3/SDL.h>
#include <SDL3_image/SDL_image.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>

using namespace HighScores;

static void hit(Game& game, int number, float radius)
{
    game.onDartPositionCalculated(number ? getSectionPositionIndex(number) * 18.f - 90.f : 0, radius);
    game.update(0);
}

static void skipOpponent(Game& game)
{
    assert(game.awaitingCollection());
    game.onDartsCollected();
    while(!game.awaitingCollection()) game.onMissedThrow();
    game.onDartsCollected();
}

static void play()
{
    std::vector<Board> boards;
    X01Game x01(X01Variant::V301);
    assert(x01.init(INVALID_FRAME_ID) == STATUS_OK);
    for(int i = 0; i < 3; ++i) hit(x01, 20, .6f);
    skipOpponent(x01);
    assert(load(boards) && boards.empty());
    hit(x01, 20, .6f);
    hit(x01, 19, .6f);
    hit(x01, 2, .98f);
    x01.onDartsCollected();
    x01.shutdown();

    CricketGame cricket;
    assert(cricket.init(INVALID_FRAME_ID) == STATUS_OK);
    cricket.onMissedThrow();
    hit(cricket, 20, .6f);
    hit(cricket, 20, .8f);
    skipOpponent(cricket);
    for(int n = 19; n >= 15; --n)
    {
        hit(cricket, n, .6f);
        if(cricket.awaitingCollection()) skipOpponent(cricket);
    }
    hit(cricket, 0, 0);
    skipOpponent(cricket);
    hit(cricket, 0, .06f);
    cricket.onDartsCollected();
    assert(cricket.m_gameOver);
    cricket.shutdown();

    DartfleetGame fleet(false, FleetSize::Default, FleetSize::Small, VolleySize::Three);
    assert(fleet.init(INVALID_FRAME_ID) == STATUS_OK);
    fleet.m_phase = DartfleetPhase::PlayerTurn;
    fleet.m_throwsRemainingInVolley = 3;
    fleet.onMissedThrow();
    float cx, cy, edge, y;
    fleet.polarToBoardPixels(1, 0, 0, cx, cy);
    fleet.polarToBoardPixels(1, 0, 1, edge, y);
    for(const auto& ship : fleet.m_teams[1].ships)
        for(size_t i = 0; i < ship.cells.size(); ++i)
        {
            float x;
            fleet.shipCellWorldCenter(ship, i, x, y);
            fleet.processDart({std::atan2(y-cy, x-cx) * 180.f / 3.14159265f,
                               std::hypot(x-cx, y-cy) / (edge-cx)});
            if(fleet.awaitingCollection()) skipOpponent(fleet);
        }
    assert(fleet.m_phase == DartfleetPhase::GameOver);
    fleet.shutdown();

    MiniGolf::GameOptions options;
    options.holeCount = 3;
    MiniGolf::MiniGolfGame golf(MiniGolf::CourseId::TestHole, options);
    assert(golf.init(INVALID_FRAME_ID) == STATUS_OK);
    golf.m_currentHole = 2;
    for(auto& player : golf.m_players)
        for(int h = 0; h < 3; ++h)
        {
            player.finishedHole[h] = true;
            player.strokes[h] = 3;
        }
    golf.m_players[1].strokes[2] = 2;
    golf.m_collectedThisTurn = true;
    golf.endCurrentTurn();
    assert(golf.m_phase == MiniGolf::Phase::HoleTransition);
    golf.shutdown();
    assert(!lastSaveFailed());
    std::cout << "PASS recorded all four games\n";
}

static void reload()
{
    std::vector<Board> boards;
    assert(load(boards) && boards.size() == 6);
    auto check = [&](Metric metric, int best) {
        const auto& board = boards.at(static_cast<size_t>(metric));
        assert(board.metric == metric && board.entries.front().value == best);
        assert(board.entries.front().date.size() == 10);
    };
    check(Metric::LegDarts, 6);
    check(Metric::Checkout, 121);
    check(Metric::CricketDarts, 10);
    check(Metric::CricketPoints, 20);
    check(Metric::FleetDarts, 10);
    check(Metric::GolfStrokes, 8);
    assert(boards.back().entries.size() == 2 && boards.back().entries[0].name == "Two");
    assert(boards.back().entries[1].name == "One");
    const auto leg = boards[0].mode;
    const auto checkout = boards[1].mode;
    const std::vector<Board> updates{{Metric::LegDarts, leg, {{"One", 15}}},
                   {Metric::Checkout, checkout, {{"One", 130}}},
                   {Metric::Checkout, "Other rules", {{"One", 150}}}};
    assert(record(updates));
    assert(load(boards) && boards.size() == 7);
    check(Metric::LegDarts, 6);
    check(Metric::Checkout, 130);
    assert(boards[1].entries.size() == 1);
    const std::vector<Board> more{{Metric::LegDarts, leg, {{"Two", 6}, {"Three", 8}, {"Four", 10},
                    {"Five", 15}, {"Six", 11}, {"Seven", 17}, {"Eight", 18}}}};
    assert(record(more));

    FrameID frame;
    assert(createNewFrame("High scores", 1920, 1080, frame) == STATUS_OK);
    MainMenu menu;
    assert(menu.init(frame) == STATUS_OK);
    const auto card = std::find_if(menu.m_cards.begin(), menu.m_cards.end(),
                                   [](const MenuCard& c) { return c.type == CardType::HighScores; });
    assert(card != menu.m_cards.end());
    const int index = static_cast<int>(card - menu.m_cards.begin());
    menu.m_cursorCol = (index - menu.m_gameCount) % menu.COLUMNS;
    menu.m_cursorRow = menu.gameRows() + (index - menu.m_gameCount) / menu.COLUMNS;
    menu.onKeyDown(SDLK_RETURN);
    assert(menu.m_state == MenuState::HighScores && menu.m_boards.size() == 7);
    renderQueueClearFrame(frame, Palette::BG.r, Palette::BG.g, Palette::BG.b);
    menu.render();
    assert(renderQueueSortByLayer(frame) == STATUS_OK && renderQueueDrawFlush(frame) == STATUS_OK);
    auto* image = SDL_RenderReadPixels(getFrameRenderer(frame), nullptr);
    assert(image && IMG_SavePNG(image, "high_scores.png"));
    SDL_DestroySurface(image);
    menu.onGamepadButton(SDL_GAMEPAD_BUTTON_DPAD_DOWN, true);
    assert(menu.m_boardPage == 1);
    menu.onKeyDown(SDLK_RIGHT);
    assert(menu.m_boardPage == 0 && menu.m_boardIndex == 1);
    menu.onGamepadButton(SDL_GAMEPAD_BUTTON_EAST, true);
    assert(menu.m_state == MenuState::CardGrid);
    menu.shutdown();
    std::cout << "PASS persistent personal bests, ranking, rules and menu navigation\n";
}

int main(int argc, char** argv)
{
    assert(argc == 2 && isPortableInstall());
    const std::string action = argv[1];
    if(action == "invalid")
    {
        const std::vector<Board> attempt{{Metric::Checkout, "Test", {{"One", 121}}}};
        assert(!record(attempt));
        assert(lastSaveFailed());
        return 0;
    }
    assert(initializeFrameModule() == STATUS_OK);
    assert(initializePlayersModule() == STATUS_OK);
    for(const auto* name : {"One", "Two"}) assert(createPlayer(name) != INVALID_PLAYER_ID);
    if(action == "play") play();
    else reload();
    shutdownPlayersModule();
    shutdownFrameModule();
}
