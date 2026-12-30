/**
 * dartfleet.cpp
 *
 * Dartfleet implementation. See dartfleet.hpp for game overview.
 */

#include "dartfleet.hpp"
#include "impact.hpp"
#include "game_lib/high_scores.hpp"
#include "game_lib/ui.hpp"
#include "dart/dart_board_geometry.hpp"
#include "frame/render_queue.hpp"
#include "game_lib/game_manager.hpp"
#include "game_lib/palette.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/components/render_text.hpp"
#include "game_lib/components/render_image.hpp"
#include "game_lib/components/render_cached_texture.hpp"
#include <SDL3/SDL_render.h>
#include "games/main_menu.hpp"
#include "players/players.hpp"

#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_keyboard.h>
#include <SDL3/SDL_scancode.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <algorithm>
#include <cmath>
#include <random>

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif


// ============================================================================
// Constants
// ============================================================================

static constexpr float FONT_SIZE       = 28.0f;
static constexpr float LARGE_FONT_SIZE = 96.0f;
static constexpr const char* SHIP_CLASSES[] = {"Patrol", "Submarine", "Battleship"};

static constexpr float BOARDS_SCALE    = 1.4f;
static constexpr float BOARD_LEFT_X    = 520.0f;
static constexpr float BOARD_RIGHT_X   = 1400.0f;
static constexpr float BOARDS_Y        = 480.0f;
static constexpr float BOARD_PIXEL_R   = DartBoardGeometry::BASE_RADIUS * BOARDS_SCALE;

static constexpr float HINTS_Y         = 820.0f;

// Cell side length per FleetSize: Small / Default / Large.
static constexpr float CELL_SIZES[3]   = { 42.0f, 54.0f, 66.0f };

// Three ships per team — placed in this order (largest first).
static constexpr uint8_t SHIP_SIZES[3] = { 4, 3, 2 };
static constexpr uint8_t NUM_SHIPS     = 3;

// Continuous movement / rotation while a key or button is held.
static constexpr float MOVE_SPEED    = 200.0f;                                   // px/sec
static constexpr float ROTATE_SPEED  = 120.0f * static_cast<float>(M_PI) / 180.0f; // rad/sec

static constexpr float FIRST_TEAM_REVEAL_SECS = 2.5f;
static constexpr float SHIP_SUNK_BANNER_SECS  = 2.5f;
static constexpr float PULSE_PERIOD           = 1.0f;

// Z-order layers (above board labels at ~7, below overlay banners at 500)
static constexpr uint32_t Z_SHIP_HULL    = 50;
static constexpr uint32_t Z_HIT_CIRCLE   = 51;
static constexpr uint32_t Z_MISS_RING    = 52;
static constexpr uint32_t Z_PLACEMENT    = 60;
static constexpr uint32_t Z_TOP_STRIP    = 90;
static constexpr uint32_t Z_HINTS        = 90;
static constexpr uint32_t Z_NO_PEEK      = 1000;

// Colors
static constexpr Color COLOR_TEAM0       = Palette::TEAM0;
static constexpr Color COLOR_TEAM1       = Palette::TEAM1;
static constexpr Color COLOR_HIT_ORANGE  = Palette::WARNING;
static constexpr Color COLOR_VALID       = Palette::CONFIRM;
static constexpr Color COLOR_INVALID     = Palette::INVALID;
static constexpr Color COLOR_DIM         = Palette::TEXT_DIM;
static constexpr Color COLOR_WHITE       = Palette::TEXT;
static constexpr Color COLOR_HEADER_DIM  = Palette::TEXT_DIM;


// ============================================================================
// Constructor
// ============================================================================

DartfleetGame::DartfleetGame(bool teamsMode, FleetSize team0Size, FleetSize team1Size,
                             VolleySize volleySize, GameAudioOptions audio)
    : Game("Dartfleet")
    , m_audio(audio)
    , m_teamsMode(teamsMode)
    , m_volleySize(volleySize)
    , m_boardLeft()
    , m_boardRight()
{
    m_teamFleetSize[0] = team0Size;
    m_teamFleetSize[1] = team1Size;
}


// ============================================================================
// Init / shutdown
// ============================================================================

Status DartfleetGame::init(FrameID frameId)
{
    m_frameId = frameId;

    m_fontId = loadFont("assets/fonts/Roboto-Regular.ttf", FONT_SIZE);
    if(m_fontId == INVALID_FONT_ID) return STATUS_ERROR_GENERIC;

    m_largeFontId = loadFont("assets/fonts/Roboto-Regular.ttf", LARGE_FONT_SIZE);
    if(m_largeFontId == INVALID_FONT_ID) return STATUS_ERROR_GENERIC;

    m_inputHints.init();
    if(frameId != INVALID_FRAME_ID)
    {
        m_hulls[0] = loadImage("assets/games/dartfleet/radar/patrol.svg");
        m_hulls[1] = loadImage("assets/games/dartfleet/radar/submarine.svg");
        m_hulls[2] = loadImage("assets/games/dartfleet/radar/battleship.svg");
        m_hitMarker = loadImage("assets/games/dartfleet/radar/hit.svg");
        m_missMarker = loadImage("assets/games/dartfleet/radar/miss.svg");
    }

    // Two boards side-by-side.
    m_boardLeft  = DartBoard::create(m_world, BOARD_LEFT_X,  BOARDS_Y, BOARDS_SCALE, m_fontId, 0);
    m_boardRight = DartBoard::create(m_world, BOARD_RIGHT_X, BOARDS_Y, BOARDS_SCALE, m_fontId, 0);

    // Resolve team identities — Dartfleet requires exactly two sides.
    // If the configuration is wrong we still load successfully but enter a
    // ConfigError phase that prints the problem and lets the user back out.
    if(m_teamsMode)
    {
        if(getTeamCount() != 2)
        {
            m_configErrorMsg = "Dartfleet (teams) needs exactly 2 teams. Configured: "
                               + std::to_string(static_cast<int>(getTeamCount()));
            m_phase = DartfleetPhase::ConfigError;
            return STATUS_OK;
        }
        m_teamNames[0] = getTeamName(getTeamByIndex(0));
        m_teamNames[1] = getTeamName(getTeamByIndex(1));
    }
    else
    {
        if(getPlayerCount() != 2)
        {
            m_configErrorMsg = "Dartfleet (no teams) needs exactly 2 players. Configured: "
                               + std::to_string(static_cast<int>(getPlayerCount()));
            m_phase = DartfleetPhase::ConfigError;
            return STATUS_OK;
        }
        m_teamNames[0] = getPlayerName(getPlayerByIndex(0));
        m_teamNames[1] = getPlayerName(getPlayerByIndex(1));
    }

    // Initialize per-team state and pre-build ship layouts at default positions.
    for(uint8_t t = 0; t < 2; t++)
    {
        m_teams[t].cellSize = CELL_SIZES[static_cast<size_t>(m_teamFleetSize[t])];
        m_teams[t].misses.clear();
        m_teams[t].darts = 0;
        buildShipsForTeam(t);
    }

    m_phase             = DartfleetPhase::NoPeekIntro;
    m_activeShipIdx     = 0;
    m_statusText        = "Place your fleet";
    m_waitingForCollect = false;
    m_phaseTimer        = 0.0f;
    m_shipSunkTimer     = 0.0f;
    m_unlocatedSplash   = 0.0f;
    m_pulseOn           = true;
    m_pulseTimer        = 0.0f;
    if(m_audio.effects) m_effects.load("assets/games/dartfleet/audio/effects", 8, AudioGroup::Effects);
    if(m_audio.announcer) m_operator.load("assets/games/dartfleet/audio/operator");

    return STATUS_OK;
}


