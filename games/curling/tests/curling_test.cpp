#include "curling.hpp"
#include "dart/dart_board_geometry.hpp"
#include <numbers>
#include "game_lib/high_scores.hpp"
#include "game_lib/game_registry.hpp"
#include "players/players.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>

using namespace Curling;

static void rest(Ice& ice, bool sweep = false)
{
    for(int i = 0; i < 1200; ++i)
        if(!ice.advance(sweep)) return;
    assert(false && "delivery did not settle");
}

static Stone draw(Vec line, Vec spin, bool sweep = false)
{
    Ice ice;
    Shot shot;
    shot.line(line);
    shot.handle(spin);
    ice.release(0,shot);
    assert(ice.stones.back().p.x == shot.target.x && ice.stones.back().p.y == hack);
    assert(ice.stones.back().v.x == 0 && ice.stones.back().v.y < 0);
    rest(ice,sweep);
    return ice.stones.back();
}

static void targeting()
{
    constexpr float wire = DartBoardGeometry::RADIUS_OUTER_SINGLE_INNER;
    for(int i = 0; i < 360; ++i)
    {
        const float angle = i*std::numbers::pi_v<float>/180;
        const Vec axis{std::cos(angle),std::sin(angle)};
        const auto stone = draw(axis*wire,{});
        assert(stone.live && (stone.p - axis*house).length() < .05f);
        assert(draw(axis*(wire-.01f),{}).p.length() < house);
        assert(draw(axis*(wire+.01f),{}).p.length() > house);
    }
    int straightSteps = 0;
    for(float x : {-.9f,0.f,.9f})
    {
        Ice ice;
        Shot line;
        line.line({x,0});
        ice.release(0,line);
        assert(ice.distance == hack);
        const float start = ice.stones.back().p.x;
        rest(ice);
        if(!straightSteps) straightSteps = ice.samples;
        assert(ice.samples == straightSteps && ice.stones.back().p.x == start);
        assert(std::abs(ice.stones.back().p.y) < .1f);
    }
    Shot hard;
    hard.line({0,-1});
    assert(hard.target.y < -550);
    for(float sign : {-1.f,1.f})
    {
        // Go around the same center guard from either side, back to the button.
        Ice ice;
        ice.stones.push_back({{0,190},{},1});
        Shot shot;
        shot.line({sign*.42f,-.08f});
        shot.handle({-sign*.88f,0});
        ice.release(0,shot);
        rest(ice);
        assert(!ice.contact && ice.stones.back().p.length() < radius);
    }
    std::cout << "PASS parallel releases, full triple boundary, weight and guard curl\n";
}

static void physics()
{
    int previousSteps = 10000;
    float previousCurl = 1000;
    for(auto speed : {IceSpeed::Slow,IceSpeed::Normal,IceSpeed::Fast})
    {
        Ice surface;
        surface.speed = speed;
        Shot line;
        line.line({0,-DartBoardGeometry::RADIUS_OUTER_SINGLE_INNER});
        surface.release(0,line);
        rest(surface);
        assert(std::abs(surface.nearest(0)-house)<.05f && std::isinf(surface.nearest(1)));
        assert(surface.samples < previousSteps);
        previousSteps = surface.samples;
        surface.stones.clear();
        line.line({});
        line.handle({.85f,0});
        surface.release(0,line);
        rest(surface);
        assert(surface.stones.back().p.x < previousCurl);
        previousCurl = surface.stones.back().p.x;
    }
    assert(draw({},{}).p.length() < .1f);
    assert(std::abs(draw({},{0,1}).p.y - 55) < .1f);
    assert(std::abs(draw({},{0,-1}).p.y + 55) < .1f);
    assert(draw({},{.07f,0}).p.length() < .1f);
    const auto right = draw({},{.88f,0}), left = draw({},{-.88f,0});
    assert(right.p.x > 100 && std::abs(right.p.x + left.p.x) < .1f);
    assert(draw({-.42f,0},{.88f,0}).p.length() < 45);
    const auto swept = draw({},{},true);
    assert(swept.p.y < -14 && swept.p.y > -17);
    const auto bent = draw({},{.88f,0},true);
    assert(bent.p.x < right.p.x && bent.p.x > right.p.x*.76f);
    assert(!draw({0,-1},{}).live);
    assert(!draw({1,0},{1,0}).live);
    assert(draw({0,.95f},{}).live);
    assert(!draw({0,1},{0,1}).live);

    Ice takeout;
    takeout.stones.push_back({{0,0},{},1});
    Shot shot;
    shot.line({0,-.84f});
    takeout.release(0,shot);
    rest(takeout,true);
    assert(takeout.contact && !takeout.sweeping);
    assert(takeout.takeouts == 1);
    assert(!takeout.stones[0].live && takeout.stones.back().live);
    assert(takeout.count().side == 0 && takeout.count().points == 1);
    Ice cluster;
    cluster.stones = {{{0,0},{},1},{{0,-42},{},1},{{0,-84},{},0}};
    cluster.release(0,shot);
    rest(cluster);
    assert(!cluster.stones[2].live && cluster.stones[0].live && cluster.stones[1].live);
    assert(cluster.takeouts == 0);
    std::cout << "PASS draw weight, spin, sweeping, guards, exits and takeouts\n";
}

