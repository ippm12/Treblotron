#include "minigolf.hpp"
#include "x01.hpp"
#include "cricket.hpp"
#include "dartfleet.hpp"
#include "games/main_menu.hpp"
#include "game_lib/game_registry.hpp"
#include "players/players.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <cassert>
#include <iostream>

// Pause the dummy device to check what was actually queued before pickup.
static void expectClips(SoundPlayer& player, std::initializer_list<const char*> names)
{
    int bytes = 0;
    for(auto name : names) bytes += static_cast<int>(player.m_clips.at(name).size());
    assert(SDL_GetAudioStreamQueued(player.m_streams.front()) == bytes);
    assert(SDL_ClearAudioStream(player.m_streams.front()));
}

static void expectEffect(SoundPlayer& sound, const char* name, size_t stream = 0, float delay = 0)
{
    auto* queue = sound.m_streams.at(stream);
    int bytes = static_cast<int>(sound.m_clips.at(name).size());
    int queued = SDL_GetAudioStreamQueued(queue);
    assert(std::abs(queued - bytes - static_cast<int>(delay * 96000)) <= 2);
    assert(SDL_ClearAudioStream(queue));
}

static void testMixer()
{
    auto& ui = interfaceSounds();
    assert(ui.load("assets/audio/interface", 4, AudioGroup::Interface));
    assert(SDL_PauseAudioDevice(ui.m_device));
    setAudioLevel(AudioGroup::Interface, 6);
    MainMenu menu;
    menu.m_cards.push_back({CardType::Audio, 0});
    menu.openCard();
    expectClips(ui, {"select"});
    assert(menu.m_settingChoices.size() == 4 && menu.m_settingChoices[3] == 6);
    menu.m_settingsCursor = 3;
    menu.onGamepadButton(SDL_GAMEPAD_BUTTON_DPAD_LEFT, true);
    assert(SDL_GetAudioStreamGain(ui.m_streams[0]) == 0.5f);
    expectClips(ui, {"move-a"});
    loadAudioSettings();
    assert(audioLevel(AudioGroup::Interface) == 5);
    menu.onKeyDown(SDLK_RIGHT);
    expectClips(ui, {"move-b"});
    setAudioLevel(AudioGroup::Interface, 0);
    assert(!ui.playEffect("invalid"));
    expectClips(ui, {});
    setAudioLevel(AudioGroup::Interface, 6);
    menu.onKeyDown(SDLK_ESCAPE);
    expectClips(ui, {"back"});
    ui.close();
}

static void testCrowd()
{
    X01Game game;
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    auto& crowd = game.m_crowd;
    auto& caller = game.m_caller;
    assert(SDL_PauseAudioDevice(crowd.m_device));
    assert(SDL_PauseAudioDevice(caller.m_device));
    auto visit = [&](int points, int remaining, const char* clip, int previousDarts = 12) {
        game.m_waitingForCollect = false;
        game.m_turnStartScore = points + remaining;
        game.m_playerScores[0] = remaining;
        game.m_legDarts[0] = previousDarts;
        game.m_throwsRemaining = 0;
        game.finishVisit();
        assert(caller.queuedSeconds() > 0);
        if(clip) expectEffect(crowd, clip, 0, caller.queuedSeconds());
        else expectClips(crowd, {});
        assert(SDL_ClearAudioStream(caller.m_streams.front()));
    };
    visit(99, 302, nullptr);
    visit(100, 301, "hundred-a");
    visit(139, 262, "hundred-b");
    visit(140, 261, "big-a");
    visit(180, 221, "maximum-a");
    visit(40, 0, "leg");
    game.m_playerLegs[0] = 1;
    visit(40, 0, "match");
    visit(100, 0, "checkout");
    visit(170, 0, "fish");
    visit(141, 0, "nine", 6);
    game.m_waitingForCollect = false;
    game.m_throwsRemaining = 3;
    game.m_turnStartScore = game.m_playerScores[0] = 40;
    game.onMissedThrow();
    expectClips(crowd, {"gasp-a"});
    game.onMissedThrow();
    expectClips(crowd, {});
    game.onDartPositionCalculated(-90, .60f);
    game.update(0);
    expectEffect(crowd, "bust-a", 0, caller.queuedSeconds());
    game.shutdown();
}

