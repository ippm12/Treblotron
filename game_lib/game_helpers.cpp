/**
 * game_helpers.cpp
 *
 * Shared helper functions for dart games.
 */

#include "game_lib/game_helpers.hpp"
#include "game_lib/ui.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/components/render_text.hpp"
#include "dart/dart_board_geometry.hpp"
#include "frame/render_queue.hpp"
#include "players/players.hpp"

#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <algorithm>
#include <cmath>
#include <memory>


// ============================================================================
// Game-over overlay
// ============================================================================

void renderGameOverOverlay(FrameID frameId, FontID largeFontId, FontID fontId,
                           const std::string& winnerName, uint8_t menuCursor)
{
    const UI::Canvas ui{frameId, fontId, GameLayout::OVERLAY_Z};
    const UI::Canvas large{frameId, largeFontId, GameLayout::OVERLAY_Z};
    ui.box(470, 180, 980, 570, Palette::BG_PANEL);
    ui.box(470, 180, 980, 7, Palette::WARNING);
    ui.text("MATCH WINNER", 960, 270, 820, 1, Palette::WARNING, UI::Align::Center);
    large.text(winnerName, 960, 372, 870, 1.04f, Palette::TEXT, UI::Align::Center);
    for(int i = 0; i < 2; ++i)
    {
        const float y = 492 + 100 * i;
        const bool selected = i == menuCursor;
        ui.box(665, y, 590, 80, selected ? Palette::SELECT : Palette::BG_RAISED);
        ui.text(i ? "Main menu" : "Play again", 960, y + 40, 520, 1.18f,
                selected ? Palette::BG : Palette::TEXT, UI::Align::Center);
    }
}

GameOverAction handleGameOverKey(uint32_t keycode, uint8_t& cursor)
{
    switch(keycode)
    {
        case SDLK_UP:
        case SDLK_DOWN:
            cursor = (cursor == 0) ? 1 : 0;
            return GameOverAction::None;

        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            return (cursor == 0) ? GameOverAction::Restart : GameOverAction::MainMenu;

        default:
            return GameOverAction::None;
    }
}


GameOverAction handleGameOverGamepad(uint8_t button, uint8_t& cursor)
{
    switch(button)
    {
        case SDL_GAMEPAD_BUTTON_DPAD_UP:
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
            cursor = (cursor == 0) ? 1 : 0;
            return GameOverAction::None;

        case SDL_GAMEPAD_BUTTON_SOUTH:
            return (cursor == 0) ? GameOverAction::Restart : GameOverAction::MainMenu;

        default:
            return GameOverAction::None;
    }
}


// ============================================================================
// Scoreboard panel
// ============================================================================

void renderScoreboardPanel(FrameID frameId, FontID fontId,
                           const std::vector<ScoreboardEntry>& entries,
                           uint8_t currentPlayerIndex, const char* metric)
{
    const UI::Canvas ui{frameId, fontId, GameLayout::SIDEBAR_Z};
    constexpr float x = GameLayout::RIGHT_PANEL_X + 22;
    constexpr float w = GameLayout::RIGHT_PANEL_W - 22;
    constexpr float right = x + w - 22;
    ui.text("SCOREBOARD", x + 20, 71, 246, .9f, Palette::TEXT_DIM);
    ui.text(metric, right, 71, 155, .82f, Palette::SELECT, UI::Align::Right);
    ui.box(x, 105, w, 2, Palette::LINE);
    for(size_t i = 0; i < entries.size(); ++i)
    {
        const auto& e = entries[i];
        const float y = GameLayout::SCORE_TOP_Y + i * GameLayout::SCORE_ROW_H;
        const bool active = i == currentPlayerIndex;
        ui.row(x, y, w, 99, active);
        const float inset = e.marker ? 58.f : 22.f;
        if(e.marker)
        {
            auto dot = std::make_shared<RenderShape>();
            dot->m_type = ShapeType::Circle;
            dot->m_x = x + 31;
            dot->m_y = y + 49;
            dot->m_z = GameLayout::SIDEBAR_Z + 1;
            dot->m_width = dot->m_height = 21;
            dot->m_color = *e.marker;
            renderQueueAdd(frameId, dot);
        }
        ui.text(e.name, x + inset, y + (e.detailText.empty() ? 49 : 32), 294 - inset, 1.15f,
                active ? Palette::TEXT : Palette::TEXT_DIM);
        ui.text(e.value, right, y + 49, 132, 1.65f, e.valueColor, UI::Align::Right);
        ui.text(e.detailText, x + inset, y + 73, 294 - inset, .81f, active ? Palette::SELECT : e.detailColor);
    }
}

void renderAnnouncementBanner(FrameID frameId, FontID largeFontId,
                               const std::string& heading, const std::string& message, Color messageColor)
{
    const UI::Canvas ui{frameId, largeFontId, GameLayout::OVERLAY_Z};
    ui.box(520, 331, 880, 208, Palette::BG_PANEL);
    ui.box(520, 331, 880, 6, messageColor);
    ui.text(heading, 960, 390, 810, .46f, Palette::TEXT, UI::Align::Center);
    ui.text(message, 960, 470, 810, .8f, messageColor, UI::Align::Center);
}


// ============================================================================
// Blink helper
// ============================================================================

bool updateBlink(float deltaTime, float& blinkTimer, bool& blinkOn, float blinkPeriod)
{
    blinkTimer += deltaTime;
    if(blinkTimer >= blinkPeriod * 0.5f)
    {
        blinkTimer = 0.0f;
        blinkOn = !blinkOn;
        return true;
    }
    return false;
}


