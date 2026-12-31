#include "territory.hpp"
#include "game_lib/game_manager.hpp"
#include "game_lib/game_registry.hpp"
#include "game_lib/high_scores.hpp"
#include "games/main_menu.hpp"
#include "players/players.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cmath>
#include <random>

namespace Territory
{
namespace
{
std::string rosterError(bool teams)
{
    if(getPlayerCount()>maxSides) return "Choose up to six players in Player Settings.";
    if(!teams) return getPlayerCount()<2 ? "Choose at least two players in Player Settings." : "";
    if(getTeamCount()<2) return "Create at least two teams in Player Settings.";
    for(int i=0;i<getTeamCount();++i)
        if(getPlayerIndicesForTeam(getTeamByIndex(i)).empty())
            return "Assign at least one player to each team in Player Settings.";
    return {};
}

struct Register
{
    Register()
    {
        GameDescriptor d;
        d.name = "Territory Wars";
        d.caption = "Plant flags and redraw borders";
        d.description = "Control the most land. A hit near a flag detonates your dart and clears nearby flags.";
        d.coverPath = "assets/games/territory/cover.svg";
        d.maxPlayers = maxSides;
        d.settings = {
            {"Mode", {{"Singles"},{"Teams"}}, 0},
            {"Rounds", {{"3"},{"5"},{"7"},{"10"},{"15"},{"Balanced"}}, 5},
            {"Darts per turn", {{"1"},{"2"},{"3"}}, 2},
            {"Starting flags per side", {{"1"},{"2"},{"3"}}, 0},
            {"Blast radius", {{"10 mm"},{"15 mm"},{"20 mm"},{"25 mm"},{"30 mm"}}, 2},
            {"Friendly fire", {{"On"},{"Off"}}, 0},
            {"Bonus regions", {{"Off"},{"Bull +10"},{"Bull and stars"},{"Random stars"}}, 0},
            {"Scoring", {{"Every round"},{"Final map only"}}, 0},
            {"Announcer", {{"Field Commander"},{"Off"}}, 0},
            {"Sound effects", {{"On"},{"Off"}}, 0}
        };
        d.updateSettings=[](auto& settings,const auto& v){
            const int n=std::clamp<int>(!v.empty() && v[0] ? getTeamCount() : getPlayerCount(),2,maxSides);
            settings[1].options[5].label="Balanced  ("+std::to_string(balancedRounds(n))+")";
            const auto stars=std::to_string(starCount(n))+" stars";
            settings[6].options[2].label="Bull + "+stars;
            settings[6].options[3].label="Bull + "+stars+" (random)";
        };
        d.rosterError = [](const auto& v){ return rosterError(!v.empty() && v[0]==1); };
        d.createGame = [](const auto& v){
            auto choice = [&](size_t row, size_t n, int fallback=0){
                return row<v.size() && v[row]<n ? int(v[row]) : fallback;
            };
            constexpr int lengths[] = {3,5,7,10,15,0};
            Rules r;
            r.teams = choice(0,2);
            r.rounds = lengths[choice(1,6,5)];
            r.darts = choice(2,3,2)+1;
            r.starts = choice(3,3)+1;
            r.blastMM = 10+5*choice(4,5,2);
            r.friendlyFire = !choice(5,2);
            r.bonus = static_cast<Bonus>(choice(6,4));
            r.cumulative = !choice(7,2);
            return std::make_shared<Match>(r,GameAudioOptions{!choice(8,2),!choice(9,2),false});
        };
        d.preview = preview;
        registerGame(d);
    }
} registration;
}

Match::Match(Rules options,GameAudioOptions sound) : Game("Territory Wars"),rules(options),audio(sound) {}

Status Match::init(FrameID frame)
{
    m_frameId = frame;
    font = loadFont("assets/fonts/Roboto-Regular.ttf",30);
    large = loadFont("assets/fonts/Roboto-Regular.ttf",70);
    if(font==INVALID_FONT_ID || large==INVALID_FONT_ID) return STATUS_ERROR_GENERIC;
    error = rosterError(rules.teams);
    if(!error.empty()) return STATUS_OK;
    if(frame!=INVALID_FRAME_ID) hints.init();
    count = rules.teams ? getTeamCount() : getPlayerCount();
    for(int i=0;i<count;++i)
    {
        if(rules.teams)
        {
            const auto id = getTeamByIndex(i);
            sides[i].name = getTeamName(id);
            sides[i].players = getPlayerIndicesForTeam(id);
        }
        else
        {
            sides[i].name = getPlayerName(getPlayerByIndex(i));
            sides[i].players.push_back(uint8_t(i));
        }
    }
    if(!rules.rounds) rules.rounds=balancedRounds(count);
    map.reset(count,rules,rules.bonus==Bonus::Random ? std::random_device{}() : 0);
    opening=map;
    for(int i=0;i<count;++i) stats[i].peak=points(map.scores[i].area);
    if(audio.effects) effects.load("assets/games/territory/audio/effects",5,AudioGroup::Effects);
    if(audio.announcer) radio.load("assets/games/territory/audio/radio");
    return STATUS_OK;
}

void Match::shutdown()
{
    layer.reset();
    oldLayer.reset();
    effects.close();
    radio.close();
    if(m_frameId!=INVALID_FRAME_ID) hints.shutdown();
    if(font!=INVALID_FONT_ID) unloadFont(font);
    if(large!=INVALID_FONT_ID) unloadFont(large);
    font=large=INVALID_FONT_ID;
}

int Match::points(double value) { return int(std::lround(value*100)); }

void Match::play(double angle, double radius)
{
    if(!isPauseable() || awaitingCollection()) return;
    ++darts;
    log.push_back({active,round,darts,angle,radius});
    resolve(map,log.back());
}

void Match::resolve(Map& target,const Throw& shot)
{
    const int side=shot.side;
    const auto before=target.scores;
    hit=target.strike(side,shot.angle,shot.radius,rules);
    hitAge=0;
    for(int i=0;i<count;++i)
    {
        const auto& s=target.scores[i];
        prior[i]=points(before[i].points());
        delta[i]=points(s.area)-points(before[i].area);
        flagChange[i]=!s.flags && before[i].flags ? -1 : !before[i].flags && s.flags ? 1 : 0;
        if(!replay.playing) stats[i].peak=std::max(stats[i].peak,points(s.area));
    }
    if(hit.miss)
    {
        message = "Miss";
        return;
    }
    changed = true;
    const auto& now=target.scores[side];
    const auto& was=before[side];
    if(!replay.playing)
    {
        auto& s=stats[side];
        s.planted+=now.flags>was.flags;
        s.enemies+=hit.removed-hit.friendly;
        s.friendly+=hit.friendly;
        s.largest=std::max(s.largest,hit.removed);
        s.gain=std::max(s.gain,delta[side]);
    }
    const bool sound=!replay.playing || replay.speed==1;
    const char* call = nullptr;
    if(hit.removed)
    {
        if(sound)
        {
            if(hit.removed>1) effects.playEffect("multi");
            else effects.playVariant("blast");
        }
        message = hit.friendly==hit.removed ? "Friendly fire" :
                  hit.removed>1 ? "Multiple flags down" : "Flag destroyed";
        if(!now.flags && was.flags) call="lost";
        else if(hit.friendly) call="friendly";
        else call=hit.removed>1 ? "multiple" : "enemy";
    }
    else
    {
        const bool gained = now.bonus>was.bonus;
        message = !was.flags ? "Back on the map" : gained ? "Bonus secured" :
                  now.flags==was.flags ? "Flag defended" : "Flag planted";
        if(sound) effects.playEffect("plant",.8f);
        if(!was.flags) call="back";
        else if(gained) call="bonus";
        else if(was.area<49.995 && now.area>=49.995) call="half";
        else if(now.area-was.area>12) call="secured";
    }
    if(sound)
    {
        for(int i:hit.changedStars)
        {
            if(target.objectives[i].owner<0) continue;
            effects.playEffect(i==0 ? "bull" : "bonus",.55f,.12f);
            break;
        }
    }
    if(replay.playing) return;
    if(call && (call!=lastCall || callAge>=15) && radio.queuedSeconds()==0 &&
       radio.playEffect(call,.9f,.15f))
    {
        lastCall=call;
        callAge=0;
    }
}

void Match::consume()
{
    consumeDartLandedCount();
    DartPosition dart;
    while(popDartPosition(dart)) play(dart.angle,dart.normalizedRadius);
}

void Match::update(float dt)
{
    if(replay.playing)
    {
        if(!replay.paused) advanceReplay(dt*replay.speed);
        return;
    }
    hitAge += dt;
    callAge += dt;
    awardAge += dt;
    consume();
    if(hitAge>.35f) oldLayer.reset();
}

void Match::onMissedThrow()
{
    consume();
    play(0,2);
}

void Match::scoreRound()
{
    Points snapshot{};
    for(int i=0;i<count;++i)
    {
        snapshot[i]=points(map.scores[i].points());
        if(rules.cumulative || round==rules.rounds)
        {
            total[i]+=snapshot[i];
            stats[i].bonuses+=map.scores[i].bonus;
        }
    }
    history.push_back(snapshot);
    awardAge=0;
    effects.playEffect("round",.74f);
    if(round!=rules.rounds) return;

    finished = true;
    const int best = *std::max_element(total.begin(),total.begin()+count);
    if(std::count(total.begin(),total.begin()+count,best)==1) radio.play("win");
    using std::to_string;
    std::string mode = to_string(count)+(rules.teams ? " teams" : " players")+
        " / "+to_string(rules.rounds)+" rounds / "+to_string(rules.darts)+" darts / "+
        to_string(rules.starts)+" flags / "+to_string(rules.blastMM)+" mm"+
        (rules.friendlyFire ? "" : " / allies safe")+
        (rules.bonus==Bonus::Off ? "" : rules.bonus==Bonus::Bull ? " / bull" :
         rules.bonus==Bonus::Random ? " / random stars" :
         count==2 && rules.starts!=2 ? " / five bonuses" : " / balanced stars")+
        (rules.cumulative ? " / cumulative" : " / final");
    HighScores::Board board{HighScores::Metric::TerritoryPoints,mode,{}};
    for(int i=0;i<count;++i) board.entries.push_back({sides[i].name,total[i]});
    HighScores::record({board});
}

void Match::onDartsCollected()
{
    consume();
    if(!isPauseable() || !darts) return;
    auto& side=sides[active];
    side.next=(side.next+1)%side.players.size();
    darts=0;
    if(++visit==count)
    {
        scoreRound();
        if(finished) return;
        visit=0;
        ++round;
    }
    active=(round-1+visit)%count;
    if(!rules.friendlyFire) changed=true;
}

GameBarInfo Match::getBarInfo() const
{
    if(!isPauseable()) return {};
    const auto& side=sides[active];
    return makeBarInfo(false,awaitingCollection(),side.players[side.next],rules.darts-darts,
                       rules.teams ? side.name : "Round "+std::to_string(round)+" / "+std::to_string(rules.rounds));
}

void Match::toggleReplay()
{
    const bool start=!replay.playing;
    replay={};
    replay.playing=start;
    if(start)
    {
        replay.map=opening;
        showStats=false;
    }
    layer.reset();
    oldLayer.reset();
    changed=true;
    hit={};
    hitAge=awardAge=10;
    message.clear();
}

void Match::advanceReplay(float dt)
{
    hitAge+=dt;
    replay.wait-=dt;
    if(hitAge>.35f) oldLayer.reset();
    if(replay.wait>0) return;
    if(replay.cursor==log.size())
    {
        toggleReplay();
        return;
    }
    const auto& shot=log[replay.cursor++];
    resolve(replay.map,shot);
    if(!rules.friendlyFire) changed=true;
    const bool last=replay.cursor==log.size();
    const bool end=last || log[replay.cursor].round!=shot.round;
    if(end && (rules.cumulative || last))
        for(int i=0;i<count;++i) replay.total[i]+=history[shot.round-1][i];
    replay.wait+=last ? 2.f : end ? 1.45f : .85f;
    replay.wait=std::max(.05f,replay.wait);
}

bool Match::reviewKey(uint32_t key)
{
    if(key==SDLK_R) { toggleReplay(); return true; }
    if(replay.playing)
    {
        if(key==SDLK_ESCAPE) toggleReplay();
        else if(key==SDLK_SPACE || key==SDLK_RETURN) replay.paused=!replay.paused;
        else if(key==SDLK_RIGHT) replay.speed=std::min(4,replay.speed*2);
        else if(key==SDLK_LEFT) replay.speed=std::max(1,replay.speed/2);
        return true;
    }
    if(key==SDLK_S) { showStats=!showStats; return true; }
    if(!showStats) return false;
    if(key==SDLK_ESCAPE || key==SDLK_RETURN) showStats=false;
    return true;
}

void Match::action(GameOverAction selection)
{
    if(selection==GameOverAction::Restart) restartCurrentGame();
    else if(selection==GameOverAction::MainMenu) loadGame(std::make_shared<MainMenu>());
}

void Match::onKeyDown(uint32_t key)
{
    if(!error.empty()) action(GameOverAction::MainMenu);
    else if(finished && !reviewKey(key)) action(handleGameOverKey(key,menu));
}

void Match::onGamepadButton(uint8_t button,bool down)
{
    if(!down) return;
    if(!error.empty()) action(GameOverAction::MainMenu);
    else if(finished)
    {
        uint32_t key=0;
        switch(button)
        {
        case SDL_GAMEPAD_BUTTON_NORTH: key=SDLK_R; break;
        case SDL_GAMEPAD_BUTTON_WEST: key=SDLK_S; break;
        case SDL_GAMEPAD_BUTTON_SOUTH: key=SDLK_RETURN; break;
        case SDL_GAMEPAD_BUTTON_EAST: key=SDLK_ESCAPE; break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT: key=SDLK_LEFT; break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: key=SDLK_RIGHT; break;
        }
        if(!reviewKey(key)) action(handleGameOverGamepad(button,menu));
    }
}
}