bool DartfleetGame::isPauseable() const
{
    // Disable the global pause hook for any phase that wants to consume the
    // Start button as input, otherwise the game manager intercepts Start
    // before we ever see it.
    switch(m_phase)
    {
        case DartfleetPhase::ConfigError:
        case DartfleetPhase::NoPeekIntro:
        case DartfleetPhase::NoPeekMidway:
        case DartfleetPhase::FirstTeamReveal:
        case DartfleetPhase::GameOver:
            return false;
        default:
            return true;
    }
}


void DartfleetGame::shutdown()
{
    m_effects.close();
    m_operator.close();
    m_inputHints.shutdown();
    for(auto& team : m_teams)
        for(auto& ship : team.ships) ship.revealedHull.reset();
    for(auto& hull : m_hulls)
    {
        if(hull != INVALID_IMAGE_ID) unloadImage(hull);
        hull = INVALID_IMAGE_ID;
    }
    if(m_hitMarker != INVALID_IMAGE_ID) unloadImage(m_hitMarker);
    m_hitMarker = INVALID_IMAGE_ID;
    if(m_missMarker != INVALID_IMAGE_ID) unloadImage(m_missMarker);
    m_missMarker = INVALID_IMAGE_ID;

    if(m_largeFontId != INVALID_FONT_ID) { unloadFont(m_largeFontId); m_largeFontId = INVALID_FONT_ID; }
    if(m_fontId      != INVALID_FONT_ID) { unloadFont(m_fontId);      m_fontId      = INVALID_FONT_ID; }
}


void DartfleetGame::buildShipsForTeam(uint8_t teamIdx)
{
    DartfleetTeamState& st = m_teams[teamIdx];
    st.ships.clear();
    st.ships.reserve(NUM_SHIPS);

    float boardCx = boardCenterX(teamIdx);
    float cs = st.cellSize;

    // Stack the three default ship positions vertically near the center
    // of this team's own board, all axis-aligned to start.
    float startY = BOARDS_Y - cs * 3.0f;
    for(uint8_t i = 0; i < NUM_SHIPS; i++)
    {
        DartfleetShip ship;
        ship.size     = SHIP_SIZES[i];
        ship.cellSize = cs;
        ship.centerX  = boardCx;
        ship.centerY  = startY + i * (cs + 4.0f);
        ship.rotation = 0.0f;
        ship.cells.clear();
        ship.cells.resize(ship.size);
        for(uint8_t c = 0; c < ship.size; c++)
        {
            ship.cells[c].localOffsetX = (static_cast<float>(c) - (static_cast<float>(ship.size) - 1.0f) * 0.5f) * cs;
            ship.cells[c].localOffsetY = 0.0f;
            ship.cells[c].hit          = false;
        }
        ship.sunk = false;
        st.ships.push_back(ship);
    }
}


// ============================================================================
// Bar info / max players
// ============================================================================

GameBarInfo DartfleetGame::getBarInfo() const
{
    if(m_phase == DartfleetPhase::PlayerTurn)
    {
        uint8_t throwerIdx;
        if(m_teamsMode)
        {
            throwerIdx = m_turnTracker.currentPlayerIndex();
        }
        else
        {
            throwerIdx = m_attackingTeam;  // 0 or 1
        }
        return makeBarInfo(false, m_waitingForCollect, throwerIdx,
                           m_throwsRemainingInVolley, m_statusText);
    }

    if(m_phase == DartfleetPhase::GameOver)
    {
        return makeBarInfo(true, false, 0, 0, "");
    }

    // Placement / no-peek / reveal — show a generic blank bar.
    GameBarInfo info;
    info.state = GameState::Blank;
    return info;
}


uint8_t DartfleetGame::getMaxPlayers() const
{
    return 6;
}


// ============================================================================
// Update — phase dispatch
// ============================================================================

void DartfleetGame::update(float deltaTime)
{
    // Both effects share the cannon delay and freeze with the game clock.
    m_unlocatedSplash = std::max(0.f, m_unlocatedSplash - deltaTime);
    for(auto& team : m_teams)
    {
        for(auto& miss : team.misses)
            miss.splashLeft = std::max(0.f, miss.splashLeft - deltaTime);
        for(auto& ship : team.ships)
            for(auto& cell : ship.cells)
                cell.impactLeft = std::max(0.f, cell.impactLeft - deltaTime);
    }
    m_shipSunkTimer = std::max(0.f, m_shipSunkTimer - deltaTime);

    // The game manager clamps deltaTime to 0.25s, but a quarter-second
    // spike on the first frame after a phase transition produces a very
    // visible jump on continuous-action inputs (e.g. a 30° rotation in
    // one tick). Tighten the cap for our own update loop.
    if(deltaTime > 0.05f) deltaTime = 0.05f;

    // Idle pulse for the active ship outline / banners.
    m_pulseTimer += deltaTime;
    if(m_pulseTimer >= PULSE_PERIOD * 0.5f)
    {
        m_pulseTimer = 0.0f;
        m_pulseOn = !m_pulseOn;
    }

    switch(m_phase)
    {
        case DartfleetPhase::PlacementTeam0:
        case DartfleetPhase::PlacementTeam1:
        {
            // Drain (and ignore) any spurious dart events during placement.
            (void)consumeDartLandedCount();
            { DartPosition d; while(popDartPosition(d)) {} }

            // Direct-poll inputs every frame. We deliberately bypass the
            // synthetic D-pad-from-stick events: those are edge-triggered
            // and any missed transition leaves a button "stuck pressed".
            const bool* kb = SDL_GetKeyboardState(nullptr);

            float stickX = getGamepadAxis(SDL_GAMEPAD_AXIS_LEFTX);
            float stickY = getGamepadAxis(SDL_GAMEPAD_AXIS_LEFTY);
            constexpr float STICK_THRESH = 0.5f;

            float dx = 0.0f, dy = 0.0f;
            if(kb && kb[SDL_SCANCODE_A])                                 dx -= 1.0f;
            if(kb && kb[SDL_SCANCODE_D])                                 dx += 1.0f;
            if(kb && kb[SDL_SCANCODE_W])                                 dy -= 1.0f;
            if(kb && kb[SDL_SCANCODE_S])                                 dy += 1.0f;
            if(stickX < -STICK_THRESH ||
               isGamepadButtonHeld(SDL_GAMEPAD_BUTTON_DPAD_LEFT))        dx -= 1.0f;
            if(stickX >  STICK_THRESH ||
               isGamepadButtonHeld(SDL_GAMEPAD_BUTTON_DPAD_RIGHT))       dx += 1.0f;
            if(stickY < -STICK_THRESH ||
               isGamepadButtonHeld(SDL_GAMEPAD_BUTTON_DPAD_UP))          dy -= 1.0f;
            if(stickY >  STICK_THRESH ||
               isGamepadButtonHeld(SDL_GAMEPAD_BUTTON_DPAD_DOWN))        dy += 1.0f;

            // Clamp to ±1 since stick + d-pad / WASD can both fire the same direction.
            if(dx >  1.0f) dx =  1.0f;
            if(dx < -1.0f) dx = -1.0f;
            if(dy >  1.0f) dy =  1.0f;
            if(dy < -1.0f) dy = -1.0f;
            if(dx != 0.0f || dy != 0.0f)
            {
                float len = std::sqrt(dx * dx + dy * dy);
                onPlacementMove((dx / len) * MOVE_SPEED * deltaTime,
                                (dy / len) * MOVE_SPEED * deltaTime);
            }

            float dr = 0.0f;
            if(kb && kb[SDL_SCANCODE_Q])                                 dr -= 1.0f;
            if(kb && kb[SDL_SCANCODE_E])                                 dr += 1.0f;
            if(isGamepadButtonHeld(SDL_GAMEPAD_BUTTON_LEFT_SHOULDER))    dr -= 1.0f;
            if(isGamepadButtonHeld(SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER))   dr += 1.0f;
            if(dr >  1.0f) dr =  1.0f;
            if(dr < -1.0f) dr = -1.0f;
            if(dr != 0.0f)
            {
                onPlacementRotate(dr * ROTATE_SPEED * deltaTime);
            }
            break;
        }

        case DartfleetPhase::ConfigError:
        case DartfleetPhase::NoPeekIntro:
        case DartfleetPhase::NoPeekMidway:
            (void)consumeDartLandedCount();
            { DartPosition d; while(popDartPosition(d)) {} }
            break;

        case DartfleetPhase::FirstTeamReveal:
            (void)consumeDartLandedCount();
            { DartPosition d; while(popDartPosition(d)) {} }
            m_phaseTimer += deltaTime;
            if(m_phaseTimer >= FIRST_TEAM_REVEAL_SECS)
            {
                m_phase                   = DartfleetPhase::PlayerTurn;
                m_phaseTimer              = 0.0f;
                m_throwsRemainingInVolley = volleySizeFor(m_attackingTeam);
                m_effects.playEffect("turn");
                m_operator.playEffect("incoming", 1.0f, 0.35f);
                m_statusText              = "Waiting for Throw";
            }
            break;

        case DartfleetPhase::PlayerTurn:
        {
            uint32_t landed = consumeDartLandedCount();
            DartPosition pos;
            bool hasPos = popDartPosition(pos);

            if(landed > 0 && !hasPos && !m_waitingForCollect)
            {
                m_statusText = "Hold";
            }

            while(hasPos)
            {
                // processDart can switch to GameOver mid-volley if it sinks
                // the last opposing ship. Bail out so we don't process the
                // tail of the volley after the game is decided.
                if(m_phase != DartfleetPhase::PlayerTurn) break;

                if(m_waitingForCollect)
                {
                    // Volley finished; ignore any extra darts until collection.
                    hasPos = popDartPosition(pos);
                    continue;
                }
                processDart(pos);
                hasPos = popDartPosition(pos);
            }

            break;
        }

        case DartfleetPhase::GameOver:
            (void)consumeDartLandedCount();
            { DartPosition d; while(popDartPosition(d)) {} }
            break;
    }
}