// ============================================================================
// Hit markers
// ============================================================================

static constexpr float  HIT_MARKER_DIAMETER = 12.0f;
static constexpr Color  HIT_MARKER_COLOR    = {160, 60, 220};
static constexpr uint32_t HIT_MARKER_Z      = 10; // Above board segments and labels

void renderHitMarkers(FrameID frameId,
                      const std::vector<DartPosition>& positions,
                      float boardCenterX, float boardCenterY, float boardScale)
{
    float scaledRadius = DartBoardGeometry::BASE_RADIUS * boardScale;

    for(const auto& pos : positions)
    {
        float angleRad = pos.angle * (3.14159265f / 180.0f);
        float px = boardCenterX + std::cos(angleRad) * pos.normalizedRadius * scaledRadius;
        float py = boardCenterY + std::sin(angleRad) * pos.normalizedRadius * scaledRadius;

        auto marker = std::make_shared<RenderShape>();
        marker->m_type   = ShapeType::Circle;
        marker->m_color  = HIT_MARKER_COLOR;
        marker->m_x      = px;
        marker->m_y      = py;
        marker->m_z      = HIT_MARKER_Z;
        marker->m_width  = HIT_MARKER_DIAMETER;
        marker->m_height = HIT_MARKER_DIAMETER;
        renderQueueAdd(frameId, marker);
    }
}


// ============================================================================
// Bar info builder
// ============================================================================

// ============================================================================
// Team-based player ordering
// ============================================================================

std::vector<uint8_t> buildInterleavedPlayerOrder()
{
    uint8_t playerCount = getPlayerCount();
    uint8_t teamCount = getTeamCount();

    // No teams: sequential order
    if(teamCount == 0)
    {
        std::vector<uint8_t> order(playerCount);
        for(uint8_t i = 0; i < playerCount; i++)
        {
            order[i] = i;
        }
        return order;
    }

    // Collect player indices per team
    std::vector<std::vector<uint8_t>> teamPlayers;
    for(uint8_t t = 0; t < teamCount; t++)
    {
        TeamID tid = getTeamByIndex(t);
        teamPlayers.push_back(getPlayerIndicesForTeam(tid));
    }

    // Round-robin interleave across teams
    std::vector<uint8_t> order;
    order.reserve(playerCount);
    bool placed = true;
    for(size_t round = 0; placed; round++)
    {
        placed = false;
        for(size_t t = 0; t < teamPlayers.size(); t++)
        {
            if(round < teamPlayers[t].size())
            {
                order.push_back(teamPlayers[t][round]);
                placed = true;
            }
        }
    }

    return order;
}


uint8_t advanceInterleavedPlayer(uint8_t currentOrderPosition,
                                  const std::vector<uint8_t>& order)
{
    if(order.empty()) return 0;
    return static_cast<uint8_t>((currentOrderPosition + 1) % order.size());
}


// ============================================================================
// Bar info builder
// ============================================================================

// ============================================================================
// Team turn tracker
// ============================================================================

void TeamTurnTracker::init(uint8_t startingTeam)
{
    m_teams.clear();

    uint8_t tc = getTeamCount();
    m_currentTeam = startingTeam < tc ? startingTeam : 0;
    for(uint8_t t = 0; t < tc; t++)
    {
        TeamID tid = getTeamByIndex(t);
        TeamRoster roster;
        roster.teamId = tid;
        roster.playerIndices = getPlayerIndicesForTeam(tid);
        roster.nextThrower = 0;
        m_teams.push_back(std::move(roster));
    }
}


uint8_t TeamTurnTracker::teamCount() const
{
    return static_cast<uint8_t>(m_teams.size());
}


uint8_t TeamTurnTracker::currentTeam() const
{
    return m_currentTeam;
}


uint8_t TeamTurnTracker::currentPlayerIndex() const
{
    if(m_teams.empty()) return 0;
    const auto& roster = m_teams[m_currentTeam];
    return roster.playerIndices[roster.nextThrower];
}


const std::string& TeamTurnTracker::teamName(uint8_t teamIndex) const
{
    static const std::string empty;
    if(teamIndex >= m_teams.size()) return empty;
    return getTeamName(m_teams[teamIndex].teamId);
}


void TeamTurnTracker::advance()
{
    if(m_teams.empty()) return;

    // Only the outgoing team used a thrower. Every team starts at slot 0.
    auto& roster = m_teams[m_currentTeam];
    if(!roster.playerIndices.empty())
    {
        roster.nextThrower = (roster.nextThrower + 1) % static_cast<uint8_t>(roster.playerIndices.size());
    }
    m_currentTeam = (m_currentTeam + 1) % static_cast<uint8_t>(m_teams.size());
}


// ============================================================================
// Bar info builder
// ============================================================================

GameBarInfo makeBarInfo(bool gameOver, bool waitingForCollect,
                        uint8_t playerIndex, uint8_t throwsRemaining,
                        const std::string& statusText)
{
    GameBarInfo info;

    if(gameOver)
    {
        info.state = GameState::Blank;
        return info;
    }

    if(waitingForCollect)
    {
        info.state = GameState::CollectDarts;
        info.playerName = getPlayerName(getPlayerByIndex(playerIndex));
        info.throwsRemaining = 0;
        info.statusText = "Collect Darts";
        return info;
    }

    info.state = GameState::PlayerTurn;
    info.playerName = getPlayerName(getPlayerByIndex(playerIndex));
    info.throwsRemaining = throwsRemaining;
    info.statusText = statusText;
    return info;
}