static void testCricket()
{
    CricketGame game;
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    auto& fx = game.m_effects;
    auto& voice = game.m_commentator;
    assert(SDL_PauseAudioDevice(fx.m_device));
    assert(SDL_PauseAudioDevice(voice.m_device));
    assert(SDL_PauseAudioDevice(game.m_crowd.m_device));
    auto hit = [&](float radius) {
        game.onDartPositionCalculated(-90, radius);
        game.update(0);
    };
    hit(.8f);
    expectClips(fx, {"slash-a"});
    hit(.8f);
    expectClips(fx, {"cross-a"});
    hit(.8f);
    expectClips(fx, {"close"});
    expectEffect(voice, "closed", 0, .35f);
    game.onDartsCollected();
    game.onMissedThrow();
    game.onDartsCollected();
    hit(.8f);
    expectClips(fx, {"points-a"});
    game.m_scoring = CricketScoring::CutThroat;
    hit(.6f);
    expectClips(fx, {"cut"});
    expectEffect(voice, "sting", 0, .32f);
    game.onDartsCollected();
    for(auto& mark : game.m_players[1].marks) mark = 3;
    game.m_players[1].marks[game.findTargetIndex(20)] = 0;
    game.m_scoring = CricketScoring::NoScore;
    hit(.6f);
    expectClips(fx, {"triple"});
    expectEffect(fx, "shut", 1, .32f);
    expectEffect(voice, "off", 0, .5f);
    expectClips(game.m_crowd, {});
    game.onDartsCollected();
    expectEffect(game.m_crowd, "victory", 0, voice.queuedSeconds());
    expectClips(voice, {"win"});
    game.shutdown();
}

static void testFleet()
{
    DartfleetGame game(false, FleetSize::Default, FleetSize::Default, VolleySize::Three);
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    auto& fx = game.m_effects;
    auto& radio = game.m_operator;
    assert(SDL_PauseAudioDevice(fx.m_device));
    assert(SDL_PauseAudioDevice(radio.m_device));
    for(int team = 0; team < 2; ++team)
    {
        game.onKeyDown(SDLK_RETURN); // Dismiss the privacy screen.
        for(int i = 0; i < 3; ++i)
        {
            game.onPlacementConfirmShip();
            expectClips(fx, {"place"});
        }
        game.onPlacementFinishTeam();
        expectClips(fx, {"ready"});
    }
    assert(game.m_phase == DartfleetPhase::FirstTeamReveal);
    game.m_phase = DartfleetPhase::PlayerTurn;
    game.m_attackingTeam = 0;
    game.m_throwsRemainingInVolley = 3;
    auto& ships = game.m_teams[1].ships;
    auto& ship = ships[0];
    game.polarToBoardPixels(1, 0, 0, ship.centerX, ship.centerY);
    ship.centerX -= ship.cells[0].localOffsetX;
    game.processDart({0, 0});
    expectClips(fx, {"cannon-a"});
    expectEffect(fx, "hit-a", 1, .20f);
    expectEffect(radio, "hit-a", 0, .55f);
    game.processDart({0, 0});
    expectClips(fx, {"cannon-b"});
    expectEffect(fx, "ricochet", 1, .20f);
    expectClips(radio, {});
    game.onMissedThrow();
    expectClips(fx, {"cannon-a"});
    expectEffect(fx, "miss-a", 1, .20f);
    expectEffect(radio, "miss-a", 0, .75f);
    game.onDartsCollected();
    expectEffect(fx, "turn", 0, .18f);
    game.processDart({90, .8f}); // A located water miss uses the other splash.
    expectClips(fx, {"cannon-b"});
    expectEffect(fx, "miss-b", 1, .20f);
    expectEffect(radio, "miss-b", 0, .75f);
    assert(game.m_teams[0].misses.size() == 1);
    game.m_attackingTeam = 0;
    for(auto& cell : ship.cells) cell.hit = true;
    ship.cells[0].hit = false;
    game.processDart({0, 0});
    expectClips(fx, {"cannon-a"});
    expectEffect(fx, "sink", 1, .20f);
    expectEffect(radio, "battleship", 0, .85f);
    assert(ship.sunk);
    ship.cells[0].hit = ship.sunk = false;
    ships[1].sunk = ships[2].sunk = true;
    game.processDart({0, 0});
    expectClips(fx, {"cannon-b"});
    expectEffect(fx, "victory", 1, .20f);
    expectEffect(radio, "victory", 0, 1.1f);
    assert(game.m_phase == DartfleetPhase::GameOver);

    // The two smaller ships share all four calls before the rotation repeats.
    const auto order = radio.m_variants.at("sunk").names;
    auto sorted = order;
    std::sort(sorted.begin(), sorted.end());
    assert((sorted == std::vector<std::string>{"sunk-a", "sunk-b", "sunk-c", "sunk-d"}));
    for(size_t i = 0; i <= order.size(); ++i)
    {
        game.m_lastSunkShipIdx = 1 + (i % 2);
        game.playShot(DartfleetGame::Shot::Sunk);
        expectEffect(radio, order[i % order.size()].c_str(), 0, .85f);
    }

    // The radio has four takes per hit or miss. Effects continue their two-take cycle.
    for(const char* clip : {"hit-b", "hit-c", "hit-d", "hit-a"})
    {
        game.playShot(DartfleetGame::Shot::Hit);
        expectEffect(radio, clip, 0, .55f);
    }
    for(const char* clip : {"miss-c", "miss-d", "miss-a"})
    {
        game.playShot(DartfleetGame::Shot::Miss);
        expectEffect(radio, clip, 0, .75f);
    }
    game.shutdown();
}