// ============================================================================
// Render — phase dispatch
// ============================================================================

void DartfleetGame::render()
{
    FrameID fid = getFrameId();

    if(m_phase == DartfleetPhase::ConfigError)
    {
        renderConfigError();
        return;
    }

    // Placement: only the placing team's own board is rendered.
    if(m_phase == DartfleetPhase::PlacementTeam0 || m_phase == DartfleetPhase::PlacementTeam1)
    {
        uint8_t placingTeam = (m_phase == DartfleetPhase::PlacementTeam0) ? 0 : 1;
        if(placingTeam == 0) m_boardLeft.enqueueRender(fid, true);
        else                 m_boardRight.enqueueRender(fid, true);

        renderTopStrip();
        renderBoardOverlays(placingTeam);
        renderPlacementHints();
        return;
    }

    if(m_phase == DartfleetPhase::NoPeekIntro)
    {
        // Team 1 is about to place — Team 2 should look away.
        renderNoPeekOverlay(/*teamLeavingIdx*/ 1);
        return;
    }
    if(m_phase == DartfleetPhase::NoPeekMidway)
    {
        // Team 2 is about to place — Team 1 should look away.
        renderNoPeekOverlay(/*teamLeavingIdx*/ 0);
        return;
    }

    // From FirstTeamReveal onward, both boards are visible (radar mode).
    m_boardLeft.enqueueRender(fid, true);
    m_boardRight.enqueueRender(fid, true);

    renderTopStrip();
    renderBoardOverlays(0);
    renderBoardOverlays(1);

    if(showingResults())
    {
        renderGameOver();
        renderGameOverHints();
        return;
    }

    if(m_phase == DartfleetPhase::PlayerTurn)
    {
        renderActiveSideHighlight();
        // Keep manual misses between the radars, away from actual shots.
        if(m_unlocatedSplash > 0)
            FleetImpact::enqueue(fid, 960, 710, 2 * SHOT_RADIUS, FleetImpact::duration - m_unlocatedSplash,
                                 FleetImpact::Kind::Splash);
    }

    if(m_phase == DartfleetPhase::FirstTeamReveal)
    {
        renderFirstTeamRevealBanner();
        return;
    }

    if(m_shipSunkTimer > 0 && m_shipSunkTimer <= SHIP_SUNK_BANNER_SECS - FleetImpact::delay)
    {
        renderShipSunkBanner();
    }

}


// ============================================================================
// Input dispatch
// ============================================================================

void DartfleetGame::onKeyDown(uint32_t keycode)
{
    switch(m_phase)
    {
        case DartfleetPhase::PlacementTeam0:
        case DartfleetPhase::PlacementTeam1:
            // Movement & rotation are polled continuously in update() —
            // here we only handle one-shot actions.
            switch(keycode)
            {
                case SDLK_RETURN:    onPlacementConfirmShip(); break;
                case SDLK_BACKSPACE: onPlacementUnconfirm(); break;
                case SDLK_SPACE:     onPlacementFinishTeam(); break;
                default: break;
            }
            break;

        case DartfleetPhase::NoPeekIntro:
            (void)keycode;  // any key advances
            m_phase         = DartfleetPhase::PlacementTeam0;
            m_activeShipIdx = 0;
            break;

        case DartfleetPhase::NoPeekMidway:
            (void)keycode;  // any key advances
            m_phase         = DartfleetPhase::PlacementTeam1;
            m_activeShipIdx = 0;
            break;

        case DartfleetPhase::ConfigError:
            (void)keycode;  // any key returns to main menu
            loadGame(std::make_shared<MainMenu>());
            break;

        case DartfleetPhase::FirstTeamReveal:
        case DartfleetPhase::PlayerTurn:
            // No keyboard interaction during play — darts are the input.
            break;

        case DartfleetPhase::GameOver:
        {
            if(showingFinalImpact()) return;
            auto action = handleGameOverKey(keycode, m_gameOverCursor);
            if(action == GameOverAction::Restart)       restartCurrentGame();
            else if(action == GameOverAction::MainMenu) loadGame(std::make_shared<MainMenu>());
            break;
        }
    }
}


void DartfleetGame::onGamepadButton(uint8_t button, bool pressed)
{
    if(!pressed) return;

    switch(m_phase)
    {
        case DartfleetPhase::PlacementTeam0:
        case DartfleetPhase::PlacementTeam1:
            switch(button)
            {
                case SDL_GAMEPAD_BUTTON_SOUTH: onPlacementConfirmShip(); break;     // A
                case SDL_GAMEPAD_BUTTON_EAST:  onPlacementUnconfirm();   break;     // B
                case SDL_GAMEPAD_BUTTON_NORTH: onPlacementFinishTeam();  break;     // Y
                default: break;
            }
            break;

        case DartfleetPhase::NoPeekIntro:
            (void)button;  // any button advances
            m_phase         = DartfleetPhase::PlacementTeam0;
            m_activeShipIdx = 0;
            break;

        case DartfleetPhase::NoPeekMidway:
            (void)button;  // any button advances
            m_phase         = DartfleetPhase::PlacementTeam1;
            m_activeShipIdx = 0;
            break;

        case DartfleetPhase::ConfigError:
            (void)button;  // any button returns to main menu
            loadGame(std::make_shared<MainMenu>());
            break;

        case DartfleetPhase::FirstTeamReveal:
        case DartfleetPhase::PlayerTurn:
            break;

        case DartfleetPhase::GameOver:
        {
            if(showingFinalImpact()) return;
            auto action = handleGameOverGamepad(button, m_gameOverCursor);
            if(action == GameOverAction::Restart)       restartCurrentGame();
            else if(action == GameOverAction::MainMenu) loadGame(std::make_shared<MainMenu>());
            break;
        }
    }
}


