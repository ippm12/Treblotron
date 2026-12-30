#include "curling.hpp"
#include "game_lib/game_manager.hpp"
#include "game_lib/high_scores.hpp"
#include "game_lib/game_registry.hpp"
#include "games/main_menu.hpp"
#include "players/players.hpp"
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL_keycode.h>
#include <algorithm>
#include <numbers>
#include <random>

namespace Curling
{
namespace
{
constexpr int lengths[] = {1, 3, 6, 8};
constexpr int stoneCounts[] = {2, 4, 6, 8};
Mode selectedMode(const std::vector<size_t>& values)
{
    return !values.empty() && values[0] <= 2 ? static_cast<Mode>(values[0]) : Mode::Singles;
}

std::string rosterError(Mode mode)
{
    if(mode == Mode::Singles && getPlayerCount() != 2)
        return "Singles needs exactly two players. Check Player Settings or choose Practice.";
    if(mode == Mode::Teams && getPlayerCount() > 6)
        return "Curling supports up to six players across two teams.";
    if(mode == Mode::Teams && (getTeamCount() != 2 ||
       getPlayerIndicesForTeam(getTeamByIndex(0)).empty() ||
       getPlayerIndicesForTeam(getTeamByIndex(1)).empty()))
        return "Set up exactly two teams with at least one player each in Player Settings.";
    return {};
}

constexpr const char* layoutNames[] = {"Standard (centre guard)", "Empty ice", "Power play left", "Power play right"};
Layout selectedLayout(Mode mode, size_t index)
{
    // Practice offers the same drills, with empty ice first.
    if(index >= std::size(layoutNames)) index = 0;
    if(mode == Mode::Practice && index < 2) index = 1-index;
    return static_cast<Layout>(index);
}

Rules selectedRules(const std::vector<size_t>& values)
{
    Rules rules;
    if(values.size()>4 && values[4]<4) rules.hammer = static_cast<Hammer>(values[4]);
    if(values.size()>5) rules.protect = values[5]==0;
    if(values.size()>6 && values[6]<3) rules.speed = static_cast<IceSpeed>(values[6]);
    if(selectedMode(values)==Mode::Practice)
    {
        rules.protect = false;
        rules.hammer = Hammer::Second;
    }
    return rules;
}

struct Register
{
    Register()
    {
        GameDescriptor d;
        d.name = "Curling";
        d.caption = "Draw, sweep and take out";
        d.description = "One dart sets the line and weight. The next adds curl.";
        d.coverPath = "assets/games/curling/cover.svg";
        d.maxPlayers = 6;
        d.settings = {
            {"Mode", {{"Singles"}, {"Teams"}, {"Practice"}}, 0},
            {"Ends", {{"1"}, {"3"}, {"6"}, {"8"}}, 1},
            {"Stones per side", {{"2"}, {"4"}, {"6"}, {"8"}}, 1},
            {"Starting layout", {{layoutNames[0]}, {layoutNames[1]}, {layoutNames[2]}, {layoutNames[3]}}, 0},
            {"First hammer", {{"Player 2"}, {"Player 1"}, {"Random"}, {"Draw to the button"}}, 0},
            {"Protected stones", {{"First 3 deliveries"}, {"Off"}}, 0},
            {"Ice speed", {{"Slow"}, {"Normal"}, {"Fast"}}, 1},
            {"Announcer", {{"Canadian Commentator"}, {"Off"}}, 0},
            {"Sound effects", {{"On"}, {"Off"}}, 0},
            {"Crowd", {{"On"}, {"Off"}}, 0}
        };
        d.updateSettings = [](auto& settings, auto& values) {
            const auto mode = selectedMode(values);
            for(size_t i=0; i<2; ++i)
                settings[3].options[i].label = layoutNames[static_cast<size_t>(selectedLayout(mode,i))];
            if(mode == Mode::Practice)
            {
                settings[4].options = {{"Not used"}};
                settings[5].options = {{"Off"}};
                if(values.size()>5) values[4] = values[5] = 0;
            }
            else
            {
                for(int i=0;i<2;++i)
                {
                    auto& label = settings[4].options[1-i].label;
                    if(mode==Mode::Teams)
                        label = i<getTeamCount() ? getTeamName(getTeamByIndex(i)) : "Team "+std::to_string(i+1);
                    else if(i<getPlayerCount()) label = getPlayerName(getPlayerByIndex(i));
                }
            }
        };
        d.preview = [](const auto& ui,const auto& values,float x,float y,float w,float h) {
            auto mode = selectedMode(values);
            previewLayout(ui,selectedLayout(mode,values[3]),selectedRules(values).hammer,
                          mode==Mode::Practice,x,y,w,h);
        };
        d.rosterError = [](const auto& values) { return rosterError(selectedMode(values)); };
        d.createGame = [](const std::vector<size_t>& values) {
            const int ends = values.size() > 1 && values[1] < 4 ? lengths[values[1]] : 3;
            const int rocks = values.size() > 2 && values[2] < 4 ? stoneCounts[values[2]] : 4;
            const auto mode = selectedMode(values);
            auto enabled = [&](size_t i){ return values.size() <= i || values[i] == 0; };
            const GameAudioOptions audio{enabled(7),enabled(8),enabled(9)};
            return std::make_shared<Match>(mode, ends, rocks, selectedLayout(mode,values.size()>3 ? values[3] : 0),
                                           audio,selectedRules(values));
        };
        registerGame(d);
    }
} registration;
}

Match::Match(Mode type, int ends, int stones, Layout opening, GameAudioOptions sound, Rules options)
    : Game("Curling"), mode(type), layout(opening), rules(options), audio(sound), scheduled(ends), perSide(stones) {}

Status Match::init(FrameID frame)
{
    m_frameId = frame;
    font = loadFont("assets/fonts/Roboto-Regular.ttf", 30);
    large = loadFont("assets/fonts/Roboto-Regular.ttf", 72);
    if(font == INVALID_FONT_ID || large == INVALID_FONT_ID) return STATUS_ERROR_GENERIC;
    if(frame != INVALID_FRAME_ID) hints.init();

    if(!rosterError(mode).empty())
    {
        set(Phase::SetupError);
        return STATUS_OK;
    }
    sideCount = mode == Mode::Practice ? 1 : 2;
    for(int i = 0; i < sideCount; ++i)
    {
        if(mode == Mode::Practice)
        {
            sides[0].name = "Practice";
            sides[1].name = "Target";
        }
        else if(mode == Mode::Teams)
        {
            const auto id = getTeamByIndex(i);
            sides[i].name = getTeamName(id);
            sides[i].players = getPlayerIndicesForTeam(id);
        }
        else
        {
            sides[i].name = getPlayerName(getPlayerByIndex(i));
            sides[i].players.push_back(static_cast<uint8_t>(i));
        }
    }
    if(sideCount==2)
    {
        if(rules.hammer == Hammer::First) hammer = 0;
        if(rules.hammer == Hammer::Random)
        {
            std::random_device rng;
            hammer = std::uniform_int_distribution<int>(0,1)(rng);
        }
        contest = rules.hammer == Hammer::Draw;
    }
    startEnd();
    const std::string path = "assets/games/curling/audio/";
    if(audio.effects)
    {
        effects.load(path+"effects",6,AudioGroup::Effects);
        slide.load(path+"slide",1,AudioGroup::Effects);
        broom.load(path+"broom",1,AudioGroup::Effects);
    }
    if(audio.announcer) commentator.load(path+"commentator");
    if(audio.crowd) crowd.load(path+"crowd",2,AudioGroup::Crowd);
    return STATUS_OK;
}

void Match::startEnd()
{
    ice = {};
    ice.speed = rules.speed;
    active = 1 - hammer;
    if(!contest) ice.place(layout,hammer);
    last.showPath = false;
    count = ice.count();
}

void Match::shutdown()
{
    for(auto* player : {&effects,&slide,&broom,&commentator,&crowd}) player->close();
    sheet.reset();
    dialImages = {};
    stoneImages = {};
    if(m_frameId != INVALID_FRAME_ID) hints.shutdown();
    if(font != INVALID_FONT_ID) unloadFont(font);
    if(large != INVALID_FONT_ID) unloadFont(large);
    font = large = INVALID_FONT_ID;
}

bool Match::isPauseable() const
{
    return phase != Phase::Finished && phase != Phase::SetupError;
}

void Match::set(Phase next)
{
    phase = next;
    age = 0;
}

void Match::aim(DartPosition dart)
{
    if(phase != Phase::Line && phase != Phase::Handle) return;
    replaying = false;
    last.showPath = false;
    if(!std::isfinite(dart.angle) || !(dart.normalizedRadius >= 0 && dart.normalizedRadius <= 1))
    {
        onMissedThrow();
        return;
    }
    // Vision uses screen angles, with 20 at -90 degrees.
    const float a = dart.angle * (std::numbers::pi_v<float> / 180);
    const Vec p{std::cos(a)*dart.normalizedRadius, std::sin(a)*dart.normalizedRadius};
    if(phase == Phase::Line)
    {
        first = p;
        shot.line(p);
        lineSetAt = clock;
        set(Phase::Handle);
    }
    else
    {
        second = p;
        shot.handle(p);
        set(Phase::Release);
    }
}

void Match::onMissedThrow()
{
    // Skipping the handle dart must not grant a perfectly straight delivery.
    if(phase == Phase::Line || phase == Phase::Handle)
    {
        replaying = last.showPath = false;
        settle(Outcome::Miss);
    }
}

bool Match::awaitingCollection() const
{
    return !collected && (phase == Phase::Release || phase == Phase::Moving || phase == Phase::Result);
}

void Match::onDartsCollected()
{
    // A camera can publish the second position and pickup in one tick.
    consumeShots();
    if(phase == Phase::Handle) onMissedThrow();
    if(awaitingCollection()) collected = true;
}

GameBarInfo Match::getBarInfo() const
{
    if(replaying) return {GameState::PlayerTurn,sides[last.side].name,0,"Replay"};
    if(!isPauseable()) return {};
    const auto& side = sides[active];
    const uint8_t darts = phase == Phase::Line ? 2 : phase == Phase::Handle ? 1 : 0;
    const auto status = phase == Phase::Line ? "Line and weight" :
                        phase == Phase::Handle ? "Curl and trim" :
                        phase == Phase::Release ? "Delivery" :
                        phase == Phase::Moving ? (ice.sweeping ? "Sweeping" : "On the ice") :
                        endComplete ? "End complete" : resultText();
    const bool pickup = phase == Phase::Result && !collected;
    if(mode == Mode::Practice)
        return {pickup ? GameState::CollectDarts : GameState::PlayerTurn, side.name,
                darts, pickup ? "Collect Darts" : status};
    return makeBarInfo(false, pickup,
                       side.players[side.next], darts, status);
}

const char* Match::resultText() const
{
    switch(outcome)
    {
        case Outcome::Miss: return "Missed delivery";
        case Outcome::Out: return "Out of play";
        case Outcome::Contact: return "Contact";
        case Outcome::House: return "In the house";
        case Outcome::Guard: return "Guard";
        case Outcome::Foul: return "Protected stone removed";
    }
    return "";
}

void Match::settle(Outcome result)
{
    outcome = result;
    if(contest)
    {
        draws[active] = result == Outcome::Miss ? INFINITY : ice.nearest(active);
        set(Phase::Result);
        return;
    }
    ++sides[active].used;
    count = ice.count();
    endComplete = sides[0].used == perSide && (sideCount == 1 || sides[1].used == perSide);
    if(endComplete)
    {
        for(int i = 0; i < sideCount; ++i)
        {
            const int gain = count.side == i ? count.points : 0;
            sides[i].ends.push_back(gain);
            sides[i].score += gain;
        }
        if(count.points && count.side < sideCount)
        {
            std::string category = sideCount == 1 ? "Practice" : mode == Mode::Teams ? "Teams" : "Singles";
            category += "   /   " + std::to_string(perSide) + " stones";
            if(layout != Layout::Empty) category += "   /   " + std::string(layoutNames[static_cast<size_t>(layout)]);
            if(sideCount == 2 && rules.protect) category += "   /   Protected";
            if(rules.speed != IceSpeed::Normal) category += rules.speed == IceSpeed::Slow ? "   /   Slow" : "   /   Fast";
            HighScores::record({{HighScores::Metric::CurlingEnd, category,
                                {{sides[count.side].name, count.points}}}});
        }
    }
    soundResult();
    set(Phase::Result);
}

void Match::nextDraw()
{
    if(active == 0)
    {
        active = 1;
        ice = {};
        ice.speed = rules.speed;
        last.showPath = false;
        redraw = false;
        return;
    }
    // A pair of misses is also a tie. Never subtract two infinities.
    if(draws[0] == draws[1] || std::abs(draws[0]-draws[1]) < .001f)
    {
        redraw = true;
        draws.fill(INFINITY);
    }
    else
    {
        hammer = draws[0] < draws[1] ? 0 : 1;
        contest = false;
    }
    startEnd();
}

bool Match::protectedShot() const
{
    return sideCount==2 && !contest && rules.protect && sides[0].used+sides[1].used < 3;
}

void Match::finishShot()
{
    last.showPath = true;
    if(protectedShot())
    {
        // Any previously live stone is protected, including our own and
        // stones removed indirectly by a chain of collisions.
        for(size_t i=0;i+1<last.start.stones.size();++i)
        {
            if(last.start.stones[i].live && !ice.stones[i].live)
            {
                ice.stones = last.start.stones;
                ice.stones.pop_back();
                ice.takeouts = 0;
                last.foul = true;
                settle(Outcome::Foul);
                return;
            }
        }
    }
    const auto& s = ice.stones.back();
    settle(!s.live ? Outcome::Out : ice.contact ? Outcome::Contact :
           s.p.length() <= house + radius ? Outcome::House : Outcome::Guard);
}

bool Match::canReplay() const
{
    return !last.sweeps.empty() && (phase==Phase::Result || phase==Phase::Line || phase==Phase::Finished);
}

void Match::toggleReplay()
{
    if(!canReplay()) return;
    replaying = !replaying;
    if(!replaying) return;
    playback = last.start;
    replayStep = 0;
    replayTime = replaySweep = 0;
}

void Match::updateReplay(float dt)
{
    replayTime += dt;
    for(auto& b : playback.bursts) b.age += dt;
    std::erase_if(playback.bursts, [](const Burst& b){ return b.age >= .42f; });
    while(replayStep < last.sweeps.size() && replayTime >= step)
    {
        playback.advance(last.sweeps[replayStep++]);
        if(playback.sweeping) replaySweep += step;
        replayTime -= step;
    }
    if(replayStep == last.sweeps.size() && replayTime >= 1.f) replaying = false;
}

void Match::nextDelivery()
{
    if(contest)
    {
        nextDraw();
        collected = false;
        shot = {};
        set(Phase::Line);
        return;
    }
    auto& side = sides[active];
    if(!side.players.empty()) side.next = (side.next + 1) % side.players.size();
    if(endComplete)
    {
        if(end >= scheduled && (sideCount == 1 || sides[0].score != sides[1].score))
        {
            set(Phase::Finished);
            return;
        }
        // The non-scoring side gets last stone. A blank retains the hammer.
        if(count.points && sideCount == 2) hammer = 1 - count.side;
        ++end;
        for(auto& team : sides) team.used = 0;
        startEnd();
    }
    else if(sideCount == 2) active = 1 - active;
    collected = endComplete = false;
    shot = {};
    set(Phase::Line);
}

void Match::consumeShots()
{
    consumeDartLandedCount();
    DartPosition dart;
    while(popDartPosition(dart)) aim(dart);
}

void Match::soundMotion(float dt)
{
    float speed = 0;
    if(phase == Phase::Moving)
        for(const auto& stone : ice.stones) speed = std::max(speed,stone.v.length());
    slide.updateLoop("slide",speed / 840);
    broom.updateLoop("sweep",ice.sweeping ? .52f : 0);
    if(!ice.sweeping) return;
    sweepTime += dt;
    // Reserve the sweep call for sustained brushing on a short draw.
    if(!calledSweep && sweepTime > .55f && shot.target.y > 0 && shot.target.y < house &&
       !commentator.queuedSeconds())
    {
        commentator.play("hurry");
        calledSweep = true;
    }
}

void Match::soundResult()
{
    const bool matchEnd = endComplete && sideCount == 2;
    const bool finalEnd = matchEnd && end >= scheduled;
    const bool tied = sides[0].score == sides[1].score;
    const char* line = nullptr;
    const char* reaction = nullptr;
    if(outcome != Outcome::Miss && ice.takeouts)
    {
        line = ice.takeouts > 1 ? "double" : "takeout";
        if(ice.takeouts > 1 || count.side == active) reaction = "takeout";
    }
    else if(outcome == Outcome::House && count.counts(ice.stones.back()))
    {
        const float d = ice.stones.back().p.length();
        if(d <= 23) line = "button";
        else if(d <= house/3 && std::abs(shot.curl) > .3f) line = "draw";
        if(line) reaction = "draw";
    }
    // Give the end result priority over a shot call. Keep the crowd separate.
    if(finalEnd && tied) line = "extra";
    else if(matchEnd && !count.points) line = "blank";
    else if(matchEnd && count.side != hammer) line = "steal";
    if(finalEnd && !tied) reaction = "victory";
    else if(matchEnd && count.points && !reaction) reaction = "end";
    if(line) commentator.play(line);
    if(reaction) crowd.playEffect(reaction,.65f,.14f);
}

void Match::update(float dt)
{
    clock += dt;
    if(replaying)
    {
        // If play has already resumed on the physical board, the real dart
        // interrupts a replay at the start of a turn and is processed once.
        consumeShots();
        if(replaying)
        {
            updateReplay(dt);
            return;
        }
    }
    age += dt;
    for(auto& b : ice.bursts) b.age += dt;
    std::erase_if(ice.bursts, [](const Burst& b){ return b.age >= .42f; });
    consumeShots();

    if(phase == Phase::Release && age >= .45f)
    {
        ice.release(active, shot);
        last.start = ice;
        last.start.bursts.clear();
        last.side = active;
        last.draw = contest;
        last.foul = last.showPath = false;
        last.sweeps.clear();
        last.path.clear();
        last.path.push_back(shot.start());
        effects.playEffect("release",.6f);
        calledSweep = false;
        sweepTime = 0;
        accumulator = age - .45f;
        set(Phase::Moving);
    }
    else if(phase == Phase::Moving) accumulator += dt;

    const auto oldBursts = ice.bursts.size();
    const bool moving = phase == Phase::Moving;
    while(phase == Phase::Moving && accumulator >= step)
    {
        accumulator -= step;
        last.sweeps.push_back(space || pad);
        const bool sliding = ice.advance(space || pad);
        const Vec p = ice.stones.back().p;
        const Vec delta = p-last.path.back();
        if(delta.dot(delta) >= 36 || !sliding) last.path.push_back(p);
        if(!sliding) finishShot();
    }
    for(size_t i = oldBursts; i < ice.bursts.size(); ++i)
    {
        const auto& hit = ice.bursts[i];
        const float gain = std::clamp(hit.speed/280,.23f,1.f);
        if(hit.out) effects.playEffect("out",gain*.72f);
        else if(hit.speed < 145) effects.playEffect("tap",gain);
        else effects.playVariant("hit",gain);
    }
    if(moving) soundMotion(dt);
    // Pickup may arrive while a shot is still moving. Always let it settle
    // and leave the scoring rocks visible before starting another end.
    if(phase == Phase::Result && collected && age >= (endComplete || contest || outcome==Outcome::Foul ? 2.2f : .55f))
        nextDelivery();
}

void Match::action(GameOverAction selection)
{
    if(selection == GameOverAction::Restart) restartCurrentGame();
    else if(selection == GameOverAction::MainMenu) loadGame(std::make_shared<MainMenu>());
}

void Match::onKeyDown(uint32_t key)
{
    if(key == SDLK_R)
    {
        if(!replayHeld) toggleReplay();
        replayHeld = true;
        return;
    }
    if(replaying) return;
    if(phase == Phase::SetupError) action(GameOverAction::MainMenu);
    else if(phase == Phase::Finished) action(handleGameOverKey(key, menu));
    else if(key == SDLK_SPACE) space = true;
}

void Match::onKeyUp(uint32_t key)
{
    if(key == SDLK_R) replayHeld = false;
    if(key == SDLK_SPACE) space = false;
}

void Match::onGamepadButton(uint8_t button, bool down)
{
    if(button == SDL_GAMEPAD_BUTTON_SOUTH && !down) pad = false;
    if(!down) return;
    if(button == SDL_GAMEPAD_BUTTON_NORTH) { toggleReplay(); return; }
    if(replaying) return;
    if(phase == Phase::SetupError) action(GameOverAction::MainMenu);
    else if(phase == Phase::Finished) action(handleGameOverGamepad(button, menu));
    else if(button == SDL_GAMEPAD_BUTTON_SOUTH) pad = true;
}
}
