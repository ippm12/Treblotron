#include "minigolf.hpp"
#include "x01.hpp"
#include "game_lib/game_registry.hpp"
#include "players/players.hpp"
#include <SDL3/SDL.h>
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
    expectClips(caddie, {"rolling"});
    game.updateBallMotion(.1f);
    expectClips(caddie, {});
    p.shotStart = {cup.x - 10 * rim, cup.y};
    b2Body_SetTransform(p.ballBody, game.m_world->pixelsToMeters(cup.x - 3 * rim, cup.y), b2Rot_identity);
    game.onBallSettled();
    expectClips(caddie, {"nice-shot"});
    game.processDart({0, .2f});
    b2Body_SetTransform(p.ballBody, game.m_world->pixelsToMeters(cup.x - rim, cup.y), b2Rot_identity);
    game.onBallSettled();
    expectClips(caddie, {"so-close"});
    game.processDart({0, .2f});
    p.shotStart = {cup.x - 8 * rim, cup.y};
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

    // A bank earns praise even on a short putt with effects disabled.
    start(3,3);
    game.spawnBall(0,{22,400});
    game.processDart({180,.45f});
    game.stepCoursePhysics(.08f);
    assert(game.m_trickyPutt);
    finish();
    expectClips(caller,{"nice-shot","bogey"});
    game.shutdown();

    options.teams = TeamMode::Scramble;
    MiniGolfGame scramble(CourseId::TestHole, options);
    assert(scramble.init(INVALID_FRAME_ID) == STATUS_OK);
    auto& voice = scramble.m_caddie;
    assert(voice.ready() && SDL_PauseAudioDevice(voice.m_device));
    scramble.beginNextTurn();
    scramble.processDart({0,.3f});
    scramble.m_players[0].shotStart = {0,0};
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
    testCaller();
    testCaddie();
    testHoleScores();
    testEffects();
    testConcurrentPlayback();
    for(const auto& desc : getRegisteredGames())
    {
        if(desc.name != "Mini Golf" && desc.name != "X01") continue;
        std::vector<size_t> choices;
        for(const auto& setting : desc.settings)
            choices.push_back(setting.name == "Announcer" || setting.name == "Sound effects" ? 1 : setting.defaultIndex);
        auto silent = desc.createGame(choices);
        assert(silent && silent->init(INVALID_FRAME_ID) == STATUS_OK);
        assert(!SDL_WasInit(SDL_INIT_AUDIO));
        silent->shutdown();
    }
    shutdownPlayersModule();
    shutdownFrameModule();
    std::cout << "PASS announcer clips, visit timing, checkout rules, golf reactions and sound effects\n";
}