// ============================================================================
// Placement — input handlers
// ============================================================================

static uint8_t placingTeamFromPhase(DartfleetPhase p)
{
    return (p == DartfleetPhase::PlacementTeam1) ? 1 : 0;
}


void DartfleetGame::onPlacementMove(float dx, float dy)
{
    uint8_t teamIdx = placingTeamFromPhase(m_phase);
    if(m_activeShipIdx >= NUM_SHIPS) return;
    auto& ship = m_teams[teamIdx].ships[m_activeShipIdx];
    ship.centerX += dx;
    ship.centerY += dy;
}


void DartfleetGame::onPlacementRotate(float dRadians)
{
    uint8_t teamIdx = placingTeamFromPhase(m_phase);
    if(m_activeShipIdx >= NUM_SHIPS) return;
    auto& ship = m_teams[teamIdx].ships[m_activeShipIdx];
    ship.rotation += dRadians;
    // Wrap rotation to [-π, π]
    while(ship.rotation >  static_cast<float>(M_PI)) ship.rotation -= 2.0f * static_cast<float>(M_PI);
    while(ship.rotation < -static_cast<float>(M_PI)) ship.rotation += 2.0f * static_cast<float>(M_PI);
}


void DartfleetGame::onPlacementUnconfirm()
{
    if(m_activeShipIdx > 0)
    {
        m_activeShipIdx--;
    }
}


void DartfleetGame::onPlacementConfirmShip()
{
    uint8_t teamIdx = placingTeamFromPhase(m_phase);
    if(m_activeShipIdx >= NUM_SHIPS) return;
    if(!isShipPlacementValid(teamIdx, m_activeShipIdx))
    {
        interfaceSounds().playEffect("invalid");
        return;
    }
    m_effects.playEffect("place");
    m_activeShipIdx++;
}


void DartfleetGame::onPlacementFinishTeam()
{
    uint8_t teamIdx = placingTeamFromPhase(m_phase);

    // All three ships must be confirmed and individually valid.
    for(uint8_t i = 0; i < NUM_SHIPS; i++)
    {
        if(m_activeShipIdx < NUM_SHIPS || !isShipPlacementValid(teamIdx, i))
        {
            interfaceSounds().playEffect("invalid");
            return;
        }
    }
    m_effects.playEffect("ready");

    if(m_phase == DartfleetPhase::PlacementTeam0)
    {
        m_phase         = DartfleetPhase::NoPeekMidway;
        m_activeShipIdx = 0;
    }
    else
    {
        // Both teams done — pick attacker randomly and reveal.
        std::random_device rd;
        std::mt19937 gen(rd());
        std::uniform_int_distribution<int> dist(0, 1);
        m_attackingTeam = static_cast<uint8_t>(dist(gen));
        // Many matches end before all four ordinary sinking calls can play.
        m_operator.shuffleVariants("sunk", gen);

        if(m_teamsMode)
        {
            // Choosing a starting team consumes no player's turn.
            m_turnTracker.init(m_attackingTeam);
        }

        m_phase      = DartfleetPhase::FirstTeamReveal;
        m_phaseTimer = 0.0f;
    }
}


// ============================================================================
// Placement validation
// ============================================================================

bool DartfleetGame::isShipPlacementValid(uint8_t teamIdx, uint8_t shipIdx) const
{
    const auto& st   = m_teams[teamIdx];
    const auto& ship = st.ships[shipIdx];

    // Every corner of every cell must lie inside the double ring — the
    // user explicitly wants no part of any ship sticking past the playing
    // surface, including the diagonal corners of square cells.
    float boardCx  = boardCenterX(teamIdx);
    float boardCy  = BOARDS_Y;
    float maxR2    = BOARD_PIXEL_R * BOARD_PIXEL_R;
    float c        = std::cos(ship.rotation);
    float si       = std::sin(ship.rotation);
    float halfCell = ship.cellSize * 0.5f;

    for(uint8_t cellIdx = 0; cellIdx < ship.cells.size(); cellIdx++)
    {
        float lcx = ship.cells[cellIdx].localOffsetX;
        float lcy = ship.cells[cellIdx].localOffsetY;
        const float lx[4] = { lcx - halfCell, lcx + halfCell, lcx + halfCell, lcx - halfCell };
        const float ly[4] = { lcy - halfCell, lcy - halfCell, lcy + halfCell, lcy + halfCell };
        for(int k = 0; k < 4; k++)
        {
            float wx = ship.centerX + lx[k] * c - ly[k] * si;
            float wy = ship.centerY + lx[k] * si + ly[k] * c;
            float dx = wx - boardCx;
            float dy = wy - boardCy;
            if(dx * dx + dy * dy > maxR2) return false;
        }
    }

    // Must not overlap any other ship of the same team that comes before
    // it in the confirmed list (idx < shipIdx).
    for(uint8_t j = 0; j < shipIdx; j++)
    {
        if(obbsOverlap(ship, st.ships[j])) return false;
    }

    return true;
}


// OBB-vs-OBB SAT for two ships. Each ship is a rotated rectangle of width
// (size * cellSize) along its local +X and height (cellSize) along +Y.
bool DartfleetGame::obbsOverlap(const DartfleetShip& a, const DartfleetShip& b) const
{
    auto axes = [](const DartfleetShip& s, float& ax, float& ay, float& bx, float& by) {
        float c = std::cos(s.rotation), si = std::sin(s.rotation);
        ax = c;  ay = si;     // ship +X axis
        bx = -si; by = c;     // ship +Y axis
    };

    auto corners = [](const DartfleetShip& s, float out[4][2]) {
        float halfW = s.size * s.cellSize * 0.5f;
        float halfH = s.cellSize * 0.5f;
        float c = std::cos(s.rotation), si = std::sin(s.rotation);
        const float lx[4] = { -halfW, +halfW, +halfW, -halfW };
        const float ly[4] = { -halfH, -halfH, +halfH, +halfH };
        for(int i = 0; i < 4; i++)
        {
            out[i][0] = s.centerX + lx[i] * c - ly[i] * si;
            out[i][1] = s.centerY + lx[i] * si + ly[i] * c;
        }
    };

    float aCorners[4][2], bCorners[4][2];
    corners(a, aCorners);
    corners(b, bCorners);

    auto projectInterval = [](float corners4[4][2], float ax, float ay,
                              float& outMin, float& outMax) {
        outMin = outMax = corners4[0][0] * ax + corners4[0][1] * ay;
        for(int i = 1; i < 4; i++)
        {
            float p = corners4[i][0] * ax + corners4[i][1] * ay;
            outMin = std::min(outMin, p);
            outMax = std::max(outMax, p);
        }
    };

    float ax[2][2]; // [axisIdx][component]
    axes(a, ax[0][0], ax[0][1], ax[1][0], ax[1][1]);
    float bx[2][2];
    axes(b, bx[0][0], bx[0][1], bx[1][0], bx[1][1]);

    const float (*allAxes[4])[2] = { &ax[0], &ax[1], &bx[0], &bx[1] };
    for(int k = 0; k < 4; k++)
    {
        float axx = (*allAxes[k])[0];
        float axy = (*allAxes[k])[1];
        float aMin, aMax, bMin, bMax;
        projectInterval(aCorners, axx, axy, aMin, aMax);
        projectInterval(bCorners, axx, axy, bMin, bMax);
        if(aMax < bMin || bMax < aMin) return false;  // separating axis found
    }
    return true;
}