static void scoring()
{
    Ice ice;
    assert(!ice.count().points);
    ice.stones = {{{house+radius,0},{},0},{{-house-radius-1,0},{},1}};
    assert(ice.count().side == 0 && ice.count().points == 1);
    ice.stones.push_back({{0,12},{},1});
    ice.stones.push_back({{0,-12},{},0});
    assert(ice.count().side == -1);
    ice.stones.push_back({{0,5},{},0});
    assert(ice.count().side == 0 && ice.count().points == 1);
    ice.stones[2].live = false;
    assert(ice.count().points == 3);
    std::cout << "PASS house edge, tied distances, closer stones and blank ends\n";
}

static void miss(Match& game)
{
    game.onMissedThrow();
    game.onDartsCollected();
    for(int i=0;i<24;++i) game.update(.1f);
}

static void bull(Match& game)
{
    for(int i=0;i<2;++i) game.onDartPositionCalculated(0,0);
    game.onDartsCollected(); // Both coordinates and collection delivered in one tick.
    for(int i=0;i<80;++i) game.update(.1f);
}

static void turns()
{
    Match game(Mode::Singles,2,2,Layout::Empty);
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    game.onDartsCollected();
    assert(game.active == 0 && game.getBarInfo().throwsRemaining == 2);
    game.onDartPositionCalculated(180,.5f);
    game.update(.01f);
    assert(game.getBarInfo().throwsRemaining == 1 && game.shot.target.x < -120);
    game.onDartPositionCalculated(0,.7f);
    game.update(.01f);
    assert(game.awaitingCollection() && !game.canMarkMiss());
    game.onKeyDown(SDLK_SPACE);
    game.onDartsCollected(); // Pickup during wind-up.
    game.onDartPositionCalculated(0,0);
    for(int i=0;i<6;++i) game.update(.1f);
    assert(game.ice.sweeping && game.active == 0 && game.ice.stones.size() == 1);
    assert(game.slide.queuedSeconds()>0 && game.broom.queuedSeconds()>0);
    game.onGamepadButton(SDL_GAMEPAD_BUTTON_SOUTH,true);
    game.onKeyUp(SDLK_SPACE);
    game.update(.1f);
    assert(game.ice.sweeping);
    game.onGamepadButton(SDL_GAMEPAD_BUTTON_SOUTH,false);
    game.update(.1f);
    assert(!game.ice.sweeping);
    assert(!game.broom.queuedSeconds());
    for(int i=0;i<65;++i) game.update(.1f);
    assert(game.active == 1 && game.getBarInfo().throwsRemaining == 2);
    assert(!game.slide.queuedSeconds());
    assert(game.last.showPath && game.last.path.size()>50);
    assert(game.last.path.front().y==hack && (game.last.path.back()-game.ice.stones[0].p).length()<.01f);
    game.onKeyDown(SDLK_R);
    game.onKeyUp(SDLK_R);
    assert(game.replaying && !game.canMarkMiss());
    for(int i=0;i<120 && game.replaying;++i) game.update(.1f);
    assert(!game.replaying && game.active==1 && game.sides[0].used==1);
    assert((game.playback.stones.back().p-game.ice.stones.back().p).length()<.001f);
    game.onGamepadButton(SDL_GAMEPAD_BUTTON_NORTH,true);
    assert(game.replaying);
    game.onDartPositionCalculated(0,1.06f);
    game.update(.1f);
    assert(!game.replaying && !game.last.showPath);
    assert(game.getBarInfo().state == GameState::CollectDarts);
    game.onDartsCollected();
    game.update(.6f);
    game.onDartPositionCalculated(0,0);
    game.update(.01f);
    game.onDartsCollected(); // Picking up just the line dart forfeits this stone.
    game.update(.6f);
    assert(game.active == 1 && game.ice.stones.size() == 1);
    miss(game);
    assert(game.end == 2 && game.active == 0 && game.hammer == 1 && game.sides[0].score == 1);
    miss(game);
    bull(game);
    miss(game);
    miss(game);
    assert(game.end == 3 && game.hammer == 0 && game.active == 1);
    for(int i=0;i<4;++i) miss(game);
    assert(game.end == 4 && game.hammer == 0 && game.active == 1);
    bull(game);
    for(int i=0;i<3;++i) miss(game);
    assert(game.phase == Match::Phase::Finished && game.sides[1].score == 2);
    game.onKeyDown(SDLK_DOWN);
    assert(game.menu == 1);
    game.shutdown();
    std::cout << "PASS pickup, held controls, misses, hammer, tied match and extra ends\n";
}