static void testCaller()
{
    X01Game game(X01Variant::V301);
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    auto& caller = game.m_caller;
    assert(caller.ready() && SDL_PauseAudioDevice(caller.m_device));
    assert(!caller.playSequence({"require", "absent"}));
    expectClips(caller, {});
    game.announceNumber(84, true);
    expectClips(caller, {"require-84"});
    game.announceNumber(60, true);
    expectClips(caller, {"require-60"});
    for(int score = 0; score <= 180; ++score)
    {
        game.announceNumber(score, false);
        assert(SDL_GetAudioStreamQueued(caller.m_streams.front()) > 0);
        assert(SDL_ClearAudioStream(caller.m_streams.front()));
    }
    assert(game.canCheckOut(170) && !game.canCheckOut(1));
    for(int score : {159, 162, 163, 165, 166, 168, 169, 171, 180})
        assert(!game.canCheckOut(score));
    game.m_outRule = X01InOutRule::Master;
    assert(game.canCheckOut(180) && !game.canCheckOut(1) && !game.canCheckOut(179));
    game.m_outRule = X01InOutRule::Any;
    assert(game.canCheckOut(1) && game.canCheckOut(180) && !game.canCheckOut(179));
    game.m_outRule = X01InOutRule::Double;

    game.m_playerScores[1] = 132;
    for(int i = 0; i < 2; ++i) game.onDartPositionCalculated(-90, .60f);
    game.update(0);
    expectClips(caller, {});
    game.onDartPositionCalculated(-90, .60f);
    game.update(0);
    assert(game.awaitingCollection());
    expectClips(caller, {"180"});
    game.update(0);
    expectClips(caller, {});
    game.onDartsCollected();
    expectClips(caller, {"require", "hundred-and", "30", "2"});
    game.onDartPositionCalculated(-90, .60f);
    game.update(0);
    game.onMissedThrow();
    game.onMissedThrow();
    expectClips(caller, {"60"});
    game.onDartsCollected();
    expectClips(caller, {"require", "121"});
    for(int i = 0; i < 3; ++i) game.onDartPositionCalculated(-90, .60f);
    game.update(0);
    expectClips(caller, {"bust"});
    game.onDartsCollected();
    expectClips(caller, {"require", "70", "2"});
    game.onDartPositionCalculated(-90, .60f);
    game.onDartPositionCalculated(getSectionPositionIndex(6)*18.f - 90.f, .98f);
    game.update(0);
    expectClips(caller, {"match"});
    game.shutdown();
    assert(!caller.play("180"));

    X01Game multi(X01Variant::V301, X01InOutRule::Double, X01InOutRule::Any, 2);
    assert(multi.init(INVALID_FRAME_ID) == STATUS_OK);
    auto& voice = multi.m_caller;
    assert(voice.ready() && SDL_PauseAudioDevice(voice.m_device));
    multi.m_playerScores[1] = 169;
    multi.onDartPositionCalculated(-90, .60f);
    multi.update(0);
    multi.onDartsCollected();
    expectClips(voice, {"60"}); // Partial visit, no checkout prompt for 169.
    for(int i = 0; i < 3; ++i) multi.onMissedThrow();
    expectClips(voice, {"0"});
    multi.m_playerScores[0] = 40;
    multi.onDartsCollected();
    expectClips(voice, {"require", "40"});
    multi.onDartPositionCalculated(-90, .98f);
    multi.update(0);
    expectClips(voice, {"leg"});
    multi.shutdown();
}