void DartfleetGame::shipCellWorldCenter(const DartfleetShip& s, uint8_t cellIndex,
                                        float& outX, float& outY) const
{
    float lx = s.cells[cellIndex].localOffsetX;
    float ly = s.cells[cellIndex].localOffsetY;
    float c  = std::cos(s.rotation);
    float si = std::sin(s.rotation);
    outX = s.centerX + lx * c - ly * si;
    outY = s.centerY + lx * si + ly * c;
}


// ============================================================================
// Play phase
// ============================================================================

void DartfleetGame::playShot(Shot shot)
{
    m_effects.playVariant("cannon", 0.75f);
    constexpr float impact = FleetImpact::delay;
    switch(shot)
    {
        case Shot::Miss:
            m_effects.playVariant("miss", 1.0f, impact);
            if(!m_operator.queuedSeconds()) m_operator.playVariant("miss", 1.0f, 0.75f);
            break;
        case Shot::Ricochet:
            m_effects.playEffect("ricochet", 1.0f, impact);
            break;
        case Shot::Hit:
            m_effects.playVariant("hit", 1.0f, impact);
            if(!m_operator.queuedSeconds()) m_operator.playVariant("hit", 1.0f, 0.55f);
            break;
        case Shot::Sunk:
            m_effects.playEffect("sink", 1.0f, impact);
            if(m_lastSunkShipIdx == 0)
                m_operator.playEffect("battleship", 1.0f, 0.85f);
            else
                m_operator.playVariant("sunk", 1.0f, 0.85f);
            break;
        case Shot::Victory:
            m_effects.playEffect("victory", 1.0f, impact);
            m_operator.playEffect("victory", 1.0f, 1.1f);
            break;
    }
}

void DartfleetGame::processDart(const DartPosition& pos)
{
    uint8_t defender = (m_attackingTeam == 0) ? 1 : 0;

    float wx, wy;
    polarToBoardPixels(defender, pos.angle, pos.normalizedRadius, wx, wy);

    auto& dst = m_teams[defender];
    Shot shot = Shot::Miss;
    float nearest = SHOT_RADIUS * SHOT_RADIUS;
    int targetShip = -1, targetCell = -1;
    for(int i = 0; i < static_cast<int>(dst.ships.size()); ++i)
    {
        const auto& ship = dst.ships[i];
        const float dx = wx - ship.centerX, dy = wy - ship.centerY;
        const float c = std::cos(ship.rotation), s = std::sin(ship.rotation);
        const float lx = dx * c + dy * s, ly = -dx * s + dy * c;
        const float half = ship.cellSize * .5f;
        for(int j = 0; j < static_cast<int>(ship.cells.size()); ++j)
        {
            const auto& cell = ship.cells[j];
            // Distance to the closest point on the rotated square. Using
            // both axes keeps the shot circular even at the hull corners.
            const float x = std::max(0.f, std::abs(lx - cell.localOffsetX) - half);
            const float y = std::max(0.f, std::abs(ly - cell.localOffsetY) - half);
            const float dist2 = x*x + y*y;
            if(ship.sunk || cell.hit)
            {
                if(dist2 == 0) shot = Shot::Ricochet;
                continue;
            }
            // A direct hit beats a graze, even across two nearby ships.
            if(dist2 > nearest || (dist2 == nearest && targetShip >= 0)) continue;
            nearest = dist2;
            targetShip = i;
            targetCell = j;
        }
    }

    if(targetShip < 0)
    {
        dst.misses.push_back({wx, wy, shot == Shot::Miss ? FleetImpact::lifetime : 0.f});
    }
    else
    {
        auto& ship = dst.ships[targetShip];
        auto& cell = ship.cells[targetCell];
        shot = Shot::Hit;
        cell.hit = true;
        cell.impactLeft = FleetImpact::lifetime;
        if(std::all_of(ship.cells.begin(), ship.cells.end(), [](const auto& c) { return c.hit; }))
        {
            shot = Shot::Sunk;
            ship.sunk = true;
            // Send secondary blasts outward from the final hit.
            for(int i = 0; i < ship.size; ++i)
                ship.cells[i].impactLeft = FleetImpact::lifetime + .075f * std::abs(i - targetCell);
            m_lastSunkTeamIdx = defender;
            m_lastSunkShipIdx = static_cast<uint8_t>(targetShip);
            m_shipSunkTimer = SHIP_SUNK_BANNER_SECS;
        }
    }

    // Consume one dart from the active volley.
    ++m_teams[m_attackingTeam].darts;
    if(m_throwsRemainingInVolley > 0) m_throwsRemainingInVolley--;

    // Sinking the defender's last ship ends the game immediately, even if
    // the attacker still has darts left in the volley — those remaining
    // darts are dropped on the floor.
    if(currentDefenderAllSunk())
    {
        playShot(Shot::Victory);
        m_winnerTeamIdx     = m_attackingTeam;
        constexpr const char* sizes[] = {"Small", "Default", "Large"};
        constexpr const char* volleys[] = {"Salvo", "3 darts", "2 darts", "1 dart"};
        std::string mode = m_teamsMode ? "Teams" : "Individual";
        mode += std::string("   /   ") + volleys[static_cast<size_t>(m_volleySize)];
        mode += std::string("   /   ") + sizes[static_cast<size_t>(m_teamFleetSize[m_attackingTeam])] +
                " vs " + sizes[static_cast<size_t>(m_teamFleetSize[defender])];
        HighScores::record({{HighScores::Metric::FleetDarts, mode,
                             {{teamName(m_winnerTeamIdx), m_teams[m_winnerTeamIdx].darts}}}});
        m_gameOverCursor    = 0;
        m_phase             = DartfleetPhase::GameOver;
        m_waitingForCollect = false;
        m_statusText        = "";
        return;
    }

    playShot(shot);

    // Volley not done — keep throwing.
    if(m_throwsRemainingInVolley > 0)
    {
        m_statusText = "Waiting for Throw";
        return;
    }

    // Volley finished — wait for the player to collect their darts before
    // the next team takes over.
    m_waitingForCollect = true;
    m_statusText        = "Waiting for Throw";
}


void DartfleetGame::onDartsCollected()
{
    if(m_phase == DartfleetPhase::PlayerTurn) advanceTurn();
}


void DartfleetGame::onMissedThrow()
{
    // Mark one dart in the volley as missed: just decrement the counter.
    // No radius overlay since we don't know where the dart actually went.
    if(m_phase != DartfleetPhase::PlayerTurn) return;
    if(m_waitingForCollect)                   return;
    if(m_throwsRemainingInVolley == 0)        return;

    m_unlocatedSplash = FleetImpact::lifetime;
    playShot(Shot::Miss);
    ++m_teams[m_attackingTeam].darts;
    m_throwsRemainingInVolley--;
    if(m_throwsRemainingInVolley == 0)
    {
        m_waitingForCollect = true;
    }
    m_statusText = "Waiting for Throw";
}


void DartfleetGame::advanceTurn()
{
    m_effects.playEffect("turn", 0.75f, 0.18f);
    m_waitingForCollect = false;
    m_attackingTeam     = (m_attackingTeam == 0) ? 1 : 0;
    if(m_teamsMode)
    {
        m_turnTracker.advance();
    }
    m_throwsRemainingInVolley = volleySizeFor(m_attackingTeam);
    m_statusText              = "Waiting for Throw";
}


bool DartfleetGame::currentDefenderAllSunk() const
{
    uint8_t defender = (m_attackingTeam == 0) ? 1 : 0;
    for(const auto& ship : m_teams[defender].ships)
    {
        if(!ship.sunk) return false;
    }
    return true;
}


