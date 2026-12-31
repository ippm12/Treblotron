#include "territory.hpp"
#include "dart/dart_board_geometry.hpp"
#include "game_lib/high_scores.hpp"
#include "game_lib/game_registry.hpp"
#include "players/players.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cassert>
#include <cmath>
#include <iostream>
#include <random>

using namespace Territory;

static void openings()
{
    Map m;
    Rules r;
    for(int n=2;n<=maxSides;++n)
    {
        assert(balancedRounds(n)%n==0);
        for(int k=1;k<=3;++k)
        {
            r.starts=k;
            for(int seed=0;seed<100;++seed)
            {
                r.bonus=seed ? Bonus::Random : Bonus::Ring;
                m.reset(n,r,seed);
                assert(m.objectives[0].owner==-1 && int(m.objectives.size())==starCount(n)+1);
                for(int i=0;i<n;++i) assert(m.scores[i].bonus==(n==2 ? 10 : 5));
                for(size_t i=1;i<m.objectives.size();++i)
                {
                    assert(m.objectives[i].p.squared()<1);
                    for(size_t j=0;j<i;++j) assert((m.objectives[i].p-m.objectives[j].p).squared()>.03);
                    for(const auto& f:m.flags) assert((f.p-m.objectives[i].p).squared()>.03);
                }
            }
        }
    }
    m.reset(3,r,11);
    const auto old=m.objectives[1].p;
    m.reset(3,r,12);
    assert((old-m.objectives[1].p).squared()>1e-8);
    m.reset(3,r,11);
    assert((old-m.objectives[1].p).squared()==0);
}

static double areaGained(const Impact& hit,int side)
{
    double twice=0;
    for(const auto& cell:hit.gains)
    {
        if(cell.side!=side) continue;
        auto a=cell.polygon.back();
        for(const auto& b:cell.polygon)
        {
            twice+=a.x*b.y-a.y*b.x;
            a=b;
        }
    }
    return twice*100/(360*std::sin(std::acos(-1.)/180));
}

static void geometry()
{
    Map m;
    Rules r;
    for(int n=2;n<=maxSides;++n)
        for(int k=1;k<=3;++k)
        {
            r.starts=k;
            m.reset(n,r);
            assert(m.objectives.empty() && int(m.flags.size())==n*k);
            for(const auto& f:m.flags)
            {
                double radius=std::sqrt(f.p.squared());
                assert(radius>DartBoardGeometry::RADIUS_TRIPLE_INNER);
                assert(radius<DartBoardGeometry::RADIUS_OUTER_SINGLE_INNER);
            }
            for(int s=0;s<n;++s)
                assert(m.scores[s].flags==k && std::abs(m.scores[s].area-100./n)<.0001);
        }

    r.bonus=Bonus::Ring;
    r.blastMM=10;
    m.reset(6,r);
    std::mt19937 rng{4321};
    for(int i=0;i<270;++i)
    {
        const double a=rng()%360, radius=(rng()%1001)/1000.;
        m.strike(i%6,a,radius,r);
        double area=0;
        int bonuses=0;
        for(const auto& s:m.scores)
        {
            area+=s.area;
            bonuses+=s.bonus;
        }
        assert(std::abs(area-100)<1e-7 && bonuses<=40);
        assert(m.cells.size()==m.flags.size());
    }
}