static void hammerDraw(const GameDescriptor& desc)
{
    const GameAudioOptions off{false,false,false};
    Match draw(Mode::Singles,1,2,Layout::Standard,off,{Hammer::Draw});
    assert(draw.init(INVALID_FRAME_ID)==STATUS_OK && draw.contest && draw.ice.stones.empty());
    miss(draw);
    miss(draw);
    assert(draw.contest && draw.redraw && draw.active==0);
    bull(draw);
    assert(draw.active==1 && draw.ice.stones.empty() && draw.draws[0]<.01f);
    bull(draw);
    assert(draw.contest && draw.redraw && draw.active==0);
    bull(draw);
    miss(draw);
    assert(!draw.contest && draw.active==1 && draw.hammer==0);
    assert(draw.ice.stones.size()==2 && draw.ice.stones[1].side==0);
    for(const auto& side : draw.sides) assert(side.used==0 && side.ends.empty() && side.next==0);
    draw.shutdown();
    auto manual=std::static_pointer_cast<Match>(desc.createGame({0,1,1,0,1,1,2,1,1,1}));
    assert(manual->init(INVALID_FRAME_ID)==STATUS_OK && manual->hammer==0 && manual->active==1);
    assert(!manual->protectedShot() && manual->ice.speed==IceSpeed::Fast);
    manual->shutdown();
    Match random(Mode::Singles,1,2,Layout::Left,off,{Hammer::Random});
    assert(random.init(INVALID_FRAME_ID)==STATUS_OK && random.hammer==1-random.active);
    assert(random.ice.stones[1].side==random.hammer);
    random.shutdown();
    std::cout << "PASS hammer selection, clean draws, ties and two misses\n";
}

static void protection()
{
    Match game(Mode::Singles,2,4,Layout::Standard,{false,false,false});
    assert(game.init(INVALID_FRAME_ID)==STATUS_OK);
    const auto opening=game.ice.stones;
    for(int i=0;i<4;++i)
    {
        assert(game.protectedShot()==(i<3));
        game.onDartPositionCalculated(-90,1);
        game.onDartPositionCalculated(0,0);
        for(int j=0;j<100;++j) game.update(.1f);
        assert(game.awaitingCollection());
        assert(game.sides[0].used+game.sides[1].used==i+1);
        if(i<3)
        {
            assert(game.outcome==Match::Outcome::Foul && game.last.foul);
            assert(game.ice.stones.size()==2 && game.count.side==1);
            for(size_t j=0;j<2;++j)
                assert(game.ice.stones[j].live && (game.ice.stones[j].p-opening[j].p).length()==0);
            game.toggleReplay();
            game.update(10);
            assert(!game.replaying && game.ice.stones.size()==2 && game.awaitingCollection());
        }
        else assert(!game.last.foul && !game.ice.stones[1].live);
        game.onDartsCollected();
        game.update(.1f);
    }
    game.shutdown();
    // R17(e) applies even when the only stone in play was delivered on shot one.
    Match empty(Mode::Singles,2,4,Layout::Empty,{false,false,false});
    assert(empty.init(INVALID_FRAME_ID)==STATUS_OK);
    bull(empty);
    assert(empty.ice.stones.size()==1 && empty.ice.stones[0].live);
    const auto previous=empty.ice.stones[0].p;
    empty.onDartPositionCalculated(-90,1);
    empty.onDartPositionCalculated(0,0);
    for(int j=0;j<100;++j) empty.update(.1f);
    assert(empty.last.foul && empty.ice.stones.size()==1 && empty.ice.stones[0].live);
    assert((empty.ice.stones[0].p-previous).length()==0);
    empty.shutdown();
    std::cout << "PASS three protected shots, positioned and delivered stones, rollback, replay and legal fourth takeout\n";
}

static void openings(const GameDescriptor& desc)
{
    for(size_t i=0;i<4;++i)
    {
        auto game=std::static_pointer_cast<Match>(desc.createGame({0,1,0,i}));
        assert(game->init(INVALID_FRAME_ID)==STATUS_OK);
        assert(game->sides[0].used==0 && game->sides[1].used==0);
        if(i==1) assert(game->ice.stones.empty());
        else
        {
            const auto& rocks=game->ice.stones;
            assert(rocks.size()==2 && rocks[0].side==0 && rocks[1].side==1);
            assert(rocks[0].p.y>house+radius && rocks[0].p.y<hog-radius);
            assert(rocks[0].p.x==rocks[1].p.x && game->count.side==1);
            if(i==0) assert(rocks[0].p.x==0 && rocks[1].p.y==radius-house/3);
            else assert((i==2 ? rocks[0].p.x<0 : rocks[0].p.x>0) && rocks[1].p.y==radius);
            for(int j=0;j<4;++j) miss(*game);
            assert(game->end==2 && game->hammer==0 && game->active==1);
            assert(rocks.size()==2 && rocks[0].side==1 && rocks[1].side==0);
            assert(game->sides[1].score==1 && game->count.side==0);
        }
        game->shutdown();
    }
    std::cout << "PASS configurable layouts, guard and hammer ownership across ends\n";
}