uint8_t DartfleetGame::volleySizeFor(uint8_t attackerIdx) const
{
    switch(m_volleySize)
    {
        case VolleySize::Salvo:
        {
            // Number of the attacker's own ships still afloat. Floor at 1
            // so a defeated team always gets at least one dart per turn —
            // even though that floor case shouldn't actually happen
            // (game ends before any team hits zero ships).
            uint8_t alive = 0;
            for(const auto& s : m_teams[attackerIdx].ships)
            {
                if(!s.sunk) alive++;
            }
            return alive == 0 ? 1 : alive;
        }
        case VolleySize::Three: return 3;
        case VolleySize::Two:   return 2;
        case VolleySize::One:   return 1;
    }
    return 1;
}


// ============================================================================
// Coordinate helpers
// ============================================================================

float DartfleetGame::boardCenterX(uint8_t teamIdx) const
{
    return (teamIdx == 0) ? BOARD_LEFT_X : BOARD_RIGHT_X;
}


void DartfleetGame::polarToBoardPixels(uint8_t teamIdx, float angle, float r,
                                       float& outX, float& outY) const
{
    float radPx = BOARD_PIXEL_R * r;
    float a     = angle * static_cast<float>(M_PI) / 180.0f;
    outX = boardCenterX(teamIdx) + std::cos(a) * radPx;
    outY = BOARDS_Y               + std::sin(a) * radPx;
}


const std::string& DartfleetGame::teamName(uint8_t teamIdx) const
{
    return m_teamNames[teamIdx];
}


// ============================================================================
// Rendering — top strip
// ============================================================================

void DartfleetGame::renderTopStrip()
{
    const UI::Canvas ui{getFrameId(), m_fontId, Z_TOP_STRIP};
    const UI::Canvas large{getFrameId(), m_largeFontId, Z_TOP_STRIP};
    const bool placing = m_phase == DartfleetPhase::PlacementTeam0 || m_phase == DartfleetPhase::PlacementTeam1;
    const bool final = showingResults();
    const int active = placing ? placingTeamFromPhase(m_phase) : m_attackingTeam;
    ui.box(0, 0, 1920, 136, Palette::BG_PANEL);
    large.text(final ? teamName(m_winnerTeamIdx) : "Dartfleet", 960, 55, 380, .54f,
               final ? Palette::WARNING : Palette::TEXT, UI::Align::Center);
    ui.text(final ? "MATCH WINNER" : placing ? "FLEET SETUP" : "BATTLE RADAR", 960, 105, 360, .9f,
            final ? Palette::WARNING : Palette::SELECT, UI::Align::Center);
    for(int i = 0; i < 2; ++i)
    {
        if(placing && active != i) continue;
        const float cx = boardCenterX(i);
        const bool current = !final && active == i;
        large.text(m_teamNames[i], cx, 54, 447, .55f, current ? Palette::SELECT : Palette::TEXT, UI::Align::Center);
        ui.text(final ? "Shots at " + teamName(1-i) + "'s fleet" :
                placing ? "Placing ships" : current ? "Attacking" : "Defending",
                cx, 104, 395, .97f, Palette::TEXT_DIM, UI::Align::Center);
        if(placing) continue;
        int sunk = 0, hits = 0;
        for(const auto& ship : m_teams[1-i].ships)
        {
            if(ship.sunk) ++sunk;
            for(const auto& cell : ship.cells) if(cell.hit) ++hits;
        }
        const float x = cx - 270;
        ui.text("HITS", x, 824, 105, .86f, Palette::TEXT_DIM);
        ui.text(std::to_string(hits) + " / 9", x + 75, 824, 105, 1.1f);
        ui.text("SHIPS SUNK", x + 245, 824, 160, .86f, Palette::TEXT_DIM);
        ui.text(std::to_string(sunk) + " / 3", x + 405, 824, 130, 1.1f, Palette::WARNING);
    }
    if(placing)
    {
        const float x = boardCenterX(1-active) - 300;
        ui.text("YOUR FLEET", x, 246, 550, 1, Palette::SELECT);
        for(int i = 0; i < NUM_SHIPS; ++i)
        {
            const float y = 293 + i * 101;
            const bool selected = i == m_activeShipIdx;
            ui.row(x, y, 600, 88, selected);
            const auto size = SHIP_SIZES[i];
            renderRadarImage(m_hulls[size-2], x + 115, y + 44, 46*size, 46, Z_TOP_STRIP+1);
            ui.text(SHIP_CLASSES[size-2], x+232, y+44, 151, .86f, Palette::TEXT_DIM);
            ui.text(i < m_activeShipIdx ? "Placed" : selected ? "Positioning" : "Waiting",
                    x + 574, y + 44, 178, .94f, Palette::TEXT, UI::Align::Right);
        }
        ui.text(m_activeShipIdx == NUM_SHIPS ? "Finish placement to lock in your fleet." :
                "Confirm each ship inside the double ring.", x, 660, 615, .98f, Palette::TEXT_DIM);
    }
}

// ============================================================================
// Rendering — board overlays (ships, hits, misses)
// ============================================================================

void DartfleetGame::renderBoardOverlays(uint8_t boardSideIdx)
{
    const bool placing = m_phase == DartfleetPhase::PlacementTeam0 || m_phase == DartfleetPhase::PlacementTeam1;
    const bool final = showingResults();
    const uint8_t shipsOwnerIdx = placing ? boardSideIdx : 1 - boardSideIdx;
    const float xShift = boardCenterX(boardSideIdx) - boardCenterX(shipsOwnerIdx);
    auto& st = m_teams[shipsOwnerIdx];

    for(uint8_t shipIdx = 0; shipIdx < st.ships.size(); shipIdx++)
    {
        auto& ship = st.ships[shipIdx];
        if(ship.sunk || final)
        {
            renderRevealedHull(ship, xShift);
            if(!ship.revealedHull) // Renderer without target texture support.
                renderShipOutline(ship, COLOR_DIM, Z_SHIP_HULL - 1, false, xShift);
        }
        else if(placing)
        {
            // Placement view: draw ship outlines for the placing team.
            bool isActive  = (shipIdx == m_activeShipIdx);
            bool isInvalid = isActive && !isShipPlacementValid(shipsOwnerIdx, shipIdx);
            Color c;
            if(isInvalid)        c = COLOR_INVALID;
            else if(isActive)    c = m_pulseOn ? COLOR_VALID : Color{ 80, 160, 80 };
            else                 c = (shipsOwnerIdx == 0) ? COLOR_TEAM0 : COLOR_TEAM1;
            renderShipOutline(ship, c, Z_PLACEMENT, /*filled*/ isActive, xShift);
        }
    }

    // The cached hull already includes its circular contacts.
    for(const auto& ship : st.ships)
    {
        if(ship.revealedHull) continue;
        for(uint8_t c = 0; c < ship.cells.size(); c++)
        {
            if(!ship.cells[c].hit) continue;
            float wx, wy;
            shipCellWorldCenter(ship, c, wx, wy);

            const float diameter = ship.cellSize;
            if(m_hitMarker != INVALID_IMAGE_ID)
                renderRadarImage(m_hitMarker, wx+xShift, wy, diameter, diameter, Z_HIT_CIRCLE);
            else
            {
                auto circle = std::make_shared<RenderShape>();
                circle->m_type = ShapeType::Circle;
                circle->m_color = COLOR_HIT_ORANGE;
                circle->m_x = wx+xShift;
                circle->m_y = wy;
                circle->m_z = Z_HIT_CIRCLE;
                circle->m_width = circle->m_height = diameter;
                renderQueueAdd(getFrameId(), circle);
            }
        }
    }

    for(const auto& miss : st.misses)
    {
        renderRadarImage(m_missMarker, miss.x + xShift, miss.y, 2 * SHOT_RADIUS, 2 * SHOT_RADIUS, Z_MISS_RING);
        if(miss.splashLeft > 0)
            FleetImpact::enqueue(getFrameId(), miss.x + xShift, miss.y, 2 * SHOT_RADIUS,
                                 FleetImpact::duration - miss.splashLeft, FleetImpact::Kind::Splash);
    }

    // Queue effects last so every blast draws over its own marker and deck.
    for(const auto& ship : st.ships)
        for(uint8_t i = 0; i < ship.cells.size(); ++i)
        {
            const auto& cell = ship.cells[i];
            if(cell.impactLeft <= 0) continue;
            float x, y;
            shipCellWorldCenter(ship, i, x, y);
            FleetImpact::enqueue(getFrameId(), x+xShift, y, ship.cellSize * (ship.sunk ? .83f : 1.f),
                                 FleetImpact::duration - cell.impactLeft);
        }
}