static void testCaddie()
{
    using namespace MiniGolf;
    GameOptions options;
    options.soundEffects = false;
    MiniGolfGame game(CourseId::TestHole, options);
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    assert(!game.m_effects.ready());
    auto& caddie = game.m_caddie;
    assert(caddie.ready() && SDL_PauseAudioDevice(caddie.m_device));
    expectClips(caddie, {});
    game.advanceToNextHole();
    expectClips(caddie, {"honors"});
    game.beginNextTurn();
    auto& p = game.m_players[0];
    const auto cup = game.cupPosition();
    const auto rim = game.m_course.holes[1].cupRadius + BALL_RADIUS_PX;
    game.processDart({0, .2f});
    game.updateBallMotion(3.1f);
    expectClips(caddie, {}); // Long putts stay quiet until the ball settles.
    game.updateBallMotion(.1f);
    expectClips(caddie, {});
    p.shotStart = {cup.x - 10 * rim, cup.y};
    game.m_puttDistancePx = 500;
    b2Body_SetTransform(p.ballBody, game.m_world->pixelsToMeters(cup.x - 3 * rim, cup.y), b2Rot_identity);
    game.onBallSettled();
    expectClips(caddie, {});
    game.processDart({0, .2f});
    assert(game.m_puttDistancePx == 0);
    b2Body_SetTransform(p.ballBody, game.m_world->pixelsToMeters(cup.x - rim, cup.y), b2Rot_identity);
    game.onBallSettled();
    expectClips(caddie, {"so-close"});
    game.processDart({0, .2f});
    game.m_puttDistancePx = 400;
    game.holeOutPlayer(0);
    game.onBallSettled();
    expectClips(caddie, {"nice-shot","par"});
    game.onDartsCollected();
    expectClips(caddie, {});
    game.onPauseAction(0);
    expectClips(caddie, {"yikes"});
    game.shutdown();
}

static void testHoleScores()
{
    using namespace MiniGolf;
    GameOptions options;
    options.soundEffects = false;
    MiniGolfGame game(CourseId::TestHole, options);
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    auto& caller = game.m_caddie;
    assert(caller.ready() && SDL_PauseAudioDevice(caller.m_device));
    auto& hole = game.m_course.holes[0];
    auto& player = game.m_players[0];
    auto start = [&](int par, int previous) {
        game.teardownCurrentHole();
        hole = CourseHole{};
        hole.areaBottomRight = {1000,800};
        hole.startPos = {200,400};
        hole.cupPos = {260,400};
        hole.cupRadius = 30;
        hole.par = par;
        player.strokes[0] = previous;
        game.buildCurrentHole();
        game.beginNextTurn();
    };
    auto finish = [&] {
        b2Body_SetTransform(player.ballBody,game.m_world->pixelsToMeters(260,400),b2Rot_identity);
        game.updateCupInteraction(.01f);
        assert(player.holedOut[0]);
        game.onBallSettled();
    };
    auto check = [&](int par, int strokes, const char* score) {
        start(par,strokes-1);
        game.processDart({0,.1f});
        finish();
        expectClips(caller,{score});
        game.onDartsCollected();
        expectClips(caller,{});
    };
    check(3,1,"hole-in-one");
    check(5,2,"albatross");
    check(4,2,"eagle");
    check(3,2,"birdie");
    check(3,3,"par");
    check(3,4,"bogey");
    check(3,5,"double-bogey");
    check(3,6,"triple-bogey");
    check(3,7,"yikes");
    check(3,8,"yikes");
    start(3,7);
    game.onMissedThrow();
    expectClips(caller,{"yikes"});
    game.onDartsCollected();
    expectClips(caller,{});

    // A short bank still gets just the score, even when it beats par.
    start(3,1);
    game.spawnBall(0,{22,400});
    game.processDart({180,.45f});
    game.stepCoursePhysics(.08f);
    assert(game.m_puttDistancePx > 6 && game.m_puttDistancePx < 400);
    finish();
    expectClips(caller,{"birdie"});

    start(3,2);
    game.processDart({0,.1f});
    game.m_puttDistancePx = 399;
    finish();
    expectClips(caller,{"par"});

    // A 500 px teleport adds no distance to a tap-in.
    start(3,2);
    hole.portals = {{{200,400}},{{700,400}}};
    hole.cupPos = {760,400};
    game.processDart({0,.3f});
    setBodyVelocityPx(*game.m_world,player.ballBody,160,0);
    for(int i=0; i<15 && !player.holedOut[0]; ++i) game.stepCoursePhysics(.1f);
    assert(player.holedOut[0] && game.m_puttDistancePx < 60);
    game.onBallSettled();
    expectClips(caller,{"par"});

    // Roll into the cup with effects disabled. The hole's own par decides praise.
    auto longPutt = [&](int par) {
        start(par,3);
        hole.cupPos = {650,400};
        game.processDart({0,.5f});
        setBodyVelocityPx(*game.m_world,player.ballBody,410,0);
        for(int i=0; i<30 && !player.holedOut[0]; ++i) game.stepCoursePhysics(.1f);
        assert(player.holedOut[0] && game.m_puttDistancePx >= 400);
        game.onBallSettled();
    };
    longPutt(3);
    expectClips(caller,{"bogey"});
    longPutt(5);
    expectClips(caller,{"nice-shot","birdie"});
    game.shutdown();

    options.teams = TeamMode::Scramble;
    MiniGolfGame scramble(CourseId::TestHole, options);
    assert(scramble.init(INVALID_FRAME_ID) == STATUS_OK);
    auto& voice = scramble.m_caddie;
    assert(voice.ready() && SDL_PauseAudioDevice(voice.m_device));
    scramble.beginNextTurn();
    scramble.processDart({0,.3f});
    scramble.m_puttDistancePx = 500;
    scramble.holeOutPlayer(0);
    scramble.onBallSettled();
    scramble.onDartsCollected();
    expectClips(voice,{});
    scramble.chooseScramble(0);
    expectClips(voice,{"nice-shot","hole-in-one"});
    scramble.shutdown();
}

