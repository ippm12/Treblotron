/**
 * minigolf.cpp
 */

#include "minigolf.hpp"
#include "course_themes.hpp"
#include "render_golf_ball.hpp"
#include "dart/dart_board_geometry.hpp"

#include "game_lib/game_helpers.hpp"
#include "game_lib/ui.hpp"
#include "game_lib/game_manager.hpp"
#include "games/main_menu.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/components/render_text.hpp"
#include "frame/render_queue.hpp"
#include "frame/frame.hpp"
#include "players/players.hpp"

#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_stdinc.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>


namespace MiniGolf
{

// ============================================================================
// Tuning constants
// ============================================================================

namespace {

// Layout lives in course_defs.hpp — COURSE_VIEW_* is shared with the course
// authoring side so a hole and the window it is drawn into cannot drift apart.

// Z-ordering inside the course view
constexpr uint32_t Z_FELT      = CourseLayer::Felt;
constexpr uint32_t Z_HASH      = CourseLayer::Guide;
constexpr uint32_t Z_WALL      = CourseLayer::Wall;
constexpr uint32_t Z_CUP       = CourseLayer::Cup;
constexpr uint32_t Z_TRAIL     = CourseLayer::Trail;
constexpr uint32_t Z_BALL      = CourseLayer::Ball;
constexpr uint32_t Z_AIM_ARROW = CourseLayer::Aim;
constexpr uint32_t Z_BANNER    = 200;
constexpr float MISHIT_SECONDS = 0.85f;
constexpr float NICE_SHOT_MIN_DISTANCE_PX = 400.0f;

// Visual styling
const Color CUP_COLOR         = {  10,  10,  10 };
const Color CUP_RIM_COLOR     = { 230, 220, 180 };
const Color HASH_COLOR        = { 220, 220, 220 };
const Color HASH_FAINT_COLOR  = { 110, 130, 110 };
const Color ARROW_COLOR       = { 255, 240, 100 };
const Color BANNER_BG_COLOR   = Palette::BG_PANEL;
const Color BANNER_TEXT_COLOR = Palette::TEXT;

// Rolling resistance of the felt, and the only thing that slows a rolling ball.
// The PhysicsMaterial friction values below are NOT it: the felt is drawn, not
// simulated — there is no floor body — so in this zero-gravity top-down world
// the ball touches nothing as it rolls and surface friction only ever applies
// to a wall scrape.
//
// This is a constant deceleration, applied by applyRollingFriction(), rather
// than Box2D's linearDamping. Damping is exponential: the ball approaches rest
// asymptotically and never actually arrives, so it spends seconds crawling and
// reads as being on ice. Real rolling friction is near-constant and brings the
// ball to a definite stop, which is both more accurate and much crisper — a
// full-power putt now settles in 3.3 s rather than 7.6 s.
//
// Roll distance is speed^2 / (2 * decel), so 750 px/s at 225 px/s^2 covers
// ~1520 px of the 1280 x 800 play area and puts the cup at a dart radius of
// about 0.60 (with STROKE_POWER_CURVE below holding that radius steady).
constexpr float BALL_ROLL_DECEL_PXPS2 = 185.0f;

// Stroke power → impulse mapping. normalizedRadius in [0, 1].
//   impulse_pxps = MIN + (MAX - MIN) * pow(r, CURVE)
//
// MIN is a floor under *every* putt, not a starting point — the curve only ever
// adds to it — so it directly sets the shortest shot the game can produce. Its
// only real job is to stay clear of SETTLE_SPEED_PXPS (8): launch at or below
// that and the ball counts as stopped the moment it leaves, settles after the
// hold, and has moved under 3 px, which reads as a broken stroke rather than a
// gentle one. 20 px/s is 2.5x clear of it and taps the ball about 27 px.
// It was 250, which put a 556 px floor under every putt — 93% of the way to a
// cup 600 px away, so no dart anywhere on the board could leave a short one.
//
// Under constant-deceleration friction roll goes as speed^2, so the floor is
// set by the shortest putt worth having rather than by SETTLE_SPEED_PXPS: at
// 20 px/s the ball would travel under a pixel. 125 px/s taps it about 35 px.
//
// CURVE compensates for that same squaring, and is re-solved whenever the
// deceleration changes so a full-length putt keeps needing the same dart
// radius. At 185 px/s^2, 1.15 puts the cup at r ~ 0.60 with ~15% of the board
// on putts under 300 px. (Leaving it at 0.9 would drag the cup in to r ~ 0.52.)
constexpr float STROKE_MIN_SPEED_PXPS  = 125.0f;
constexpr float STROKE_MAX_SPEED_PXPS  = 750.0f;
constexpr float STROKE_POWER_CURVE     = 1.15f;
constexpr float OUTSIDE_DOUBLE_CONE_DEG = 90.f;

const char* scoreClip(int strokes, int par)
{
    if(strokes == 1) return "hole-in-one";
    switch(strokes - par)
    {
        case -2: return "eagle";
        case -1: return "birdie";
        case  0: return "par";
        case  1: return "bogey";
        case  2: return "double-bogey";
        case  3: return "triple-bogey";
        default: return strokes < par ? "albatross" : "yikes";
    }
}

// Shared by actual strokes and the distance reference in the aim compass.
float strokeSpeed(float normalizedRadius)
{
    const float r = std::clamp(normalizedRadius, 0.0f, 1.0f);
    return STROKE_MIN_SPEED_PXPS
         + (STROKE_MAX_SPEED_PXPS - STROKE_MIN_SPEED_PXPS)
         * std::pow(r, STROKE_POWER_CURVE);
}


// Settle detection
constexpr float SETTLE_SPEED_PXPS = 8.0f;   // below this, ball is "stopped"
constexpr float SETTLE_HOLD_SECS  = 0.35f;  // must be slow this long

// Banner timings
constexpr float HOLE_INTRO_SECS       = 1.6f;
constexpr float HOLE_TRANSITION_SECS  = 1.6f;

// Each player gets up to 3 throws per turn before the next player goes
// (capped lower if the stroke cap would be exceeded).
constexpr uint8_t MAX_THROWS_PER_TURN = 3;

// Aim arrow
constexpr float AIM_ARROW_FADE_SECS = 0.5f;

// Ball trail. Records where each ball has been since the stroke was struck,
// which is what makes the curl around the cup readable — the path bends over
// a few dozen pixels and is hard to see in motion otherwise.
//
// 90 samples at 25 ms covers ~2.2 s, comfortably longer than the ~4 s a
// full-power putt takes to stop, so the tail thins out rather than vanishing
// mid-roll.
constexpr size_t TRAIL_MAX_POINTS   = 90;
constexpr float  TRAIL_SAMPLE_SECS  = 0.025f;

// How far each end of the trail is mixed from the felt toward the ball colour.
// The head stops well short of 1.0 on purpose: at full strength it is the same
// colour as the ball it is attached to and the two read as one blob, which
// costs exactly the separation the trail exists to give.
constexpr float  TRAIL_FADE_TAIL    = 0.20f;
constexpr float  TRAIL_FADE_HEAD    = 0.70f;

/** Blend two colours; t = 0 gives a, t = 1 gives b. Color carries no alpha, so
 *  fading means mixing toward the colour of the surface behind the mark. */
Color lerpColor(Color a, Color b, float t)
{
    t = std::clamp(t, 0.0f, 1.0f);
    auto mix = [t](uint8_t x, uint8_t y) {
        return static_cast<uint8_t>(
            static_cast<float>(x) + (static_cast<float>(y) - static_cast<float>(x)) * t + 0.5f);
    };
    return { mix(a.r, b.r), mix(a.g, b.g), mix(a.b, b.b) };
}

// Pixels per metre — keep balls/walls in a sensible Box2D scale.
constexpr float WORLD_PIXELS_PER_METER = 100.0f;

// Slowest approach to a wall that still bounces, measured along the contact
// normal. Box2D's default threshold is 1 m/s — 100 px/s at the scale above —
// which is inside our normal range of play (strokes are 250..1500 px/s), so
// any shallow-angle hit lost its bounce and skated along the wall instead.
// Kept well above zero so a ball dribbling to a halt against a wall settles
// instead of buzzing; SETTLE_SPEED_PXPS (8) is the speed we call "stopped".
constexpr float WALL_BOUNCE_MIN_SPEED_PXPS = 20.0f;

// Cup capture. The cup is not a trigger volume — a ball drops only if it is
// both centred enough over the mouth and slow enough when it gets there, so a
// quick putt can run across the hole instead of vanishing the moment it
// grazes it.
//
// How centred it has to be scales with pace: at rest anywhere over the mouth
// drops, at CUP_CAPTURE_MAX_SPEED_PXPS it must be nearly dead centre, and past
// that speed it always runs over the top. FALLOFF is the fraction of the cup
// radius taken away at the speed limit.
constexpr float CUP_CAPTURE_MAX_SPEED_PXPS = 700.0f;
constexpr float CUP_CAPTURE_RADIUS_FALLOFF = 0.8f;

// A rejected ball dips into the cup and clips the far lip. Moderate-fast
// approaches lose most of their radial speed climbing out; very fast shots
// stay high enough to skim across. Keep forward motion rather than reflecting
// it as though the cup were a vertical bumper.
constexpr float CUP_SKIM_SPEED_PXPS  = 1200.0f;
constexpr float CUP_LIP_RADIUS_FRAC  = 0.62f;
constexpr float CUP_WALL_MIN_DIP     = 0.20f;
// Briefly suppress capture/pull after a lip strike so the outgoing ball can
// clear the rim instead of being immediately reeled back in.
constexpr float CUP_REJECT_SECS      = 0.28f;
constexpr float CUP_BACK_LIP_NORMAL_KEEP = 0.22f;
constexpr float CUP_RIM_TANGENT_KEEP = 0.55f;
// While riding the bowl the ball is pulled toward the middle and scrubbed by
// the rim. Both scale with how deep it has fallen.
constexpr float CUP_LIP_PULL_PXPS2 = 2400.0f;   // accel toward cup centre
constexpr float CUP_LIP_DRAG       = 2.0f;      // velocity bleed, 1/s

// Hash compass — twenty 18° wedges around the active ball. Ticks sit at
// segment boundaries; labels at segment centres show the standard
// dartboard section number so the player knows what they're aiming at.
constexpr int   HASH_TICK_COUNT         = 20;
constexpr float HASH_INNER_RADIUS_PX    = 80.0f;

constexpr float HASH_THICKNESS_PX       = 4.0f;
constexpr float HASH_LABEL_RADIUS_PX    = 320.0f;
// Rasterize at the displayed size rather than magnifying a smaller texture.
constexpr float HASH_LABEL_FONT_SIZE = 42.0f;

// Standard dartboard section numbering, clockwise from the top (the 20).
// Index i sits at angle (-90° + i*18°) in screen-space polar coordinates
// (matching the codebase convention where +sin(angle) points down).
constexpr std::array<uint8_t, 20> DARTBOARD_LAYOUT = {{
    20, 1, 18, 4, 13, 6, 10, 15, 2, 17,
     3, 19, 7, 16, 8, 11, 14,  9, 12,  5
}};

}  // anonymous


// ============================================================================
// Construction & lifecycle
// ============================================================================

MiniGolfGame::MiniGolfGame(CourseId courseId, GameOptions options)
    : Game("Mini Golf"),
      m_options(options),
      m_courseId(courseId)
{
}


Status MiniGolfGame::init(FrameID frameId)
{
    m_frameId = frameId;

    m_fontId      = loadFont("assets/fonts/Roboto-Regular.ttf", 28.0f);
    m_largeFontId = loadFont("assets/fonts/Roboto-Regular.ttf", 64.0f);

    m_compassFontId = loadFont("assets/fonts/Roboto-Regular.ttf", HASH_LABEL_FONT_SIZE);

    if(m_options.holeCount!=3 && m_options.holeCount!=6 && m_options.holeCount!=9) m_options.holeCount=9;
    m_options.startHole=m_options.holeCount==9 ? 0 : (m_options.startHole/3%3)*3;
    m_course = selectedCourse(m_courseId,m_options);
    if(m_options.announcer) m_caddie.load("assets/games/minigolf/audio/kiwi-caddie");
    if(m_options.soundEffects) m_effects.load("assets/games/minigolf/audio/effects", 8, AudioGroup::Effects);

    m_world = std::make_unique<PhysicsWorld>();
    m_world->setPixelsPerMeter(WORLD_PIXELS_PER_METER);
    // Must follow setPixelsPerMeter — the threshold is given in pixels.
    m_world->setRestitutionThresholdPx(WALL_BOUNCE_MIN_SPEED_PXPS);
    b2World_SetHitEventThreshold(m_world->id(),m_world->pixelsToMeters(WALL_BOUNCE_MIN_SPEED_PXPS));

    m_camera.setViewport(COURSE_VIEW_X, COURSE_VIEW_Y, COURSE_VIEW_W, COURSE_VIEW_H);

    // Build per-player state
    const uint8_t playerCount = std::min<uint8_t>(getPlayerCount(), MAX_PLAYERS);
    m_players.clear();
    configureTeams(playerCount);
    m_players.resize(m_teams.empty() ? playerCount : m_teams.size());
    for(uint8_t i = 0; i < m_players.size(); ++i)
    {
        m_players[i].ballColor = BALL_COLORS[i];
    }

    m_currentHole           = 0;
    m_scorecardOpen         = false;
    m_scorecardPressedAt.reset();
    m_phase                 = Phase::HoleIntro;
    m_phaseTimer            = 0.0f;
    m_settleTimer           = 0.0f;
    m_lastShotHoled         = false;
    m_aimArrowTimer         = 0.0f;
    m_mishitTimer           = 0.0f;
    m_waitingForCollect     = false;
    m_throwsRemainingInTurn = 0;

    buildCurrentHole();
    // First player of the first hole — give them their throws once the
    // intro banner ends. We seed it now so the bar shows the right count
    // during the banner.
    m_throwsRemainingInTurn = throwsAvailableForPlayer(m_currentPlayer);

    return STATUS_OK;
}


void MiniGolfGame::shutdown()
{
    m_caddie.close();
    m_effects.close();
    teardownCurrentHole();
    m_world.reset();

    if(m_compassFontId != INVALID_FONT_ID) { unloadFont(m_compassFontId); m_compassFontId = INVALID_FONT_ID; }
    if(m_largeFontId != INVALID_FONT_ID) { unloadFont(m_largeFontId); m_largeFontId = INVALID_FONT_ID; }
    if(m_fontId      != INVALID_FONT_ID) { unloadFont(m_fontId);      m_fontId      = INVALID_FONT_ID; }
}


GameBarInfo MiniGolfGame::getBarInfo() const
{
    const bool gameOver = (m_phase == Phase::GameOver);
    if(gameOver)
    {
        return makeBarInfo(true, false, 0, 0, "");
    }

    if(m_phase==Phase::ScrambleChoice) {
        auto info=makeBarInfo(false,false,activeMember(),0,"Choose a scramble result");
        info.state=GameState::Blank;
        return info;
    }
    if((m_phase == Phase::Aiming || m_phase == Phase::BallInMotion
        || m_phase == Phase::HoleIntro)
       && !m_waitingForCollect)
    {
        std::string status = "Hole " + std::to_string((m_options.startHole+m_currentHole)%9+1)
                           + " (" + std::to_string(m_currentHole+1)+"/"+std::to_string(m_options.holeCount)+")"
                           + "  Par " + std::to_string(m_course.holes[m_currentHole].par);
        if(m_phase==Phase::BallInMotion && m_collectedThisTurn)
        {
            const auto& p=m_players[m_currentPlayer];
            if(p.pendingReturn || p.hazardTimer>0) status="Ball returning";
            else status=m_settleTimer>0 ? "Ball settling" : "Ball moving";
        }
        auto info=makeBarInfo(false, false, activeMember(),
                              m_throwsRemainingInTurn, status);
        if(!m_teams.empty()) info.playerName=competitorName(m_currentPlayer)+" / "+getPlayerName(getPlayerByIndex(activeMember()));
        return info;
    }

    // The shot is resolved. Only the pickup is outstanding.
    if(m_waitingForCollect)
    {
        return makeBarInfo(false, true, m_currentPlayer, 0, "");
    }

    return makeBarInfo(false, false, m_currentPlayer, 0, "");
}


uint8_t MiniGolfGame::getMaxPlayers() const
{
    return MAX_PLAYERS;
}


// ============================================================================
// Hole build / teardown
// ============================================================================

void MiniGolfGame::buildCurrentHole()
{
    const CourseHole& h = m_course.holes[m_currentHole];

    m_courseTime = 0;
    m_nextImpact.clear();

    // ---- Camera bounds ----
    m_camera.setWorldBounds(h.areaTopLeft.x, h.areaTopLeft.y,
                            h.areaBottomRight.x, h.areaBottomRight.y);
    m_camera.setCenter(0.5f * (h.areaTopLeft.x + h.areaBottomRight.x),
                       0.5f * (h.areaTopLeft.y + h.areaBottomRight.y));

    // ---- Boundary walls (auto-built from area rect) ----
    const float minX = h.areaTopLeft.x;
    const float minY = h.areaTopLeft.y;
    const float maxX = h.areaBottomRight.x;
    const float maxY = h.areaBottomRight.y;
    const float wallThick = COURSE_WALL_THICKNESS;

    auto addBoundary = [&](float cx, float cy, float w, float bh) {
        m_wallBodies.push_back(
            createStaticBox(*m_world, cx, cy, w, bh, nullptr,
                            { 1.0f, 0.4f, 0.5f }));
    };
    addBoundary(0.5f * (minX + maxX), minY - 0.5f * wallThick,
                (maxX - minX) + 2.0f * wallThick, wallThick);          // top
    addBoundary(0.5f * (minX + maxX), maxY + 0.5f * wallThick,
                (maxX - minX) + 2.0f * wallThick, wallThick);          // bottom
    addBoundary(minX - 0.5f * wallThick, 0.5f * (minY + maxY),
                wallThick, (maxY - minY));                              // left
    addBoundary(maxX + 0.5f * wallThick, 0.5f * (minY + maxY),
                wallThick, (maxY - minY));                              // right

    for(const auto& w : h.walls)
    {
        m_wallBodies.push_back(
            createStaticBox(*m_world, w.centerX, w.centerY,
                            w.width, w.height, nullptr,
                            { 1.0f, 0.4f, 0.5f }));
    }

    buildObstacles();

    // ---- Cup ----
    // No body: a sensor fires the instant the ball's circle grazes it, which
    // is what made every touch an instant hole-out, and it cannot express
    // "too fast to drop". updateCupInteraction() tests the geometry directly.

    m_cascadeParticipants=0;
    // ---- Player balls ----
    const uint8_t n = static_cast<uint8_t>(m_players.size());
    for(uint8_t i = 0; i < n; ++i)
    {
        const Vec2 tee=h.spawnPositions.empty() ? h.startPos : h.spawnPositions[i%h.spawnPositions.size()];
        const float spawnX=tee.x,spawnY=tee.y;
        m_players[i].ballBody=b2_nullBodyId;
        m_players[i].hasSpawned=false;
        m_players[i].pendingReturn=false;
        m_players[i].returnDelay=0;
        m_players[i].safeReturnRequired=false;
        m_players[i].destructionTimer=0;
        m_players[i].ballUserData.kind=PhysicsBodyKind::Ball;
        m_players[i].ballUserData.payload=reinterpret_cast<void*>(static_cast<uintptr_t>(i));
        m_players[i].finishedHole[m_currentHole] = false;
        m_players[i].holedOut[m_currentHole]     = false;
        m_players[i].scoreCalled                 = false;
        m_players[i].praiseFinish                = false;
        m_players[i].roll                        = {};
        m_players[i].shotStart                   = {spawnX,spawnY};
        m_players[i].hazardTimer                 = 0;
        m_players[i].hazardImmunity              = 0;
        m_players[i].respawnProtected            = false;
        m_players[i].blockedPortalPair           = -1;
        m_players[i].portalCooldown              = 0;
        m_players[i].bumperCooldown              = 0;
        m_players[i].crushTimer=0; m_players[i].crushWallA=m_players[i].crushWallB=-1;
        m_players[i].cupBounced                  = false;
        m_players[i].cupRejectTimer              = 0.0f;
        m_players[i].trail.clear();
    }

    for(auto& team:m_teams) {
        team.cursor=m_currentHole%team.members.size();
        team.attemptsTaken=0; team.attempts.clear(); team.attemptStarted=false;
    }
    if(m_currentHole == 0) m_holeStarter = 0;
    m_currentPlayer         = m_holeStarter;
    m_phase                 = Phase::HoleIntro;
    m_phaseTimer            = 0.0f;
    m_settleTimer           = 0.0f;
    m_lastShotHoled         = false;
    m_aimArrowTimer         = 0.0f;
    m_mishitTimer           = 0.0f;
    m_waitingForCollect     = false;
    m_throwsRemainingInTurn = throwsAvailableForPlayer(m_currentPlayer);
}


bool MiniGolfGame::ballPositionOccupied(Vec2 position,size_t except) const
{
    if(!m_options.ballCollisions) return false;
    for(size_t i=0;i<m_players.size();++i) {
        const auto& p=m_players[i];
        if(i==except || !b2Body_IsValid(p.ballBody) || !b2Body_IsEnabled(p.ballBody)) continue;
        Vec2 other; getBodyPositionPx(*m_world,p.ballBody,other.x,other.y);
        if(std::hypot(position.x-other.x,position.y-other.y)<2*BALL_RADIUS_PX) return true;
    }
    return false;
}

bool MiniGolfGame::findSafeReturn(size_t player,Vec2 origin,Vec2& result) const
{
    const auto& h=m_course.holes[m_currentHole];
    constexpr float r=BALL_RADIUS_PX+2;
    auto safe=[&](Vec2 q) {
        if(q.x<h.areaTopLeft.x+r || q.x>h.areaBottomRight.x-r ||
           q.y<h.areaTopLeft.y+r || q.y>h.areaBottomRight.y-r ||
           ballPositionOccupied(q,player)) return false;
        auto near=[&](Vec2 p,float radius) { return std::hypot(q.x-p.x,q.y-p.y)<radius; };
        if(near(h.startPos,2*r)) return false;
        for(auto tee:h.spawnPositions) if(near(tee,2*r)) return false;
        for(const auto& p:m_players) if(near(p.shotStart,2*r)) return false;
        if(near(cupPosition(),h.cupRadius+r)) return false;
        for(const auto& w:h.walls)
            if(insidePatch(q,obstaclePosition({w.centerX,w.centerY},w.rail),
                           {w.width+2*r,w.height+2*r},0,w.angleDegrees)) return false;
        for(const auto& patch:h.surfaces)
            if(patch.kind==SurfaceKind::Water &&
               insidePatch(q,patch.center,{patch.size.x+2*r,patch.size.y+2*r},0,patch.angleDegrees)) return false;
        for(const auto& laser:h.lasers)
            if(touchesLaser(q,laser,obstaclePosition(laser.center,laser.rail),r)) return false;
        for(const auto& bumper:h.bumpers)
            if(near(obstaclePosition(bumper.center,bumper.rail),bumper.radius+r)) return false;
        for(const auto& portal:h.portals)
            if(near(obstaclePosition(portal.center,portal.rail),h.cupRadius+r)) return false;
        return true;
    };
    float best=std::numeric_limits<float>::max();
    auto consider=[&](Vec2 q) {
        const float distance=(q.x-origin.x)*(q.x-origin.x)+(q.y-origin.y)*(q.y-origin.y);
        if(distance<best && safe(q)) { best=distance; result=q; }
    };
    // Bounded whole-course search, followed by pixel refinement near the
    // nearest valid grid sample. Rechecked on every delayed retry.
    for(float y=h.areaTopLeft.y+r;y<=h.areaBottomRight.y-r;y+=8)
        for(float x=h.areaTopLeft.x+r;x<=h.areaBottomRight.x-r;x+=8) consider({x,y});
    if(best==std::numeric_limits<float>::max()) return false;
    const Vec2 coarse=result;
    for(float y=coarse.y-8;y<=coarse.y+8;y+=1)
        for(float x=coarse.x-8;x<=coarse.x+8;x+=1) consider({x,y});
    return true;
}

void MiniGolfGame::spawnBall(size_t player,Vec2 position)
{
    auto& p=m_players[player];
    if(p.holedOut[m_currentHole]) return;
    m_cascadeParticipants |= static_cast<uint8_t>(1u<<player);
    bool cycle=false;
    for(size_t i=0;i<m_players.size();++i) {
        const auto& other=m_players[i];
        if(!m_options.ballCollisions || i==player || !b2Body_IsValid(other.ballBody) || !b2Body_IsEnabled(other.ballBody)) continue;
        Vec2 here; getBodyPositionPx(*m_world,other.ballBody,here.x,here.y);
        if(std::hypot(position.x-here.x,position.y-here.y)<2*BALL_RADIUS_PX &&
           (m_cascadeParticipants & (1u<<i))) cycle=true;
    }
    p.safeReturnRequired |= cycle;
    if(p.safeReturnRequired && !findSafeReturn(player,position,position)) {
        p.pendingReturn=true; p.returnDelay=0.4f;
        if(b2Body_IsValid(p.ballBody)) b2DestroyBody(p.ballBody);
        p.ballBody=b2_nullBodyId;
        return;
    }
    if(b2Body_IsValid(p.ballBody)) b2DestroyBody(p.ballBody);
    p.ballBody=b2_nullBodyId;
    for(size_t i=0;i<m_players.size();++i) {
        auto& other=m_players[i];
        if(!m_options.ballCollisions || i==player || !b2Body_IsValid(other.ballBody) || !b2Body_IsEnabled(other.ballBody)) continue;
        Vec2 here; getBodyPositionPx(*m_world,other.ballBody,here.x,here.y);
        if(std::hypot(position.x-here.x,position.y-here.y)>=2*BALL_RADIUS_PX) continue;
        b2DestroyBody(other.ballBody); other.ballBody=b2_nullBodyId;
        other.pendingReturn=true; other.returnDelay=0.4f;
        other.destructionTimer=0.4f; other.destructionPosition=here;
        m_cascadeParticipants |= static_cast<uint8_t>(1u<<i);
        other.trail.clear();
    }
    p.ballBody=createDynamicCircle(*m_world,position.x,position.y,
        BALL_RADIUS_PX,&p.ballUserData,{1.0f,0.3f,0.4f},0.0f);
    if(m_effects.ready()) b2Body_EnableHitEvents(p.ballBody,true);
    p.surface=surfaceResponse(m_course.holes[m_currentHole],position,m_courseTime).kind;
    p.cupEntrySpeed=-1;
    if(!m_options.ballCollisions) {
        b2ShapeId shapes[1];
        if(b2Body_GetShapes(p.ballBody,shapes,1)>0) {
            auto filter=b2Shape_GetFilter(shapes[0]);
            filter.groupIndex=-1; // Balls ignore one another; obstacle groups remain zero.
            b2Shape_SetFilter(shapes[0],filter);
        }
    }
    p.hasSpawned=true; p.pendingReturn=false; p.returnDelay=0; p.safeReturnRequired=false;
    p.roll={}; p.trail.clear(); p.cupBounced=false; p.cupRejectTimer=0;
    p.portalCooldown=0; p.blockedPortalPair=-1; p.bumperCooldown=0;
    p.hazardTimer=0; p.crushTimer=0; p.crushWallA=p.crushWallB=-1;
    bool pending=false;
    for(const auto& ball:m_players) pending |= ball.pendingReturn;
    if(!pending) m_cascadeParticipants=0;
}

void MiniGolfGame::returnDisplacedBalls(float dt)
{
    // Take a snapshot before spawning: a new victim gets the full delay,
    // regardless of its roster index.
    std::vector<size_t> ready;
    for(size_t i=0;i<m_players.size();++i) {
        auto& p=m_players[i];
        p.destructionTimer=std::max(0.0f,p.destructionTimer-dt);
        if(!p.pendingReturn || p.holedOut[m_currentHole]) continue;
        p.returnDelay=std::max(0.0f,p.returnDelay-dt);
        if(p.returnDelay==0) ready.push_back(i);
    }
    for(auto i:ready) {
        auto& p=m_players[i];
        spawnBall(i,p.shotStart);
        p.hazardImmunity=1;
        p.respawnProtected=true;
    }
    bool pending=false;
    for(const auto& p:m_players) pending |= p.pendingReturn;
    if(!pending) m_cascadeParticipants=0;
}

uint8_t MiniGolfGame::throwsAvailableForPlayer(uint8_t playerIdx) const
{
    if(playerIdx >= m_players.size()) return 0;
    const uint8_t used = m_players[playerIdx].strokes[m_currentHole];
    if(used >= STROKE_CAP) return 0;
    const uint8_t remaining = static_cast<uint8_t>(STROKE_CAP - used);
    return std::min<uint8_t>(MAX_THROWS_PER_TURN, remaining);
}


void MiniGolfGame::teardownCurrentHole()
{
    if(!m_world) return;

    for(b2BodyId b : m_bumperBodies)
        if(b2Body_IsValid(b)) b2DestroyBody(b);
    m_bumperBodies.clear();
    m_bumperAnimation.clear();
    for(b2BodyId b : m_wallBodies)
    {
        if(b2Body_IsValid(b)) b2DestroyBody(b);
    }
    m_wallBodies.clear();

    for(auto& p : m_players)
    {
        if(b2Body_IsValid(p.ballBody))
        {
            b2DestroyBody(p.ballBody);
            p.ballBody = b2_nullBodyId;
        }
    }
}


void MiniGolfGame::resetBallsToStart()
{
    // Currently unused — buildCurrentHole creates fresh balls. Kept for
    // when we want mid-hole continuity (e.g. after a stroke cap).
}


// ============================================================================
// Update (phase machine)
// ============================================================================

void MiniGolfGame::stepCoursePhysics(float deltaTime)
{
    // 1) Always step physics — even between phases — so balls finish
    //    settling visibly during the hole-transition banner.
    if(m_world && m_currentHole < m_options.holeCount && std::isfinite(deltaTime) && deltaTime > 0.0f)
    {
        // Small steps preserve the path through rebounds instead of rolling
        // along a single frame's start-to-end chord. Limit catch-up after stalls.
        float remaining = std::min(deltaTime, 0.1f);
        while(remaining > 0.0f)
        {
            const float dt = std::min(remaining, 1.0f / 120.0f);
            std::array<Vec2, MAX_PLAYERS> before{};
            for(size_t i=0; i<m_players.size(); ++i)
                if(b2Body_IsValid(m_players[i].ballBody))
                    getBodyPositionPx(*m_world, m_players[i].ballBody, before[i].x, before[i].y);
            moveObstacles(dt);
            m_world->step(dt);
            m_courseTime += dt;
            if(m_effects.ready()) handleContactHits();
            for(size_t i=0; i<m_players.size(); ++i)
            {
                auto& p = m_players[i];
                if(!b2Body_IsValid(p.ballBody)) continue;
                float x=0, y=0;
                getBodyPositionPx(*m_world, p.ballBody, x, y);
                // Measure the path through rebounds before portals can relocate the ball.
                if(m_puttPending && i == m_currentPlayer)
                    m_puttDistancePx += std::hypot(x - before[i].x, y - before[i].y);
                const auto surface = surfaceResponse(m_course.holes[m_currentHole], {x,y}, m_courseTime);
                if(surface.kind!=p.surface)
                {
                    p.surface=surface.kind;
                    const float speed=getBodySpeedPx(*m_world,p.ballBody);
                    if(speed>SETTLE_SPEED_PXPS && p.hazardTimer<=0)
                    {
                        if(p.surface==SurfaceKind::Rough)
                            m_effects.playEffect(speed>=350.0f ? "rough-thick" : "rough");
                        else if(p.surface==SurfaceKind::Sand) m_effects.playEffect("sand");
                        else if(p.surface==SurfaceKind::Ice) m_effects.playEffect("ice");
                        // Water sounds only when a penalty is actually applied.
                    }
                }
                p.roll.update((x-before[i].x)/dt, (y-before[i].y)/dt, BALL_RADIUS_PX, dt, surface.grip);
            }
            applyRollingFriction(dt);
            updateObstacles(dt);
            updateCupInteraction(dt);
            remaining -= dt;
        }
    }

    // Sample where each moving ball is, for the trail behind it.
    m_trailSampleTimer += deltaTime;
    if(m_trailSampleTimer >= TRAIL_SAMPLE_SECS && m_world)
    {
        m_trailSampleTimer = 0.0f;
        for(auto& p : m_players)
        {
            if(!b2Body_IsValid(p.ballBody)) continue;
            if(getBodySpeedPx(*m_world, p.ballBody) <= 0.0f) continue;
            float tx = 0.0f, ty = 0.0f;
            getBodyPositionPx(*m_world, p.ballBody, tx, ty);
            p.trail.push_back({ tx, ty });
            if(p.trail.size() > TRAIL_MAX_POINTS) p.trail.erase(p.trail.begin());
        }
    }

    m_mishitTimer = std::max(0.f,m_mishitTimer-deltaTime);
    // Fade the aim arrow in every phase.
    if(m_aimArrowTimer > 0.0f)
    {
        m_aimArrowTimer = std::max(0.0f, m_aimArrowTimer - deltaTime);
    }

}

bool MiniGolfGame::canMarkMiss() const
{
    if(m_phase != Phase::Aiming || m_waitingForCollect || !m_throwsRemainingInTurn ||
       m_currentPlayer >= m_players.size()) return false;
    const auto& p = m_players[m_currentPlayer];
    return !p.finishedHole[m_currentHole] && !p.pendingReturn && p.hazardTimer <= 0 &&
           b2Body_IsValid(p.ballBody) && getBodySpeedPx(*m_world,p.ballBody) <= SETTLE_SPEED_PXPS;
}

void MiniGolfGame::update(float deltaTime)
{
    // Judge inputs against the state when they arrived, before physics or
    // collection can settle a ball and start another turn in this update.
    if(!canMarkMiss()) discardPendingDarts();
    stepCoursePhysics(deltaTime);
    // One confirmed position drives one stroke.
    (void)consumeDartLandedCount();

    if(m_waitingForCollect) return;

    switch(m_phase)
    {
        case Phase::HoleIntro:
        {
            // Discard any stray darts queued before the player is ready.
            DartPosition d;
            while(popDartPosition(d)) {}
            m_phaseTimer += deltaTime;
            if(m_phaseTimer >= HOLE_INTRO_SECS)
            {
                beginNextTurn();
                m_phaseTimer = 0.0f;
            }
            break;
        }

        case Phase::Aiming:
        {
            auto& active = m_players[m_currentPlayer];
            if(active.hazardTimer>0) break;
            if(active.finishedHole[m_currentHole]) { endCurrentTurn(); break; }
            if(active.pendingReturn) break;
            if(b2Body_IsValid(active.ballBody) && getBodySpeedPx(*m_world,active.ballBody)>SETTLE_SPEED_PXPS)
            {
                m_phase=Phase::BallInMotion;
                break;
            }
            if(m_throwsRemainingInTurn == 0)
            {
                // Nothing left to throw but the turn was never closed out.
                // Draining here (as this used to) parks the game in Aiming
                // forever and silently eats every dart, so close the turn
                // instead — endCurrentTurn() either hands over or ends the
                // hole, both of which are recoverable states.
                endCurrentTurn();
                break;
            }

            DartPosition pos;
            if(popDartPosition(pos))
            {
                processDart(pos);
                // Drain extras: only one stroke per Aiming entry. The
                // settle / cup-capture path will return us to Aiming
                // for the next throw of this turn.
                DartPosition extra;
                while(popDartPosition(extra)) {}
            }
            break;
        }

        case Phase::BallInMotion:
            updateBallMotion(deltaTime);
            break;

        case Phase::HoleTransition:
        {
            DartPosition d;
            while(popDartPosition(d)) {}
            m_phaseTimer += deltaTime;
            if(m_phaseTimer >= HOLE_TRANSITION_SECS)
            {
                advanceToNextHole();
            }
            break;
        }

        case Phase::ScrambleChoice:
        case Phase::GameOver:
        {
            DartPosition d;
            while(popDartPosition(d)) {}
            break;
        }
    }

    // Camera follows the active player's ball.
    if(m_phase != Phase::GameOver && m_currentPlayer < m_players.size())
    {
        b2BodyId b = m_players[m_currentPlayer].ballBody;
        if(b2Body_IsValid(b))
        {
            float bx = 0.0f, by = 0.0f;
            getBodyPositionPx(*m_world, b, bx, by);
            m_camera.follow(bx, by, 200.0f);
        }
    }
}


// ============================================================================
// Stroke handling
// ============================================================================

void MiniGolfGame::processDart(const DartPosition& pos)
{
    if(m_currentPlayer >= m_players.size()) return;
    PlayerState& p = m_players[m_currentPlayer];
    if(!b2Body_IsValid(p.ballBody)) return;
    if(p.holedOut[m_currentHole])
    {
        // Already in the cup — nothing to hit. Returning bare here consumed
        // the dart without ending the turn, which left the game stuck in
        // Aiming. Close the turn out instead.
        p.finishedHole[m_currentHole] = true;
        endCurrentTurn();
        return;
    }

    // Convert polar (angle deg, normalizedRadius [0,1]) to a screen-space
    // direction + speed. Convention matches existing helpers
    // (renderHitMarkers): y uses +sin, so angle=0 → +X (right) and
    // angle=90 → +Y (down). If gameplay testing reveals the ball flies
    // 180° opposite where the player aimed, flip sign here, not in
    // course coordinates.
    // A retained dart beyond double gives a full-power shot in a 90° cone.
    // Sample once so the arrow and the actual impulse agree.
    const bool outsideDouble = pos.normalizedRadius > DartBoardGeometry::RADIUS_DOUBLE_OUTER;
    const float spread = outsideDouble ? OUTSIDE_DOUBLE_CONE_DEG * (SDL_randf() - .5f) : 0.f;
    const float angleRad = (pos.angle + spread) * (3.14159265358979f / 180.0f);
    const float r        = std::clamp(pos.normalizedRadius, 0.0f, 1.0f);
    const float speedPx = strokeSpeed(r);
    const float dx       = std::cos(angleRad);
    const float dy       = std::sin(angleRad);

    const float vx = dx * speedPx;
    const float vy = dy * speedPx;
    p.hazardImmunity=0;
    p.respawnProtected=false;
    applyImpulsePxPerSec(*m_world, p.ballBody, vx, vy);
    m_scorecardOpen = false;
    m_effects.playEffect("putt", 0.45f + 0.55f * r);

    // Aim arrow records origin so it renders in world space even as the
    // ball moves. Length scales with power so the user sees how hard
    // they hit it.
    float bx = 0.0f, by = 0.0f;
    getBodyPositionPx(*m_world, p.ballBody, bx, by);
    m_mishitOrigin = {bx,by};
    m_mishitTimer = outsideDouble ? MISHIT_SECONDS : 0.f;
    m_aimArrowOriginX  = bx;
    m_aimArrowOriginY  = by;
    m_aimArrowDirX     = dx;
    m_aimArrowDirY     = dy;
    m_aimArrowLengthPx = 60.0f + 220.0f * r;
    m_aimArrowTimer    = AIM_ARROW_FADE_SECS;

    for(auto& ball : m_players)
        if(b2Body_IsValid(ball.ballBody) && ball.hazardTimer<=0)
            getBodyPositionPx(*m_world,ball.ballBody,ball.shotStart.x,ball.shotStart.y);

    // One trace on screen at a time — a stroke starts a clean picture.
    clearAllTrails();

    p.strokes[m_currentHole] = static_cast<uint8_t>(p.strokes[m_currentHole] + 1);
    if(m_throwsRemainingInTurn > 0) m_throwsRemainingInTurn--;
    m_phase         = Phase::BallInMotion;
    m_puttPending   = true;
    m_puttDistancePx = 0.0f;
    m_puttTime      = 0.0f;
    m_settleTimer   = 0.0f;
    m_lastShotHoled = false;
}


void MiniGolfGame::applyRollingFriction(float deltaTime)
{
    if(!m_world) return;



    for(auto& p : m_players)
    {
        if(!b2Body_IsValid(p.ballBody)) continue;

        float vx = 0.0f, vy = 0.0f;
        getBodyVelocityPx(*m_world, p.ballBody, vx, vy);
        const float speed = std::sqrt(vx * vx + vy * vy);

        // Already stopped. Skipping rather than writing a zero matters: setting
        // velocity on a sleeping body would wake it every frame.
        if(speed <= 0.0f) continue;

        float x=0,y=0;
        getBodyPositionPx(*m_world,p.ballBody,x,y);
        const auto surface = surfaceResponse(m_course.holes[m_currentHole],{x,y},m_courseTime);
        const float drop = BALL_ROLL_DECEL_PXPS2 * surface.resistance * deltaTime;
        const float next = speed - drop;
        if(next <= 0.0f)
        {
            // A real ball stops; it does not creep forever. This exact zero is
            // the whole point of the constant-deceleration model.
            setBodyVelocityPx(*m_world, p.ballBody, 0.0f, 0.0f);
        }
        else
        {
            const float scale = next / speed;
            setBodyVelocityPx(*m_world, p.ballBody, vx * scale, vy * scale);
        }
    }
}


void MiniGolfGame::holeOutPlayer(uint8_t playerIdx)
{
    if(playerIdx >= m_players.size()) return;
    if(m_currentHole >= m_options.holeCount) return;

    PlayerState& p = m_players[playerIdx];
    if(p.holedOut[m_currentHole]) return;

    p.holedOut[m_currentHole]     = true;
    // In the cup means done with the hole, including when someone else's
    // shot knocked the ball in.
    p.finishedHole[m_currentHole] = true;

    // Destroy the body rather than freeze it. freezeBody() only zeroes the
    // velocity, so the ball stayed in the world as a fully collidable dynamic
    // circle while renderBalls() stopped drawing it — an invisible obstacle
    // parked on the cup that later balls bounced off.
    if(b2Body_IsValid(p.ballBody))
    {
        b2DestroyBody(p.ballBody);
        p.ballBody = b2_nullBodyId;
    }

    if(playerIdx == m_currentPlayer)
    {
        m_lastShotHoled = true;
    }
    else announceScore(p); // Another player's shot knocked this ball in.
}


void MiniGolfGame::playCupSound(const PlayerState& player, float distance, float speed, float cross)
{
    // A mostly tangential approach at capture means the ball curled in.
    // Slow putts can accelerate in the bowl, so use their speed at the rim.
    const bool glancing=distance>0.5f && std::abs(cross)>0.65f*distance*speed;
    const std::string kind=player.cupBounced || glancing ? "lip" :
                           player.cupEntrySpeed<110.0f ? "slow" : "direct";
    auto& second=m_cupVariant[kind];
    m_effects.playEffect(kind+(second ? "-b" : "-a"));
    second=!second;
}

void MiniGolfGame::updateCupInteraction(float deltaTime)
{
    if(!m_world) return;
    if(m_currentHole >= m_options.holeCount) return;

    const CourseHole& h = m_course.holes[m_currentHole];

    const Vec2 cupNow=cupPosition();
    const Vec2 cupBefore=attachedPosition(h,h.cupPos,h.cupRail,m_courseTime-std::max(0.0f,deltaTime));
    const Vec2 cupVelocity=deltaTime>0 ? Vec2{(cupNow.x-cupBefore.x)/deltaTime,(cupNow.y-cupBefore.y)/deltaTime} : Vec2{};

    for(uint8_t i = 0; i < m_players.size(); ++i)
    {
        PlayerState& p = m_players[i];
        if(p.holedOut[m_currentHole] || p.hazardTimer>0) continue;
        if(!b2Body_IsValid(p.ballBody)) continue;

        float bx = 0.0f, by = 0.0f;
        getBodyPositionPx(*m_world, p.ballBody, bx, by);
        const Vec2 cup = cupPosition();
        const float dx = bx - cup.x;
        const float dy = by - cup.y;
        const float d  = std::sqrt(dx * dx + dy * dy);

        // The cup starts working on the ball as soon as the two overlap at
        // all — that is cupRadius + ball radius between centres, not
        // cupRadius. Testing the mouth alone left a whole ball-radius band
        // where the ball visibly hung over the hole and nothing touched it.
        // Dropping in still needs the ball's *centre* over the mouth; this
        // wider radius only governs where the lip starts to bite.
        const float influenceRadius = h.cupRadius + BALL_RADIUS_PX;
        if(d > influenceRadius)
        {
            p.cupBounced     = false;
            p.cupRejectTimer = 0.0f;
            p.cupEntrySpeed  = -1.0f;
            continue;
        }

        // Just clipped the back lip: the ball has climbed up onto the
        // rim and is on its way out. Nothing acts on it until that expires —
        // no capture, and no pull either. The pull is a 1400 px/s^2 central
        // attractor, easily strong enough to arrest a rejected ball and drag
        // it back down the hole, which is what stopped lip-outs happening.
        if(p.cupRejectTimer > 0.0f)
        {
            p.cupRejectTimer -= deltaTime;
            continue;
        }

        float vx=0,vy=0;
        getBodyVelocityPx(*m_world,p.ballBody,vx,vy);
        vx-=cupVelocity.x; vy-=cupVelocity.y;
        const float speed=std::hypot(vx,vy);
        if(p.cupEntrySpeed<0) p.cupEntrySpeed=speed;

        // ---- 1) Does it drop? -------------------------------------------
        const float speedFrac  = std::clamp(speed / CUP_CAPTURE_MAX_SPEED_PXPS,
                                            0.0f, 1.0f);
        const float dropRadius = h.cupRadius
                               * (1.0f - CUP_CAPTURE_RADIUS_FALLOFF * speedFrac);
        if(speed <= CUP_CAPTURE_MAX_SPEED_PXPS && d <= dropRadius)
        {
            playCupSound(p,d,speed,dx*vy-dy*vx);
            holeOutPlayer(i);
            continue;
        }

        // ---- 2) How far into the cup does it fall? -----------------------
        // Everything below scales with this. At full pace the ball stays on
        // the surface and crosses untouched.
        const float dip = 1.0f - std::clamp(speed / CUP_SKIM_SPEED_PXPS,
                                            0.0f, 1.0f);
        if(dip <= 0.0f) continue;

        // Dead centre: no radial direction to work with, and nothing to hit.
        if(d <= 0.001f) continue;
        const float nx = dx / d;          // outward radial unit vector
        const float ny = dy / d;

        const float vOut = vx * nx + vy * ny;   // outward radial speed

        // ---- 3) The far wall of the cup ----------------------------------
        // This is what a ball struck too hard down the middle hits. The pull
        // in step 4 is radial, so for a ball crossing dead centre it has no
        // sideways component at all and cannot turn it — only the wall can.
        // The far wall is inside the cup, so it only applies once the ball's
        // centre is actually over the mouth — out in the overlap band there
        // is nothing to hit, only lip to ride.
        const float lipRadius = h.cupRadius * CUP_LIP_RADIUS_FRAC;
        if(!p.cupBounced && dip >= CUP_WALL_MIN_DIP
           && d >= lipRadius && d <= h.cupRadius && vOut > 0.0f)
        {
            // Lose energy climbing over the back lip, retaining a small
            // forward component. More tangential motion survives, producing
            // a deterministic deflection on off-center hits without reversing
            // a centered putt or adding arbitrary sideways motion.
            const float tx = vx - vOut * nx;
            const float ty = vy - vOut * ny;
            setBodyVelocityPx(*m_world, p.ballBody,
                cupVelocity.x + tx * CUP_RIM_TANGENT_KEEP + nx * vOut * CUP_BACK_LIP_NORMAL_KEEP,
                cupVelocity.y + ty * CUP_RIM_TANGENT_KEEP + ny * vOut * CUP_BACK_LIP_NORMAL_KEEP);
            p.cupBounced     = true;
            p.cupRejectTimer = CUP_REJECT_SECS;
            continue;   // the lip strike is this frame's cup interaction
        }

        // ---- 4) Riding the lip -------------------------------------------
        // Ramped so the bite fades to nothing at the edge of the overlap band
        // instead of switching on: full strength once the centre is over the
        // mouth, zero where the ball is only just touching the rim.
        const float lipFactor = std::clamp(
            (influenceRadius - d) / (influenceRadius - h.cupRadius), 0.0f, 1.0f);

        applyImpulsePxPerSec(*m_world, p.ballBody,
                             -nx * CUP_LIP_PULL_PXPS2 * dip * lipFactor * deltaTime,
                             -ny * CUP_LIP_PULL_PXPS2 * dip * lipFactor * deltaTime);
        applyImpulsePxPerSec(*m_world, p.ballBody,
                             -vx * CUP_LIP_DRAG * dip * lipFactor * deltaTime,
                             -vy * CUP_LIP_DRAG * dip * lipFactor * deltaTime);
    }
}


void MiniGolfGame::updateBallMotion(float deltaTime)
{
    if(m_currentPlayer >= m_players.size()) return;
    PlayerState& p = m_players[m_currentPlayer];

    if(p.hazardTimer > 0 || p.pendingReturn) { m_settleTimer=0; return; }

    const bool slow = m_lastShotHoled
                   || (b2Body_IsValid(p.ballBody)
                       && getBodySpeedPx(*m_world, p.ballBody) < SETTLE_SPEED_PXPS);
    if(slow)
    {
        m_settleTimer += deltaTime;
        if(m_settleTimer >= SETTLE_HOLD_SECS)
        {
            onBallSettled();
        }
    }
    else
    {
        // Only call unusually long rolls, once per stroke.
        constexpr float longRoll = 3.0f;
        if(m_puttPending && m_puttTime < longRoll)
        {
            m_puttTime += deltaTime;
            if(m_puttTime >= longRoll) m_caddie.play("rolling");
        }
        m_settleTimer = 0.0f;
    }
}


void MiniGolfGame::commentOnPutt(PlayerState& player)
{
    // Moving obstacles can set a ball rolling even without a dart.
    if(!m_puttPending) return;
    m_puttPending = false;
    if(player.holedOut[m_currentHole])
    {
        player.praiseFinish = m_puttDistancePx >= NICE_SHOT_MIN_DISTANCE_PX &&
                              player.strokes[m_currentHole] <= m_course.holes[m_currentHole].par;
        return;
    }
    if(!b2Body_IsValid(player.ballBody) || player.strokes[m_currentHole] >= STROKE_CAP) return;
    const auto cup = cupPosition();
    const float start = std::hypot(player.shotStart.x - cup.x, player.shotStart.y - cup.y);
    const float rim = m_course.holes[m_currentHole].cupRadius + BALL_RADIUS_PX;
    float x, y;
    getBodyPositionPx(*m_world, player.ballBody, x, y);
    const float left = std::hypot(x - cup.x, y - cup.y);
    if(left <= 2 * rim && start > left + BALL_RADIUS_PX) m_caddie.play("so-close");
}

void MiniGolfGame::announceScore(PlayerState& player)
{
    if(player.scoreCalled || !player.finishedHole[m_currentHole]) return;
    player.scoreCalled = true;
    const auto score = scoreClip(player.strokes[m_currentHole], m_course.holes[m_currentHole].par);
    if(player.praiseFinish && m_caddie.has("nice-shot"))
        m_caddie.playSequence({"nice-shot", score});
    else
        m_caddie.play(score);
}

void MiniGolfGame::onBallSettled()
{
    if(m_currentPlayer >= m_players.size()) return;
    PlayerState& p = m_players[m_currentPlayer];
    if(b2Body_IsValid(p.ballBody)) freezeBody(p.ballBody);

    m_settleTimer = 0.0f;
    commentOnPutt(p);

    const bool capped = (p.strokes[m_currentHole] >= STROKE_CAP);
    const bool holed  = p.holedOut[m_currentHole];
    if(capped || holed)
    {
        p.finishedHole[m_currentHole] = true;
        endCurrentTurn();
        return;
    }

    if(m_collectedThisTurn) countRemainingMisses();

    // Still throws remaining in this turn AND ball not holed/capped:
    // continue same turn. No collect needed between throws within a turn.
    if(m_throwsRemainingInTurn > 0)
    {
        m_phase = Phase::Aiming;
        return;
    }

    // Used all 3 throws this turn but didn't finish the hole — pass to
    // the next player after the player collects their darts.
    endCurrentTurn();
}


std::vector<std::string> MiniGolfGame::getPauseActions() const
{
    if(m_currentHole>=m_options.holeCount || m_currentPlayer>=m_players.size() ||
       m_waitingForCollect || m_players[m_currentPlayer].finishedHole[m_currentHole] ||
       (m_phase!=Phase::Aiming && m_phase!=Phase::BallInMotion && m_phase!=Phase::ScrambleChoice)) return {};
    return {std::string(m_teams.empty() ? "Give up hole":"Give up team hole")+
        " ("+std::to_string(STROKE_CAP)+(m_teams.empty() ? " strokes)":")")};
}

void MiniGolfGame::onPauseAction(size_t index)
{
    if(index!=0 || getPauseActions().empty()) return;
    auto& p=m_players[m_currentPlayer];
    p.strokes[m_currentHole]=STROKE_CAP;
    p.praiseFinish=false;
    holeOutPlayer(m_currentPlayer);
    p.pendingReturn=false; p.returnDelay=0; p.safeReturnRequired=false;
    p.hazardTimer=0; p.crushTimer=0; p.crushWallA=p.crushWallB=-1; p.destructionTimer=0; p.trail.clear();
    m_lastShotHoled=false; m_settleTimer=0; m_throwsRemainingInTurn=0;
    consumeDartLandedCount();
    DartPosition queued;
    while(popDartPosition(queued)) {}
    if(!m_teams.empty()) {
        auto& team=m_teams[m_currentPlayer];
        team.attempts.clear(); team.attemptsTaken=0; team.attemptStarted=false;
        team.baseStrokes=STROKE_CAP;
    }
    // Giving up commits the whole shared hole, not another scramble attempt.
    m_committingScramble=true;
    endCurrentTurn();
}

void MiniGolfGame::discardPendingDarts()
{
    (void)consumeDartLandedCount();
    DartPosition dart;
    while(popDartPosition(dart)) {}
}

bool MiniGolfGame::awaitingCollection() const
{
    return m_waitingForCollect ||
        (!m_collectedThisTurn && m_phase == Phase::BallInMotion &&
         (m_throwsRemainingInTurn == 0 || m_lastShotHoled));
}

void MiniGolfGame::onDartsCollected()
{
    if((m_phase != Phase::Aiming && m_phase != Phase::BallInMotion) || m_currentPlayer >= m_players.size()) return;
    m_collectedThisTurn = true;
    if(!m_waitingForCollect)
    {
        // Let a shot resolve first. A ball that drops into the cup needs no
        // extra misses. onBallSettled() finishes this same turn.
        const auto& player = m_players[m_currentPlayer];
        if(m_phase == Phase::BallInMotion || player.pendingReturn || player.hazardTimer > 0 ||
           (b2Body_IsValid(player.ballBody) && getBodySpeedPx(*m_world, player.ballBody) > SETTLE_SPEED_PXPS))
        {
            m_phase = Phase::BallInMotion;
            return;
        }
        countRemainingMisses();
    }
    endCurrentTurn();
}

void MiniGolfGame::countRemainingMisses()
{
    auto& player = m_players[m_currentPlayer];
    auto& strokes = player.strokes[m_currentHole];
    strokes = std::min<int>(STROKE_CAP, strokes + m_throwsRemainingInTurn);
    if(strokes == STROKE_CAP) player.finishedHole[m_currentHole] = true;
    m_throwsRemainingInTurn = 0;
}

void MiniGolfGame::endCurrentTurn()
{
    discardPendingDarts();
    m_throwsRemainingInTurn = 0;
    // This path runs again on pickup. A scramble score counts on selection.
    auto& player=m_players[m_currentPlayer];
    if(!m_waitingForCollect && (m_options.teams!=TeamMode::Scramble || m_committingScramble))
    {
        if(player.strokes[m_currentHole]>=STROKE_CAP && !player.holedOut[m_currentHole])
            m_effects.playEffect("limit");
        announceScore(player);
    }
    m_waitingForCollect = !m_collectedThisTurn;
    if(m_waitingForCollect) return;
    if(!m_committingScramble && finishTeamAttempt()) return;
    m_committingScramble = false;
    if(allPlayersFinishedHole())
    {
        if(m_currentHole + 1 == m_options.holeCount) saveRoundScores();
        m_phase      = Phase::HoleTransition;
        m_phaseTimer = 0.0f;
    }
    else
    {
        advancePlayerWithinHole();
        beginNextTurn();
    }
}


void MiniGolfGame::beginNextTurn()
{
    m_puttPending = false;
    m_mishitTimer = 0.f;
    // Also covers scramble attempts and handoffs triggered outside update().
    discardPendingDarts();
    if(m_currentPlayer >= m_players.size()) return;
    m_throwsRemainingInTurn = throwsAvailableForPlayer(m_currentPlayer);
    if(m_throwsRemainingInTurn == 0)
    {
        // Out of strokes for this hole. Handing them an Aiming phase with
        // nothing to throw wedges the game, so retire them and move on.
        // Each pass through here marks one more player finished, so the
        // mutual recursion with endCurrentTurn() is bounded by the roster.
        m_players[m_currentPlayer].finishedHole[m_currentHole] = true;
        endCurrentTurn();
        return;
    }
    m_collectedThisTurn = false;
    m_lastShotHoled=false; m_settleTimer=0;
    startTeamAttempt();
    auto& p=m_players[m_currentPlayer];
    if(!p.hasSpawned && !p.pendingReturn) spawnBall(m_currentPlayer,p.shotStart);
    m_phase = Phase::Aiming;
}


void MiniGolfGame::advancePlayerWithinHole()
{
    const uint8_t n = static_cast<uint8_t>(m_players.size());
    if(n == 0) return;   // guard the modulo below
    for(uint8_t step = 1; step <= n; ++step)
    {
        uint8_t cand = (m_currentPlayer + step) % n;
        if(!m_players[cand].finishedHole[m_currentHole])
        {
            if(cand != m_currentPlayer)
            {
                // Hand-over: the outgoing player's path would otherwise sit on
                // the course through the whole of the next player's aim.
                clearAllTrails();
            }
            m_currentPlayer = cand;
            return;
        }
    }
}


void MiniGolfGame::clearAllTrails()
{
    for(auto& p : m_players) p.trail.clear();
}


bool MiniGolfGame::allPlayersFinishedHole() const
{
    for(const auto& p : m_players)
    {
        if(!p.finishedHole[m_currentHole]) return false;
    }
    return true;
}


void MiniGolfGame::advanceToNextHole()
{
    teardownCurrentHole();
    m_currentHole++;
    if(m_currentHole >= m_options.holeCount)
    {
        m_phase             = Phase::GameOver;
        m_phaseTimer        = 0.0f;
        m_gameOverCursor    = 0;
        m_waitingForCollect = false;
        return;
    }

    // Award honors in the previous tee order so a tie keeps the earlier starter.
    const uint8_t previousStarter = m_holeStarter;
    const uint8_t previousHole = m_currentHole - 1;
    const uint8_t n = static_cast<uint8_t>(m_players.size());
    for(uint8_t step = 1; step < n; ++step)
    {
        const uint8_t candidate = (previousStarter + step) % n;
        if(m_players[candidate].strokes[previousHole] < m_players[m_holeStarter].strokes[previousHole])
            m_holeStarter = candidate;
    }
    buildCurrentHole();
    if(n > 1) m_caddie.play("honors");
}


// ============================================================================
// Input
// ============================================================================

void MiniGolfGame::onKeyDown(uint32_t keycode)
{
    if(keycode==SDLK_TAB) { scorecardInput(true); return; }
    if(m_phase!=Phase::GameOver && m_scorecardOpen) return;
    if(m_phase==Phase::ScrambleChoice) {
        const auto n=m_teams[m_currentPlayer].attempts.size();
        if(keycode==SDLK_UP || keycode==SDLK_LEFT) m_scrambleChoice=(m_scrambleChoice+n-1)%n;
        else if(keycode==SDLK_DOWN || keycode==SDLK_RIGHT) m_scrambleChoice=(m_scrambleChoice+1)%n;
        else if(keycode==SDLK_RETURN || keycode==SDLK_KP_ENTER) chooseScramble(m_scrambleChoice);
        return;
    }
    if(m_phase == Phase::GameOver)
    {
        if(keycode==SDLK_LEFT || keycode==SDLK_RIGHT) keycode=SDLK_DOWN;
        const GameOverAction action = handleGameOverKey(keycode, m_gameOverCursor);
        if(action == GameOverAction::Restart)       restartCurrentGame();
        else if(action == GameOverAction::MainMenu) loadGame(std::make_shared<MainMenu>());
        return;
    }
    (void)keycode;
}

void MiniGolfGame::onKeyUp(uint32_t keycode)
{
    if(keycode==SDLK_TAB) scorecardInput(false);
}

void MiniGolfGame::onGamepadButton(uint8_t button, bool pressed)
{
    if(button==SDL_GAMEPAD_BUTTON_NORTH) { scorecardInput(pressed); return; }
    if(!pressed) return;
    if(m_phase!=Phase::GameOver && m_scorecardOpen) return;
    if(m_phase==Phase::ScrambleChoice) {
        if(button==SDL_GAMEPAD_BUTTON_DPAD_UP) onKeyDown(SDLK_UP);
        else if(button==SDL_GAMEPAD_BUTTON_DPAD_DOWN) onKeyDown(SDLK_DOWN);
        else if(button==SDL_GAMEPAD_BUTTON_SOUTH) onKeyDown(SDLK_RETURN);
        return;
    }
    if(m_phase == Phase::GameOver)
    {
        if(button==SDL_GAMEPAD_BUTTON_DPAD_LEFT || button==SDL_GAMEPAD_BUTTON_DPAD_RIGHT)
            button=SDL_GAMEPAD_BUTTON_DPAD_DOWN;
        const GameOverAction action = handleGameOverGamepad(button, m_gameOverCursor);
        if(action == GameOverAction::Restart)       restartCurrentGame();
        else if(action == GameOverAction::MainMenu) loadGame(std::make_shared<MainMenu>());
        return;
    }
    (void)button;
}


void MiniGolfGame::onMissedThrow()
{
    // Bounced out / not detected: count one stroke without moving the ball.
    // Only meaningful while we are actually waiting on this player's dart.
    if(!canMarkMiss()) return;

    PlayerState& p = m_players[m_currentPlayer];
    getBodyPositionPx(*m_world,p.ballBody,m_mishitOrigin.x,m_mishitOrigin.y);
    m_mishitTimer = MISHIT_SECONDS;
    m_aimArrowTimer = 0.f;
    p.strokes[m_currentHole] = static_cast<uint8_t>(
        std::min<uint8_t>(STROKE_CAP, p.strokes[m_currentHole] + 1));
    m_throwsRemainingInTurn--;

    const bool capped = (p.strokes[m_currentHole] >= STROKE_CAP);
    if(capped)
    {
        p.finishedHole[m_currentHole] = true;
        endCurrentTurn();
        return;
    }
    if(m_throwsRemainingInTurn == 0)
    {
        endCurrentTurn();
    }
}


// ============================================================================
// Render
// ============================================================================

void MiniGolfGame::render()
{
    if(m_phase == Phase::GameOver || m_scorecardOpen)
    {
        renderScorecard();
        return;
    }

    renderCourse();
    renderObstacles();
    const auto& h = m_course.holes[m_currentHole];
    const UI::Canvas ui{getFrameId(), m_fontId, Z_BANNER};
    ui.box(0, 0, COURSE_VIEW_W, COURSE_VIEW_Y, Palette::BG_PANEL);
    ui.text("MINI GOLF", 30, 40, 174, 1.06f, Palette::SELECT);
    ui.box(211, 19, 2, 42, Palette::LINE);
    ui.text(m_course.name, 240, 40, 395, 1.08f);
    ui.text(std::to_string((m_options.startHole+m_currentHole)%9+1) + ". " + h.name,
            690, 40, 520, 1.08f, Palette::TEXT_DIM);
    ui.text("PAR " + std::to_string(h.par), 1374, 40, 130, 1.08f, Palette::WARNING, UI::Align::Right);

    renderHashCompass();
    renderBallTrails();
    renderBalls();
    renderAimArrow();
    renderMishit();
    renderHoleBanner();
    renderScorecardPanel();
    renderScramble();
    renderQueueSortByLayer(getFrameId());
}


void MiniGolfGame::renderCourse()
{
    FrameID fid = getFrameId();
    const CourseHole& h = m_course.holes[m_currentHole];

    // Floor: fill course view area with felt colour.
    auto floor = std::make_shared<RenderShape>();
    floor->m_type   = ShapeType::Box;
    floor->m_color  = courseTheme(m_course.theme).grass;
    floor->m_x      = COURSE_VIEW_X;
    floor->m_y      = COURSE_VIEW_Y;
    floor->m_z      = Z_FELT;
    floor->m_width  = COURSE_VIEW_W;
    floor->m_height = COURSE_VIEW_H;
    renderQueueAdd(fid, floor);

    // Cosmetic scenery outside the physical boundary. Fixed counts keep large
    // courses cheap, and viewport checks keep scenery below the game chrome.
    const auto& theme=courseTheme(m_course.theme);
    if(m_course.theme!="classic") {
        floor->m_color=theme.backdrop;
        float left,top,right,bottom;
        m_camera.worldToScreen(h.areaTopLeft.x,h.areaTopLeft.y,left,top);
        m_camera.worldToScreen(h.areaBottomRight.x,h.areaBottomRight.y,right,bottom);
        left=std::max(left,COURSE_VIEW_X); top=std::max(top,COURSE_VIEW_Y);
        right=std::min(right,COURSE_VIEW_X+COURSE_VIEW_W);
        bottom=std::min(bottom,COURSE_VIEW_Y+COURSE_VIEW_H);
        if(right>left && bottom>top) {
            auto turf=std::make_shared<RenderShape>();
            turf->m_type=ShapeType::Box; turf->m_color=theme.grass;
            turf->m_x=left; turf->m_y=top; turf->m_width=right-left;
            turf->m_height=bottom-top; turf->m_z=Z_FELT+1;
            renderQueueAdd(fid,turf);
        }
        auto mark=[&](float x,float y,float w,float ht,Color color,bool round=false) {
            float sx,sy; m_camera.worldToScreen(x,y,sx,sy);
            w=m_camera.worldToScreenLength(w); ht=m_camera.worldToScreenLength(ht);
            if(sx-w/2<COURSE_VIEW_X || sx+w/2>COURSE_VIEW_X+COURSE_VIEW_W ||
               sy-ht/2<COURSE_VIEW_Y || sy+ht/2>COURSE_VIEW_Y+COURSE_VIEW_H) return;
            auto shape=std::make_shared<RenderShape>();
            shape->m_type=round ? ShapeType::Circle:ShapeType::Box;
            shape->m_x=round ? sx:sx-w/2; shape->m_y=round ? sy:sy-ht/2;
            shape->m_width=w; shape->m_height=round ? 0:ht;
            shape->m_color=color; shape->m_z=Z_FELT+2;
            renderQueueAdd(fid,shape);
        };
        for(int edge=0;edge<4;++edge) for(int i=0;i<6;++i) {
            const float t=(i+0.5f)/6;
            const bool horizontal=edge<2;
            const float x=horizontal ? h.areaTopLeft.x+t*(h.areaBottomRight.x-h.areaTopLeft.x):
                (edge==2 ? h.areaTopLeft.x-65:h.areaBottomRight.x+65);
            const float y=horizontal ? (edge==0 ? h.areaTopLeft.y-65:h.areaBottomRight.y+65):
                h.areaTopLeft.y+t*(h.areaBottomRight.y-h.areaTopLeft.y);
            if(m_course.theme=="tungsten-ridge") {
                if(i%3==0) {
                    mark(x,y,42,32,theme.wall); mark(x,y+4,22,22,{27,37,39});
                    mark(x,y-11,28,5,theme.accent);
                } else {
                    mark(x,y+13,6,16,theme.accent);
                    for(int j=0;j<3;++j) mark(x,y+9-j*10,36-j*10,12,theme.foliage);
                }
            } else if(m_course.theme=="checkout-valley" || m_course.theme=="ochemont") {
                mark(x,y+12,8,20,theme.wall);
                mark(x-10,y,27,27,theme.foliage,true);
                mark(x+9,y-4,30,30,i%2 ? theme.foliage:theme.accent,true);
                mark(x,y-13,27,27,theme.foliage,true);
            } else if(m_course.theme=="double-dunes") {
                if(i%3==0) {mark(x,y,40,24,theme.wall); mark(x-5,y-14,25,12,theme.accent);}
                else {
                    mark(x,y,8,40,theme.foliage); mark(x-9,y+3,16,7,theme.foliage);
                    mark(x-14,y-3,6,18,theme.foliage); mark(x+9,y-4,14,7,theme.foliage);
                    mark(x+13,y-11,6,19,theme.foliage);
                }
            } else if(m_course.theme=="the-big-fish") {
                if(i==2) {
                    mark(x,y,42,42,theme.wall,true); mark(x,y,31,31,{235,229,207},true);
                    mark(x,y,20,20,{182,66,56},true); mark(x,y,9,9,theme.accent,true);
                } else {
                    mark(x,y,34,12,theme.wall);
                    for(int j=-1;j<=1;++j) mark(x+j*10,y,2,12,theme.accent);
                    mark(x+12,y+19,9,9,{226,104,74},true);
                }
            } else if(m_course.theme=="treble-beach") {
                mark(x,y,40,40,theme.wall,true);
                mark(x+7,y-6,25,25,theme.sand,true);
                mark(x-3,y+22,38,3,theme.waterDetail);
                mark(x+5,y+30,24,3,theme.waterDetail);
            } else {
                mark(x-11,y+8,16,12,theme.wall);
                for(int j=0;j<4;++j) mark(x+j*5,y-j%2*5,2,24+j%3*5,theme.accent);
            }
        }
    }

    // Walls — draw each as a screen-space box. We reuse the course's
    // wall list (interior obstacles) plus the four implicit boundaries.
    auto drawWall = [&](float cx, float cy, float w, float ht,float degrees=0) {
        float sx = 0.0f, sy = 0.0f;
        m_camera.worldToScreen(cx, cy, sx, sy);
        const float sw = m_camera.worldToScreenLength(w);
        const float sh = m_camera.worldToScreenLength(ht);
        auto wall = std::make_shared<RenderShape>();
        wall->m_type   = ShapeType::Box;
        wall->m_color  = courseTheme(m_course.theme).wall;
        wall->m_x      = sx - 0.5f * sw;
        wall->m_y      = sy - 0.5f * sh;
        wall->m_z      = Z_WALL;
        wall->m_width  = sw;
        wall->m_height = sh;
        wall->m_rotation = degrees*0.01745329252f;
        renderQueueAdd(fid, wall);
    };

    // Boundary walls — same rect we built bodies from in buildCurrentHole.
    const float minX = h.areaTopLeft.x;
    const float minY = h.areaTopLeft.y;
    const float maxX = h.areaBottomRight.x;
    const float maxY = h.areaBottomRight.y;
    const float wt   = COURSE_WALL_THICKNESS;
    drawWall(0.5f * (minX + maxX), minY - 0.5f * wt,
             (maxX - minX) + 2.0f * wt, wt);
    drawWall(0.5f * (minX + maxX), maxY + 0.5f * wt,
             (maxX - minX) + 2.0f * wt, wt);
    drawWall(minX - 0.5f * wt, 0.5f * (minY + maxY),
             wt, (maxY - minY));
    drawWall(maxX + 0.5f * wt, 0.5f * (minY + maxY),
             wt, (maxY - minY));

    for(const auto& w : h.walls)
    {
        const auto position = obstaclePosition({w.centerX,w.centerY}, w.rail);
        drawWall(position.x, position.y, w.width, w.height,w.angleDegrees);
    }

    // Cup: dark fill + light rim.
    {
        float sx = 0.0f, sy = 0.0f;
        const Vec2 cupCenter = cupPosition();
        m_camera.worldToScreen(cupCenter.x, cupCenter.y, sx, sy);
        const float r = m_camera.worldToScreenLength(h.cupRadius);

        auto rim = std::make_shared<RenderShape>();
        rim->m_type  = ShapeType::Circle;
        rim->m_color = CUP_RIM_COLOR;
        rim->m_x     = sx;
        rim->m_y     = sy;
        rim->m_z     = Z_CUP;
        rim->m_width = 2.0f * (r + 3.0f);
        rim->m_height = 0.0f;
        renderQueueAdd(fid, rim);

        auto cup = std::make_shared<RenderShape>();
        cup->m_type  = ShapeType::Circle;
        cup->m_color = CUP_COLOR;
        cup->m_x     = sx;
        cup->m_y     = sy;
        cup->m_z     = Z_CUP + 1;
        cup->m_width = 2.0f * r;
        cup->m_height = 0.0f;
        renderQueueAdd(fid, cup);
    }
}


void MiniGolfGame::renderHashCompass()
{
    if(m_phase != Phase::Aiming) return;
    if(m_currentPlayer >= m_players.size()) return;

    FrameID fid = getFrameId();
    b2BodyId b = m_players[m_currentPlayer].ballBody;
    if(!b2Body_IsValid(b)) return;

    float bxW = 0.0f, byW = 0.0f;
    getBodyPositionPx(*m_world, b, bxW, byW);
    float bxS = 0.0f, byS = 0.0f;
    m_camera.worldToScreen(bxW, byW, bxS, byS);

    const Color tickColor = (m_aimArrowTimer > 0.0f) ? HASH_FAINT_COLOR : HASH_COLOR;
    // Unobstructed roll on felt: v^2 / (2a). The endpoint is measured
    // from the ball centre, not from the start of the visible line.
    const float referenceSpeed = strokeSpeed(DartBoardGeometry::RADIUS_TRIPLE_INNER);
    const float outerRadius = m_camera.worldToScreenLength(
        referenceSpeed * referenceSpeed / (2.0f * BALL_ROLL_DECEL_PXPS2));
    const float innerRadius = m_camera.worldToScreenLength(HASH_INNER_RADIUS_PX);
    const float DEG2RAD   = 3.14159265358979f / 180.0f;

    // 1) Tick lines at segment boundaries (between two adjacent sections).
    //    Boundary i lies between section DARTBOARD_LAYOUT[i] (centred at
    //    -90° + i*18°) and section DARTBOARD_LAYOUT[(i+1) % 20] — i.e.
    //    at angle -90° + i*18° + 9°.
    for(int i = 0; i < HASH_TICK_COUNT; ++i)
    {
        const float angDeg = -90.0f + i * 18.0f + 9.0f;
        const float ang    = angDeg * DEG2RAD;
        const float dx     = std::cos(ang);
        const float dy     = std::sin(ang);
        // Keep the longer guides inside the course window. Clipping is
        // visual only: these are distance references, not rebound predictions.
        float endRadius = outerRadius;
        constexpr float inset = HASH_THICKNESS_PX;
        if(dx > 0.0001f) endRadius = std::min(endRadius, (COURSE_VIEW_X+COURSE_VIEW_W-inset-bxS)/dx);
        if(dx < -0.0001f) endRadius = std::min(endRadius, (COURSE_VIEW_X+inset-bxS)/dx);
        if(dy > 0.0001f) endRadius = std::min(endRadius, (COURSE_VIEW_Y+COURSE_VIEW_H-inset-byS)/dy);
        if(dy < -0.0001f) endRadius = std::min(endRadius, (COURSE_VIEW_Y+inset-byS)/dy);
        if(endRadius <= innerRadius) continue;
        const float tickLen = endRadius - innerRadius;
        const float midX = bxS + dx * (innerRadius + 0.5f * tickLen);
        const float midY = byS + dy * (innerRadius + 0.5f * tickLen);

        auto tick = std::make_shared<RenderShape>();
        tick->m_type     = ShapeType::Box;
        tick->m_color    = tickColor;
        tick->m_x        = midX - 0.5f * tickLen;
        tick->m_y        = midY - 0.5f * HASH_THICKNESS_PX;
        tick->m_z        = Z_HASH;
        tick->m_width    = tickLen;
        tick->m_height   = HASH_THICKNESS_PX;
        tick->m_rotation = ang;
        renderQueueAdd(fid, tick);
    }

    // 2) Section number labels at segment centres. Each label sits in
    //    the wedge between two ticks and tells the player which
    //    dartboard section to aim at for that direction.
    TTF_Font* font = getFont(m_compassFontId);
    for(int i = 0; i < HASH_TICK_COUNT; ++i)
    {
        const float angDeg = -90.0f + i * 18.0f;
        const float ang    = angDeg * DEG2RAD;
        const float dx     = std::cos(ang);
        const float dy     = std::sin(ang);
        const float labelX = bxS + dx * HASH_LABEL_RADIUS_PX;
        const float labelY = byS + dy * HASH_LABEL_RADIUS_PX;

        const std::string text = std::to_string(DARTBOARD_LAYOUT[i]);
        int tw = 0, th = 0;
        if(font) TTF_GetStringSize(font, text.c_str(), 0, &tw, &th);
        constexpr float scale = 1.0f;
        // Keep the entire label out of the header, sidebar and player bar.
        if(labelX-tw*0.5f<COURSE_VIEW_X ||
           labelX+tw*0.5f>COURSE_VIEW_X+COURSE_VIEW_W ||
           labelY-th*0.5f<COURSE_VIEW_Y ||
           labelY+th*0.5f>COURSE_VIEW_Y+COURSE_VIEW_H) continue;

        auto label = std::make_shared<RenderText>();
        label->m_text     = text;
        label->m_color    = tickColor;
        label->m_fontId   = m_compassFontId;
        label->m_rotation = 0.0f;
        label->m_scaleX   = scale;
        label->m_scaleY   = scale;
        label->m_x        = labelX - tw * scale * 0.5f;
        label->m_y        = labelY - th * scale * 0.5f;
        label->m_z        = Z_HASH + 1;
        renderQueueAdd(fid, label);
    }
}


void MiniGolfGame::renderBallTrails()
{
    FrameID fid = getFrameId();

    for(uint8_t i = 0; i < m_players.size(); ++i)
    {
        const PlayerState& p = m_players[i];
        if(p.trail.size() < 2) continue;

        const float last = static_cast<float>(p.trail.size() - 1);
        for(size_t j = 0; j < p.trail.size(); ++j)
        {
            // 0 at the oldest sample still held, 1 at the newest.
            const float age = static_cast<float>(j) / last;

            float sx = 0.0f, sy = 0.0f;
            m_camera.worldToScreen(p.trail[j].x, p.trail[j].y, sx, sy);

            auto dot = std::make_shared<RenderShape>();
            dot->m_type   = ShapeType::Circle;
            dot->m_color  = lerpColor(courseTheme(m_course.theme).grass, p.ballColor,
                                      TRAIL_FADE_TAIL
                                      + (TRAIL_FADE_HEAD - TRAIL_FADE_TAIL) * age);
            dot->m_x      = sx;
            dot->m_y      = sy;
            dot->m_z      = Z_TRAIL;
            dot->m_width  = 2.0f * m_camera.worldToScreenLength(2.0f + 4.0f * age);
            dot->m_height = 0.0f;
            renderQueueAdd(fid, dot);
        }
    }
}


void MiniGolfGame::renderBalls()
{
    FrameID fid = getFrameId();
    for(uint8_t i = 0; i < m_players.size(); ++i)
    {
        const PlayerState& p = m_players[i];
        if(!b2Body_IsValid(p.ballBody)) continue;
        if(p.holedOut[m_currentHole] || p.hazardTimer>0) continue;  // ball removed visually after holing

        float wx = 0.0f, wy = 0.0f;
        getBodyPositionPx(*m_world, p.ballBody, wx, wy);
        float sx = 0.0f, sy = 0.0f;
        m_camera.worldToScreen(wx, wy, sx, sy);
        const float r = m_camera.worldToScreenLength(BALL_RADIUS_PX);

        const bool isActive = (m_phase == Phase::Aiming) && (i == m_currentPlayer);
        auto ball = std::make_shared<RenderGolfBall>();
        ball->color = p.ballColor;
        ball->orientation = p.roll.orientation;
        ball->m_x      = sx;
        ball->m_y      = sy;
        ball->m_z      = Z_BALL + (isActive ? 1u : 0u);
        ball->radius = r;
        renderQueueAdd(fid, ball);
    }
}


void MiniGolfGame::renderAimArrow()
{
    if(m_aimArrowTimer <= 0.0f) return;
    FrameID fid = getFrameId();

    const float fade = m_aimArrowTimer / AIM_ARROW_FADE_SECS;
    Color c = ARROW_COLOR;
    c.r = static_cast<uint8_t>(c.r * fade);
    c.g = static_cast<uint8_t>(c.g * fade);
    c.b = static_cast<uint8_t>(c.b * fade);

    float sx0 = 0.0f, sy0 = 0.0f;
    m_camera.worldToScreen(m_aimArrowOriginX, m_aimArrowOriginY, sx0, sy0);
    const float lenS = m_camera.worldToScreenLength(m_aimArrowLengthPx);

    // Render arrow as a rotated thin box, with origin at the ball.
    const float thickness = 6.0f;
    const float ang       = std::atan2(m_aimArrowDirY, m_aimArrowDirX);

    auto shaft = std::make_shared<RenderShape>();
    shaft->m_type     = ShapeType::Box;
    shaft->m_color    = c;
    // Box rotation pivots around its geometric centre. Place the box so
    // that its centre is half-length down the arrow direction from the
    // ball, then m_x/m_y are the unrotated top-left.
    {
        const float midX = sx0 + 0.5f * lenS * m_aimArrowDirX;
        const float midY = sy0 + 0.5f * lenS * m_aimArrowDirY;
        shaft->m_x = midX - 0.5f * lenS;
        shaft->m_y = midY - 0.5f * thickness;
    }
    shaft->m_z      = Z_AIM_ARROW;
    shaft->m_width  = lenS;
    shaft->m_height = thickness;
    shaft->m_rotation = ang;
    renderQueueAdd(fid, shaft);
}


void MiniGolfGame::renderMishit()
{
    if(m_mishitTimer <= 0 || m_largeFontId == INVALID_FONT_ID) return;
    float x, y;
    m_camera.worldToScreen(m_mishitOrigin.x,m_mishitOrigin.y,x,y);
    // Spray from the impact position. Turn the fan inward near an edge.
    const float vertical = y < COURSE_VIEW_Y + 160.f ? 1.f : -1.f;
    const float bias = x < COURSE_VIEW_X + 180.f ? .72f :
                       x > COURSE_VIEW_X + COURSE_VIEW_W - 180.f ? -.72f : 0.f;
    for(int i=-4; i<=4; ++i)
    {
        const float t = MISHIT_SECONDS - m_mishitTimer - .024f*((i+4)*5%7);
        if(t <= 0 || t >= .70f) continue;
        const bool question = i%2 == 0;
        const float a = bias + .32f*i;
        const float distance = 17.f + (question ? 415.f : 275.f)*t;
        const float cx = x + std::sin(a)*distance;
        const float cy = y + vertical*std::cos(a)*distance + 320.f*t*t;
        const float scale = (question ? .76f : .62f) *
            std::min({1.f,t/.09f,(.70f-t)/.24f});
        if(cx < COURSE_VIEW_X+24 || cx > COURSE_VIEW_X+COURSE_VIEW_W-24 ||
           cy < COURSE_VIEW_Y+26 || cy > COURSE_VIEW_Y+COURSE_VIEW_H-26) continue;
        auto glyph = [&](float ox, float oy, Color color) {
            auto mark = std::make_shared<RenderText>();
            mark->m_text = question ? "?" : "!";
            mark->m_fontId = m_largeFontId;
            mark->m_color = color;
            mark->m_scaleX = 1.25f*scale;
            mark->m_scaleY = scale;
            mark->m_x = cx - (question ? 19.f : 10.f)*scale + ox;
            mark->m_y = cy - 37.f*scale + oy;
            mark->m_rotation = 22.f*a + (question ? -38.f : 45.f)*t;
            // A swing and a miss leaves the aiming guides on screen.
            mark->m_z = Z_HASH + 1;
            renderQueueAdd(getFrameId(),mark);
        };
        // Dark keyline keeps the bright marks readable over pale obstacles.
        for(float dx : {-1.5f,1.5f})
            for(float dy : {-1.5f,1.5f}) glyph(dx,dy,{15,15,20});
        glyph(0,0,question ? Color{255,216,48} : Color{255,255,255});
    }
}

void MiniGolfGame::renderHoleBanner()
{
    FrameID fid = getFrameId();

    std::string text;
    if(m_phase == Phase::HoleIntro)
    {
        text = "Hole " + std::to_string((m_options.startHole+m_currentHole)%9+1)
             + " ("+std::to_string(m_currentHole+1)+" / "+std::to_string(m_options.holeCount)+")"
             + "   Par " + std::to_string(m_course.holes[m_currentHole].par);
    }
    else if(m_phase == Phase::HoleTransition)
    {
        text = "Hole " + std::to_string((m_options.startHole+m_currentHole)%9+1) + " complete";
    }

    if(text.empty()) return;

    auto bg = std::make_shared<RenderShape>();
    bg->m_type   = ShapeType::Box;
    bg->m_color  = BANNER_BG_COLOR;
    bg->m_x      = 360.0f;
    bg->m_y      = 380.0f;
    bg->m_z      = Z_BANNER;
    bg->m_width  = 700.0f;
    bg->m_height = 160.0f;
    renderQueueAdd(fid, bg);

    TTF_Font* font = getFont(m_largeFontId);
    int tw = 0, th = 0;
    if(font) TTF_GetStringSize(font, text.c_str(), 0, &tw, &th);
    const float scale = 0.6f;

    auto txt = std::make_shared<RenderText>();
    txt->m_text     = text;
    txt->m_color    = BANNER_TEXT_COLOR;
    txt->m_fontId   = m_largeFontId;
    txt->m_rotation = 0.0f;
    txt->m_scaleX   = scale;
    txt->m_scaleY   = scale;
    txt->m_x        = 710.0f - tw * scale * 0.5f;
    txt->m_y        = 430.0f;
    txt->m_z        = Z_BANNER + 1;
    renderQueueAdd(fid, txt);
}

}  // namespace MiniGolf