void DartfleetGame::renderShipOutline(const DartfleetShip& s, Color edgeColor,
                                      uint32_t z, bool filled, float xShift)
{
    FrameID fid = getFrameId();

    // Each cell is rendered as two stacked rotated rectangles: an outer one
    // in the edge color, and a slightly smaller inner one in a fill color.
    // The visible difference forms a clean rotated border.
    Color fillColor;
    if(filled)
    {
        fillColor = { static_cast<uint8_t>(edgeColor.r / 3),
                      static_cast<uint8_t>(edgeColor.g / 3),
                      static_cast<uint8_t>(edgeColor.b / 3) };
    }
    else
    {
        fillColor = { static_cast<uint8_t>(edgeColor.r / 5),
                      static_cast<uint8_t>(edgeColor.g / 5),
                      static_cast<uint8_t>(edgeColor.b / 5) };
    }

    constexpr float BORDER_PX = 3.0f;

    for(uint8_t c = 0; c < s.cells.size(); c++)
    {
        float wx, wy;
        shipCellWorldCenter(s, c, wx, wy);
        wx += xShift;

        float outerHalf = s.cellSize * 0.5f;
        auto outer = std::make_shared<RenderShape>();
        outer->m_type     = ShapeType::Box;
        outer->m_color    = edgeColor;
        outer->m_x        = wx - outerHalf;
        outer->m_y        = wy - outerHalf;
        outer->m_width    = s.cellSize;
        outer->m_height   = s.cellSize;
        outer->m_rotation = s.rotation;
        outer->m_z        = z;
        renderQueueAdd(fid, outer);

        float innerSide = s.cellSize - BORDER_PX * 2.0f;
        float innerHalf = innerSide * 0.5f;
        auto inner = std::make_shared<RenderShape>();
        inner->m_type     = ShapeType::Box;
        inner->m_color    = fillColor;
        inner->m_x        = wx - innerHalf;
        inner->m_y        = wy - innerHalf;
        inner->m_width    = innerSide;
        inner->m_height   = innerSide;
        inner->m_rotation = s.rotation;
        inner->m_z        = z + 1;
        renderQueueAdd(fid, inner);
    }
}


void DartfleetGame::renderRadarImage(ImageID id, float cx, float cy, float width, float height,
                                     uint32_t layer)
{
    if(id == INVALID_IMAGE_ID) return;
    auto image = std::make_shared<RenderImage>();
    image->m_imageId = id;
    image->m_width = width;
    image->m_height = height;
    image->m_x = cx - width * .5f;
    image->m_y = cy - height * .5f;
    image->m_z = layer;
    renderQueueAdd(getFrameId(), image);
}


void DartfleetGame::renderRevealedHull(DartfleetShip& ship, float xShift)
{
    const auto frame = getFrameId();
    if(!ship.revealedHull)
    {
        // Cache the hull and its final hits together. Explosions stay on a
        // separate layer so they can animate without redrawing the hull.
        auto* renderer = getFrameRenderer(frame);
        auto* hull = getImageTexture(frame, m_hulls[ship.size-2]);
        auto* marker = getImageTexture(frame, m_hitMarker);
        if(!hull || !marker) return;
        const float h = ship.cellSize, w = h * ship.size;
        const float c = std::abs(std::cos(ship.rotation)), s = std::abs(std::sin(ship.rotation));
        const int width = 2 + static_cast<int>(std::ceil(w*c + h*s));
        const int height = 2 + static_cast<int>(std::ceil(w*s + h*c));
        auto* previous = SDL_GetRenderTarget(renderer);
        std::shared_ptr<SDL_Texture> target(
            SDL_CreateTexture(renderer, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_TARGET, width, height),
            SDL_DestroyTexture);
        if(!target || !SDL_SetTextureBlendMode(target.get(), SDL_BLENDMODE_BLEND) ||
           !SDL_SetRenderTarget(renderer, target.get())) return;

        const float cx = width*.5f, cy = height*.5f;
        const SDL_FRect bounds{cx - w*.5f, cy - h*.5f, w, h};
        SDL_SetRenderDrawColor(renderer, 0, 0, 0, 0);
        bool ok = SDL_RenderClear(renderer) &&
                  SDL_RenderTextureRotated(renderer, hull, nullptr, &bounds,
                                           ship.rotation * 180.0 / M_PI, nullptr, SDL_FLIP_NONE);
        const float d = h * .43f;
        for(uint8_t i = 0; i < ship.size && ok; ++i)
        {
            if(!ship.cells[i].hit) continue;
            float x, y;
            shipCellWorldCenter(ship, i, x, y);
            const SDL_FRect dot{cx + x - ship.centerX - d*.5f, cy + y - ship.centerY - d*.5f, d, d};
            ok = SDL_RenderTexture(renderer, marker, nullptr, &dot);
        }
        SDL_SetRenderTarget(renderer, previous);
        if(!ok) return;
        ship.revealedHull = std::move(target);
    }

    auto sprite = std::make_shared<RenderCachedTexture>();
    sprite->m_texture = ship.revealedHull.get();
    sprite->m_width = ship.revealedHull->w;
    sprite->m_height = ship.revealedHull->h;
    sprite->m_x = ship.centerX + xShift - sprite->m_width * .5f;
    sprite->m_y = ship.centerY - sprite->m_height * .5f;
    sprite->m_z = Z_SHIP_HULL;
    renderQueueAdd(frame, sprite);
}


void DartfleetGame::renderActiveSideHighlight()
{
    FrameID fid = getFrameId();
    Color   c   = Palette::SELECT;

    constexpr float BAR_W   = 8.0f;
    constexpr float TOP_Y   = 0.0f;
    constexpr float BOTTOM  = 920.0f;  // stop just above the status bar at y=930
    float           barX    = (m_attackingTeam == 0) ? 0.0f : 1920.0f - BAR_W;

    auto bar = std::make_shared<RenderShape>();
    bar->m_type   = ShapeType::Box;
    bar->m_color  = c;
    bar->m_x      = barX;
    bar->m_y      = TOP_Y;
    bar->m_z      = Z_TOP_STRIP + 5;
    bar->m_width  = BAR_W;
    bar->m_height = BOTTOM - TOP_Y;
    renderQueueAdd(fid, bar);
}


// ============================================================================
// Rendering — input hints
// ============================================================================

void DartfleetGame::renderPlacementHints()
{
    // Use the W icon (kbd) / left stick (gamepad) to represent move; D-pad
    // also works on the gamepad side. Q/E and LB/RB advertise both rotation
    // directions explicitly.
    std::vector<InputHint> hints = {
        { SDLK_W,         GAMEPAD_ICON_LEFT_STICK,           "WASD / stick - move ship" },
        { SDLK_Q,         SDL_GAMEPAD_BUTTON_LEFT_SHOULDER,  "rotate left"              },
        { SDLK_E,         SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, "rotate right"             },
        { SDLK_RETURN,    SDL_GAMEPAD_BUTTON_SOUTH,          "confirm ship"             },
        { SDLK_BACKSPACE, SDL_GAMEPAD_BUTTON_EAST,           "undo last"                },
        { SDLK_SPACE,     SDL_GAMEPAD_BUTTON_NORTH,          "finish placement"         },
    };
    m_inputHints.render(getFrameId(), m_fontId, 30.0f, HINTS_Y, Z_HINTS, hints);
}