static void testEffects()
{
    using namespace MiniGolf;
    GameOptions options;
    options.announcer = false;
    MiniGolfGame game(CourseId::TestHole, options);
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    assert(!game.m_caddie.ready());
    auto& effects = game.m_effects;
    assert(effects.ready() && SDL_PauseAudioDevice(effects.m_device));
    auto expect = [&](std::initializer_list<const char*> names) {
        // Clips have distinct lengths. Simultaneous events should be on
        // separate streams, and unused streams should be empty.
        size_t i = 0;
        for(auto* stream : effects.m_streams) {
            const int queued = SDL_GetAudioStreamQueued(stream);
            if(!queued) continue;
            assert(i < names.size());
            const auto* name = names.begin()[i++];
            assert(queued == static_cast<int>(effects.m_clips.at(name).size()));
            assert(SDL_ClearAudioStream(stream));
        }
        assert(i == names.size());
    };
    CourseHole hole;
    hole.areaBottomRight = {1000,800};
    hole.startPos = {200,400};
    hole.cupPos = {800,400};
    auto& player = game.m_players[0];
    auto start = [&](float speed = 0.f) {
        game.teardownCurrentHole();
        game.m_course.holes[0] = hole;
        player.strokes[0] = 0;
        game.buildCurrentHole();
        game.beginNextTurn();
        setBodyVelocityPx(*game.m_world,player.ballBody,speed,0);
    };

    start();
    game.processDart({0,.5f});
    expect({"putt"});
    hole.startPos.x = 24;
    start(-300);
    game.stepCoursePhysics(.1f);
    expect({"rail"});
    game.stepCoursePhysics(.1f);
    expect({});
    hole.startPos.x = BALL_RADIUS_PX;
    start(-5);
    game.stepCoursePhysics(.1f);
    expect({}); // No chatter from a resting contact.
    hole.startPos.x = 200;
    hole.walls = {{235,400,10,150}};
    for(int rail : {-1,0}) {
        hole.walls[0].rail = rail;
        if(rail == 0) {
            Rail track;
            track.stops = {{{0,0}},{{0,100}}};
            hole.rails = {track};
        }
        start(300);
        game.stepCoursePhysics(.1f);
        expect({rail < 0 ? "wall" : "moving-wall"});
    }
    hole.walls.clear();
    start(300);
    game.spawnBall(1,{245,400});
    game.stepCoursePhysics(.1f);
    expect({"ball"});
    hole.bumpers = {{{270,400}}};
    start(300);
    game.stepCoursePhysics(.1f);
    expect({"bumper"});
    hole.bumpers.clear();
    hole.portals = {{{200,400}},{{550,400}}};
    start();
    game.stepCoursePhysics(.1f);
    expect({"portal"});
    game.stepCoursePhysics(.1f);
    expect({});
    hole.portals.clear();
    hole.lasers = {{{200,400}}};
    start();
    game.stepCoursePhysics(.1f);
    expect({"laser"});
    hole.lasers.clear();
    start();
    game.penalizeHazard(0,hole.startPos,Hazard::Crush);
    game.penalizeHazard(0,hole.startPos,Hazard::Crush);
    expect({"crush"});

    auto surface = [&](SurfaceKind kind, float speed, const char* clip) {
        hole.surfaces = {{{310,400},{200,100},kind}};
        start(speed);
        game.stepCoursePhysics(.1f);
        expect({clip});
        game.stepCoursePhysics(.1f);
        expect({});
    };
    surface(SurfaceKind::Sand,300,"sand");
    surface(SurfaceKind::Ice,300,"ice");
    surface(SurfaceKind::Rough,200,"rough");
    surface(SurfaceKind::Rough,600,"rough-thick");
    surface(SurfaceKind::Water,300,"water");
    hole.surfaces.clear();

    for(int variant = 0; variant < 2; ++variant) {
        auto sink = [&](float speed, float offset) {
            hole.startPos = {795,400+offset};
            start(speed);
            player.strokes[0] = STROKE_CAP;
            game.updateCupInteraction(.01f);
            assert(player.holedOut[0]);
            game.onBallSettled();
        };
        sink(300,0);
        sink(300,10);
        sink(50,0);
        if(variant) expect({"direct-b","lip-b","slow-b"});
        else expect({"direct-a","lip-a","slow-a"});
    }
    hole.startPos = {200,400};
    start();
    player.strokes[0] = STROKE_CAP-1;
    game.onMissedThrow();
    expect({"limit"});
    game.onDartsCollected();
    game.onPauseAction(0);
    expect({});
    game.shutdown();
    assert(!effects.playEffect("water"));
}