int main()
{
    targeting();
    physics();
    scoring();
    assert(SDL_SetHint(SDL_HINT_AUDIO_DRIVER,"dummy"));
    assert(initializeFrameModule() == STATUS_OK);
    assert(initializePlayersModule() == STATUS_OK);
    const auto& games=getRegisteredGames();
    const auto& desc=*std::find_if(games.begin(),games.end(),[](const auto& d){return d.name=="Curling";});
    assert(!desc.rosterError({0}).empty() && desc.rosterError({2}).empty());
    Match solo(Mode::Practice,1,2,Layout::Empty);
    assert(solo.init(INVALID_FRAME_ID)==STATUS_OK);
    assert(solo.sides[0].players.empty() && solo.getBarInfo().playerName=="Practice");
    assert(solo.commentator.ready() && solo.crowd.ready() && solo.effects.ready());
    for(auto name:{"button","draw","takeout","double","hurry","steal","blank","extra"})
        assert(solo.commentator.has(name));
    for(auto name:{"release","tap","hit-a","hit-b","out"}) assert(solo.effects.has(name));
    for(auto name:{"draw","takeout","end","victory"}) assert(solo.crowd.has(name));
    bull(solo);
    assert(solo.commentator.queuedSeconds()>0 && solo.crowd.queuedSeconds()>0);
    miss(solo);
    assert(solo.phase == Match::Phase::Finished && solo.sides[0].score == 1);
    solo.shutdown();
    const auto one = createPlayer("One");
    assert(!desc.rosterError({0}).empty());
    const auto two = createPlayer("Two");
    assert(desc.rosterError({0}).empty());
    turns();
    protection();
    hammerDraw(desc);
    openings(desc);
    const auto a = createTeam("Blue");
    assert(!desc.rosterError({1}).empty());
    const auto b = createTeam("Gold");
    assert(!desc.rosterError({1}).empty());
    const auto three = createPlayer("Three");
    assert(setPlayerTeam(one,a)==STATUS_OK && setPlayerTeam(two,b)==STATUS_OK && setPlayerTeam(three,a)==STATUS_OK);
    assert(desc.rosterError({1}).empty() && !desc.rosterError({0}).empty());
    auto practice=std::static_pointer_cast<Match>(desc.createGame({2}));
    assert(practice->init(INVALID_FRAME_ID)==STATUS_OK && practice->ice.stones.empty());
    assert(practice->sides[0].players.empty() && practice->getBarInfo().playerName=="Practice");
    practice->shutdown();
    Match teams(Mode::Teams,1,2,Layout::Empty);
    assert(teams.init(INVALID_FRAME_ID)==STATUS_OK);
    assert(teams.getBarInfo().playerName == "One");
    bull(teams);
    assert(teams.getBarInfo().playerName == "Two");
    miss(teams);
    assert(teams.getBarInfo().playerName == "Three");
    miss(teams);
    miss(teams);
    assert(teams.phase == Match::Phase::Finished);
    teams.shutdown();
    for(auto name:{"Four","Five","Six"}) assert(createPlayer(name)!=INVALID_PLAYER_ID);
    assert(getPlayerCount()==6 && desc.rosterError({2}).empty());
    assert(createTeam("Red")!=INVALID_TEAM_ID && !desc.rosterError({1}).empty());
    auto muted=std::static_pointer_cast<Match>(desc.createGame({2,0,0,1,0,0,1,1,1,1}));
    assert(muted->init(INVALID_FRAME_ID)==STATUS_OK && muted->getBarInfo().playerName=="Practice");
    assert(!muted->effects.ready() && !muted->commentator.ready() && !muted->crowd.ready());
    assert(muted->ice.stones.size()==2 && muted->sides[0].players.empty());
    miss(*muted);
    miss(*muted);
    assert(muted->phase==Match::Phase::Finished && muted->sides[0].score==0);
    muted->shutdown();
    std::vector<HighScores::Board> scores;
    assert(HighScores::load(scores));
    int boards = 0;
    for(const auto& board : scores) if(board.metric == HighScores::Metric::CurlingEnd) ++boards;
    assert(boards == 6);
    shutdownPlayersModule();
    shutdownFrameModule();
    std::cout << "PASS practice, team rotation and separate best ends\n";
}