void DartfleetGame::renderGameOverHints()
{
    std::vector<InputHint> hints = {
        { SDLK_UP,     SDL_GAMEPAD_BUTTON_DPAD_UP,    "select"  },
        { SDLK_RETURN, SDL_GAMEPAD_BUTTON_SOUTH,      "confirm" },
    };
    m_inputHints.render(getFrameId(), m_fontId, 1350, 936,
                        GameLayout::OVERLAY_Z + 5, hints);
}


// ============================================================================
// Rendering — overlays (no peek, banners, game over)
// ============================================================================

void DartfleetGame::renderNoPeekOverlay(uint8_t teamLeavingIdx)
{
    FrameID fid = getFrameId();

    // Hide both boards during handoff.
    auto bg = std::make_shared<RenderShape>();
    bg->m_type   = ShapeType::Box;
    bg->m_color  = Palette::BG;
    bg->m_x      = 0.0f;
    bg->m_y      = 0.0f;
    bg->m_z      = Z_NO_PEEK;
    bg->m_width  = 1920.0f;
    bg->m_height = 1080.0f;
    renderQueueAdd(fid, bg);

    uint8_t placingTeamIdx = (teamLeavingIdx == 0) ? 1 : 0;
    Color   placingColor   = (placingTeamIdx == 0) ? COLOR_TEAM0 : COLOR_TEAM1;

    std::string nameHeading  = m_teamNames[placingTeamIdx];
    std::string callToAction = "Place Your Battleships";
    std::string noPeekLine   = m_teamNames[teamLeavingIdx] + ", no peeking!";
    std::string prompt       = "Press any button to begin.";

    auto centeredText = [&](const std::string& s, float y, float scale, Color c, FontID f) {
        TTF_Font* font = getFont(f);
        int w = 0, h = 0;
        if(font) TTF_GetStringSize(font, s.c_str(), 0, &w, &h);

        auto txt = std::make_shared<RenderText>();
        txt->m_text     = s;
        txt->m_color    = c;
        txt->m_fontId   = f;
        txt->m_rotation = 0.0f;
        txt->m_scaleX   = scale;
        txt->m_scaleY   = scale;
        txt->m_x        = 960.0f - static_cast<float>(w) * 0.5f * scale;
        txt->m_y        = y;
        txt->m_z        = Z_NO_PEEK + 1;
        renderQueueAdd(fid, txt);
    };

    // Largest: the placing team's name.
    centeredText(nameHeading,  300.0f, 1.0f,  placingColor, m_largeFontId);
    // Big: the call to action (large font, slightly smaller scale).
    centeredText(callToAction, 470.0f, 0.7f,  COLOR_WHITE,  m_largeFontId);
    // Small: the no-peeking line and the input prompt.
    centeredText(noPeekLine,   620.0f, 1.0f,  COLOR_DIM,    m_fontId);
    centeredText(prompt,       700.0f, 0.85f, COLOR_DIM,    m_fontId);
}


void DartfleetGame::renderConfigError()
{
    FrameID fid = getFrameId();

    auto bg = std::make_shared<RenderShape>();
    bg->m_type   = ShapeType::Box;
    bg->m_color  = Palette::BG;
    bg->m_x      = 0.0f;
    bg->m_y      = 0.0f;
    bg->m_z      = Z_NO_PEEK;
    bg->m_width  = 1920.0f;
    bg->m_height = 1080.0f;
    renderQueueAdd(fid, bg);

    auto centeredText = [&](const std::string& s, float y, float scale, Color c, FontID f) {
        TTF_Font* font = getFont(f);
        int w = 0, h = 0;
        if(font) TTF_GetStringSize(font, s.c_str(), 0, &w, &h);

        auto txt = std::make_shared<RenderText>();
        txt->m_text     = s;
        txt->m_color    = c;
        txt->m_fontId   = f;
        txt->m_rotation = 0.0f;
        txt->m_scaleX   = scale;
        txt->m_scaleY   = scale;
        txt->m_x        = 960.0f - static_cast<float>(w) * 0.5f * scale;
        txt->m_y        = y;
        txt->m_z        = Z_NO_PEEK + 1;
        renderQueueAdd(fid, txt);
    };

    centeredText("Configuration Error",      380.0f, 0.6f,  COLOR_INVALID, m_largeFontId);
    centeredText(m_configErrorMsg,           520.0f, 1.0f,  COLOR_WHITE,   m_fontId);
    centeredText("Press any button to return to the menu.",
                                              600.0f, 0.85f, COLOR_DIM,    m_fontId);
}


void DartfleetGame::renderFirstTeamRevealBanner()
{
    Color color = (m_attackingTeam == 0) ? COLOR_TEAM0 : COLOR_TEAM1;
    renderAnnouncementBanner(getFrameId(), m_largeFontId,
                             teamName(m_attackingTeam),
                             "FIRES FIRST!",
                             color);
}


bool DartfleetGame::showingFinalImpact() const
{
    // Scoring ends immediately. Leave the radar visible through the final blast.
    return m_phase == DartfleetPhase::GameOver && m_shipSunkTimer > SHIP_SUNK_BANNER_SECS - 1.3f;
}


bool DartfleetGame::showingResults() const
{
    return m_phase == DartfleetPhase::GameOver && !showingFinalImpact();
}


void DartfleetGame::renderShipSunkBanner()
{
    const auto& ship = m_teams[m_lastSunkTeamIdx].ships[m_lastSunkShipIdx];
    const UI::Canvas ui{getFrameId(), m_fontId, GameLayout::OVERLAY_Z};
    ui.box(851, 365, 218, 202, Palette::BG_PANEL);
    ui.box(851, 365, 218, 5, COLOR_HIT_ORANGE);
    ui.text(teamName(m_lastSunkTeamIdx), 960, 399, 190, .86f, Palette::TEXT_DIM, UI::Align::Center);
    renderRadarImage(m_hulls[ship.size-2], 960, 450, 45*ship.size, 45, GameLayout::OVERLAY_Z+1);
    ui.text(SHIP_CLASSES[ship.size-2], 960, 497, 190, .96f, Palette::TEXT, UI::Align::Center);
    ui.text("SUNK", 960, 536, 190, 1.23f, COLOR_HIT_ORANGE, UI::Align::Center);
}


void DartfleetGame::renderGameOver()
{
    const UI::Canvas ui{getFrameId(), m_fontId, GameLayout::OVERLAY_Z};
    ui.box(0, 864, 1920, 216, Palette::BG_PANEL);
    ui.box(0, 864, 1920, 3, Palette::LINE);
    renderRadarImage(m_hitMarker, 294, 962, 36, 36, ui.layer + 1);
    ui.text("Hit", 326, 962, 100);
    renderRadarImage(m_missMarker, 440, 962, 2 * SHOT_RADIUS, 2 * SHOT_RADIUS, ui.layer + 1);
    ui.text("Miss radius", 472, 962, 200);
    for(int i = 0; i < 2; ++i)
    {
        const bool selected = i == m_gameOverCursor;
        const float y = 886 + 84 * i;
        ui.box(742, y, 436, 72, selected ? Palette::SELECT : Palette::BG_RAISED);
        ui.text(i ? "Main menu" : "Play again", 960, y + 36, 400, 1.15f,
                selected ? Palette::BG : Palette::TEXT, UI::Align::Center);
    }
}