static void testConcurrentPlayback()
{
    using namespace MiniGolf;
    MiniGolfGame game(CourseId::TestHole);
    assert(game.init(INVALID_FRAME_ID) == STATUS_OK);
    auto& voice = game.m_caddie;
    auto& effects = game.m_effects;
    assert(voice.ready() && effects.ready());
    assert(SDL_PauseAudioDevice(voice.m_device));
    assert(voice.play("nice-shot"));
    assert(effects.playEffect("ball"));
    // The dummy device drains an effect even with the voice queue paused.
    const auto deadline = SDL_GetTicks() + 2000;
    while(SDL_GetAudioStreamQueued(effects.m_streams.front()) > 0 && SDL_GetTicks() < deadline)
        SDL_Delay(10);
    expectClips(effects, {});
    expectClips(voice, {"nice-shot"});
    game.shutdown();
}

int main()
{
    assert(SDL_SetHint(SDL_HINT_AUDIO_DRIVER, "dummy"));
    assert(initializeFrameModule() == STATUS_OK);
    assert(initializePlayersModule() == STATUS_OK);
    for(const char* name : {"One", "Two"}) assert(createPlayer(name) != INVALID_PLAYER_ID);
    testMixer();
    testCrowd();
    testCricket();
    testFleet();
    testCaller();
    testCaddie();
    testHoleScores();
    testEffects();
    testConcurrentPlayback();
    for(const auto& desc : getRegisteredGames())
    {
        if(desc.name != "Mini Golf" && desc.name != "X01" && desc.name != "Dartfleet" && desc.name != "Cricket") continue;
        std::vector<size_t> choices;
        for(const auto& setting : desc.settings)
            choices.push_back(setting.name == "Announcer" || setting.name == "Crowd" || setting.name == "Sound effects" ? 1 : setting.defaultIndex);
        auto silent = desc.createGame(choices);
        assert(silent && silent->init(INVALID_FRAME_ID) == STATUS_OK);
        assert(!SDL_WasInit(SDL_INIT_AUDIO));
        silent->shutdown();
    }
    shutdownPlayersModule();
    shutdownFrameModule();
    std::cout << "PASS mixer, X01 caller and crowd, Cricket, Dartfleet and Mini Golf audio\n";
}