static void explosives()
{
    Rules r;
    r.bonus=Bonus::Ring;
    Map m;
    m.reset(2,r);
    assert(m.objectives.size()==5 && m.objectives.front().owner==-1);
    assert(m.scores[0].bonus==10 && m.scores[1].bonus==10);
    const double start=std::sqrt(m.flags[0].p.squared());
    assert(m.strike(0,90,start,r).removed==1);
    assert(m.flags.size()==1 && std::abs(m.scores[0].points()-130)<1e-7);
    assert(m.strike(0,-90,start,r).friendly==1);
    assert(m.flags.empty() && m.objectives.size()==5);
    for(auto& obj:m.objectives) assert(obj.owner==-1);
    assert(m.scores[0].points()==0 && m.scores[1].points()==0);
    assert(!m.strike(1,0,0,r).removed && m.scores[1].bonus==30);
    assert(m.strike(0,0,20./boardMM,r).removed==1);
    assert(m.flags.empty() && m.objectives.size()==5);
    m.strike(1,0,.09,r);
    m.strike(0,180,.09,r);
    assert(m.objectives.front().owner==-1);
    auto blast=m.strike(1,0,0,r);
    assert(blast.removed==2 && blast.friendly==1 && m.flags.empty());
    r.friendlyFire=false;
    m.strike(1,0,.09,r);
    m.strike(0,180,.09,r);
    blast=m.strike(1,0,0,r);
    assert(blast.removed==1 && !blast.friendly && m.flags.size()==1);
    m.strike(1,0,.09,r);
    assert(m.flags.size()==1 && m.scores[1].bonus==30);
    assert(!m.strike(0,0,.09+20.01/boardMM,r).removed);
    assert(!m.strike(0,0,1,r).miss);
    assert(m.strike(0,0,1.0001,r).miss && m.strike(0,0,-1,r).miss);
    assert(m.strike(0,NAN,.3,r).miss && m.strike(0,90,NAN,r).miss && m.flags.size()==3);
}

static void turns(bool cumulative)
{
    Rules r;
    r.rounds=2;
    r.darts=1;
    r.cumulative=cumulative;
    r.bonus=Bonus::Bull;
    Match game(r);
    assert(game.init(INVALID_FRAME_ID)==STATUS_OK);
    for(auto key:{"back","bonus","enemy","friendly","half","lost","multiple","secured","win"})
        assert(game.radio.has(key));
    for(auto key:{"blast-a","blast-b","bonus","bull","multi","plant","round"}) assert(game.effects.has(key));
    game.onDartsCollected();
    assert(!game.visit);
    game.onDartPositionCalculated(0,0);
    game.update(0);
    assert(game.awaitingCollection() && game.map.scores[0].bonus==10 && game.map.flags.size()==3);
    assert(std::abs(areaGained(game.hit,0)-(game.map.scores[0].area-50))<1e-6);
    assert(game.hit.changedStars==std::vector<int>{0} && game.delta[0]==-game.delta[1]);
    game.onDartPositionCalculated(0,.44f);
    game.onDartsCollected();
    assert(game.active==1 && game.map.flags.size()==3 && game.history.empty());
    game.onDartPositionCalculated(0,1.1f);
    game.onDartsCollected();
    assert(game.hit.miss && game.round==2 && game.active==1 && game.history.size()==1);
    assert(game.total[0]==(cumulative ? game.history[0][0] : 0));
    assert(game.history[0][0]+game.history[0][1]==11000);
    game.onDartPositionCalculated(0,0);
    game.onDartsCollected();
    assert(game.hit.removed==1 && game.active==0 && game.map.objectives[0].owner==-1);
    assert(game.hit.fallen[0].side==0 && game.stats[1].enemies==1);
    assert(std::abs(areaGained(game.hit,1)-game.delta[1]/100.)<.006);
    game.onMissedThrow();
    game.onDartsCollected();
    assert(game.finished && game.history.size()==2);
    for(int i=0;i<2;++i) assert(game.total[i]==5000+(cumulative ? game.history[0][i] : 0));
    game.onMissedThrow();
    game.onDartsCollected();
    assert(game.history.size()==2);
    assert(game.stats[0].bonuses==(cumulative ? 10 : 0));
    assert(game.stats[0].peak>5000 && game.stats[0].planted==1 && game.stats[0].gain>0);
    const auto total=game.total;
    game.onKeyDown(SDLK_S);
    assert(game.showStats);
    game.onKeyDown(SDLK_R);
    assert(!game.showStats && game.replay.playing);
    game.onGamepadButton(SDL_GAMEPAD_BUTTON_SOUTH,true);
    game.update(3);
    assert(game.replay.paused && game.replay.cursor==0);
    game.onKeyDown(SDLK_SPACE);
    game.onGamepadButton(SDL_GAMEPAD_BUTTON_DPAD_RIGHT,true);
    assert(game.replay.speed==2 && !game.replay.paused);
    for(int i=0;i<50 && game.replay.cursor<4;++i) game.update(.1f);
    assert(game.replay.cursor==4 && game.replay.total==total && game.hit.miss);
    for(int i=0;i<20;++i) game.update(.1f);
    assert(!game.replay.playing && game.total==total && game.stats[0].planted==1);
    assert(game.stats[1].enemies==1 && game.history.size()==2 && game.log.size()==4);
    game.shutdown();
}

static void fullMatch(const GameDescriptor& desc)
{
    auto game=std::static_pointer_cast<Match>(desc.createGame({}));
    assert(game->init(INVALID_FRAME_ID)==STATUS_OK && game->rules.rounds==6);
    game->play(90,.6);
    assert(game->flagChange[1]==-1 && game->stats[0].peak==10000);
    game->play(0,.08);
    game->onDartsCollected(); // Early pickup.
    game->play(180,.08);
    assert(game->flagChange[1]==1);
    game->play(0,0);
    assert(game->hit.fallen.size()==2 && game->stats[1].largest==2);
    assert(game->stats[1].friendly==1 && game->stats[1].enemies==1);
    game->onDartsCollected();
    assert(game->active==1 && game->round==2);
    int openers[]={1,0};
    while(!game->finished)
    {
        if(game->visit==0) ++openers[game->active];
        game->onMissedThrow();
        game->onDartsCollected();
    }
    assert(openers[0]==openers[1]);
    game->onKeyDown(SDLK_R);
    game->update(.6f);
    assert(game->replay.cursor==1 && game->hit.removed==1);
    game->onGamepadButton(SDL_GAMEPAD_BUTTON_EAST,true);
    assert(game->finished && !game->replay.playing && game->stats[1].largest==2);
    game->shutdown();
}

int main()
{
    openings();
    geometry();
    explosives();
    assert(SDL_SetHint(SDL_HINT_AUDIO_DRIVER,"dummy"));
    assert(initializeFrameModule()==STATUS_OK && initializePlayersModule()==STATUS_OK);
    const auto& games=getRegisteredGames();
    auto d=std::find_if(games.begin(),games.end(),[](auto& desc){return desc.name=="Territory Wars";});
    assert(d!=games.end() && !d->rosterError({0}).empty());
    auto one=createPlayer("One"),two=createPlayer("Two");
    assert(d->rosterError({0}).empty() && !d->rosterError({1}).empty());
    turns(true);
    turns(false);
    std::vector<HighScores::Board> boards;
    assert(HighScores::load(boards) && boards.size()==2);
    for(const auto& board:boards) assert(board.metric==HighScores::Metric::TerritoryPoints);
    assert(HighScores::formatValue(HighScores::Metric::TerritoryPoints,12205)=="122.05");
    fullMatch(*d);
    auto blue=createTeam("Blue"),gold=createTeam("Gold");
    assert(setPlayerTeam(one,blue)==STATUS_OK && setPlayerTeam(two,gold)==STATUS_OK);
    assert(setPlayerTeam(createPlayer("Three"),blue)==STATUS_OK && d->rosterError({1}).empty());
    auto game=std::static_pointer_cast<Match>(d->createGame({1,0,0,2,4,1,2,1,1,1}));
    assert(game->init(INVALID_FRAME_ID)==STATUS_OK && game->count==2 && game->map.flags.size()==6);
    assert(!game->effects.ready() && !game->radio.ready() && !game->rules.friendlyFire);
    assert(game->rules.blastMM==30 && !game->rules.cumulative && game->map.objectives.size()==5);
    for(auto name:{"One","Two","Two","Three","One","Two"})
    {
        assert(game->getBarInfo().playerName==name);
        game->onMissedThrow();
        game->onDartsCollected();
    }
    assert(game->finished);
    game->shutdown();
    shutdownPlayersModule();
    shutdownFrameModule();
    std::cout<<"Territory Wars geometry, blasts, bonuses, visits, teams, audio and records passed\n";
}
