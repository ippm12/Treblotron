/**
 * cricket.cpp
 *
 * Cricket game implementation.
 */

#include "cricket.hpp"
#include "game_lib/high_scores.hpp"
#include "game_lib/ui.hpp"
#include "dart/dart_defs.hpp"
#include "dart/dart_detection.hpp"
#include "frame/render_queue.hpp"
#include "game_lib/game_manager.hpp"
#include "game_lib/palette.hpp"
#include "game_lib/game_helpers.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/components/render_text.hpp"
#include "games/main_menu.hpp"
#include "players/players.hpp"

#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3_ttf/SDL_ttf.h>

#include <algorithm>
#include <random>


static constexpr float  FONT_SIZE       = 30.0f;
static constexpr float  LARGE_FONT_SIZE = 96.0f;

// Board segment colors for Cricket states
static constexpr Color COLOR_CLOSED     = Palette::TEAM0;    // current player closed
static constexpr Color COLOR_THREATENED = Palette::TEAM1;    // opponent closed, player has not
static constexpr Color COLOR_HIT_FLASH  = {255, 255, 200};  // Dart hit flash (yellow)


CricketGame::CricketGame(CricketScoring scoring, bool randomNumbers, bool teamsMode, GameAudioOptions audio)
    : Game("Cricket")
    , m_audio(audio)
    , m_scoring(scoring)
    , m_randomNumbers(randomNumbers)
    , m_teamsMode(teamsMode)
    , m_fontId(INVALID_FONT_ID)
    , m_largeFontId(INVALID_FONT_ID)
    , m_board()
{
}


Status CricketGame::init(FrameID frameId)
{
    m_frameId = frameId;

    m_fontId = loadFont("assets/fonts/Roboto-Regular.ttf", FONT_SIZE);
    if(m_fontId == INVALID_FONT_ID)
    {
        return STATUS_ERROR_GENERIC;
    }

    m_largeFontId = loadFont("assets/fonts/Roboto-Regular.ttf", LARGE_FONT_SIZE);
    if(m_largeFontId == INVALID_FONT_ID)
    {
        return STATUS_ERROR_GENERIC;
    }

    m_board = DartBoard::create(m_world, GameLayout::BOARD_CENTER_X, GameLayout::BOARD_CENTER_Y,
                                GameLayout::BOARD_SCALE, m_fontId);

    // Set up target numbers
    if(m_randomNumbers)
    {
        std::random_device rd;
        std::mt19937 gen(rd());
        std::vector<uint8_t> pool;
        for(uint8_t i = 1; i <= 20; i++) pool.push_back(i);
        std::shuffle(pool.begin(), pool.end(), gen);
        for(int i = 0; i < 6; i++) m_targets[i] = pool[i];
        // Sort descending for display
        std::sort(m_targets, m_targets + 6, std::greater<uint8_t>());
        m_targets[6] = 0; // Bull always last
    }
    else
    {
        // Standard: 20, 19, 18, 17, 16, 15, Bull
        m_targets[0] = 20;
        m_targets[1] = 19;
        m_targets[2] = 18;
        m_targets[3] = 17;
        m_targets[4] = 16;
        m_targets[5] = 15;
        m_targets[6] = 0; // Bull
    }

    // Initialize teams mode if enabled and teams exist
    if(m_teamsMode && getTeamCount() > 0)
    {
        m_turnTracker.init();
    }
    else
    {
        m_teamsMode = false; // Fall back if no teams configured
    }

    // Initialize per-entity state (teams in teams mode, players otherwise)
    uint8_t entityCount = m_teamsMode ? m_turnTracker.teamCount() : getPlayerCount();
    m_players.resize(entityCount);
    for(auto& p : m_players)
    {
        std::fill(std::begin(p.marks), std::end(p.marks), 0);
        p.score = 0;
        p.darts = 0;
    }

    updateBoardColors();
    if(m_audio.effects) m_effects.load("assets/games/cricket/audio/effects", 6, AudioGroup::Effects);
    if(m_audio.announcer) m_commentator.load("assets/games/cricket/audio/commentator");
    if(m_audio.crowd) m_crowd.load("assets/games/cricket/audio/crowd", 1, AudioGroup::Crowd);

    return STATUS_OK;
}


void CricketGame::playMarks(int target, int previous, int added)
{
    if(previous >= 3) return;
    if(previous + added < 3)
    {
        if(previous == 0) m_effects.playVariant("slash");
        if(previous + added == 2) m_effects.playVariant("cross", 1.0f, previous ? 0.0f : 0.11f);
        return;
    }

    const bool triple = added == 3;
    const bool shut = isNumberClosedByAll(target);
    m_effects.playEffect(triple ? "triple" : "close");
    if(shut) m_effects.playEffect("shut", 0.8f, 0.32f);
    if(m_commentator.queuedSeconds()) return;
    if(shut) m_commentator.playEffect("off", 1.0f, 0.5f);
    else if(triple)
    {
        m_commentator.playEffect(m_secondTreble ? "three" : "treble", 1.0f, 0.28f);
        m_secondTreble = !m_secondTreble;
    }
    else m_commentator.playEffect("closed", 1.0f, 0.35f);
}

int CricketGame::findTargetIndex(uint8_t section) const
{
    for(int i = 0; i < CRICKET_NUM_TARGETS; i++)
    {
        if(m_targets[i] == section) return i;
    }
    return -1;
}


bool CricketGame::isNumberClosedByAll(int targetIdx) const
{
    for(size_t i = 0; i < m_players.size(); i++)
    {
        if(m_players[i].marks[targetIdx] < 3) return false;
    }
    return true;
}


bool CricketGame::anyOpponentClosed(int targetIdx) const
{
    for(size_t i = 0; i < m_players.size(); i++)
    {
        if(i != m_currentPlayerIndex && m_players[i].marks[targetIdx] >= 3)
            return true;
    }
    return false;
}


bool CricketGame::checkWinCondition(uint8_t playerIdx) const
{
    auto& player = m_players[playerIdx];

    // Must have closed all targets
    for(int i = 0; i < CRICKET_NUM_TARGETS; i++)
    {
        if(player.marks[i] < 3) return false;
    }

    switch(m_scoring)
    {
        case CricketScoring::NoScore:
            return true;

        case CricketScoring::Standard:
            // Must have highest (or tied) score
            for(size_t i = 0; i < m_players.size(); i++)
            {
                if(i != playerIdx && m_players[i].score > player.score)
                    return false;
            }
            return true;

        case CricketScoring::CutThroat:
            // Must have lowest (or tied) score
            for(size_t i = 0; i < m_players.size(); i++)
            {
                if(i != playerIdx && m_players[i].score < player.score)
                    return false;
            }
            return true;
    }
    return false;
}


uint16_t CricketGame::getTargetFaceValue(int targetIdx) const
{
    uint8_t section = m_targets[targetIdx];
    return (section == 0) ? 25 : static_cast<uint16_t>(section);
}


void CricketGame::updateBoardColors()
{
    // Start from default board palette
    m_board.unhighlightAll();

    auto& player = m_players[m_currentPlayerIndex];

    for(uint8_t i = 0; i < static_cast<uint8_t>(DartSegment::COUNT); i++)
    {
        DartSegment seg = static_cast<DartSegment>(i);
        uint8_t section = getSegmentSection(seg);
        int targetIdx = findTargetIndex(section);

        if(targetIdx >= 0 && !isNumberClosedByAll(targetIdx))
        {
            if(player.marks[targetIdx] >= 3 && m_blinkOn)
            {
                // Current player closed: blink blue (attacking/scoring position)
                m_board.setSegmentColor(seg, COLOR_CLOSED);
            }
            else if(anyOpponentClosed(targetIdx) && m_blinkOn)
            {
                // Opponent closed, player hasn't: blink orange (under threat)
                m_board.setSegmentColor(seg, COLOR_THREATENED);
            }
            // else: needs closing, no one else has — stays at default board palette
        }
        // else: non-target or closed by all — stays at default board palette
    }
}


void CricketGame::update(float deltaTime)
{
    if(m_gameOver) return;

    auto& player = m_players[m_currentPlayerIndex];

    // Blink active targets on/off
    if(updateBlink(deltaTime, m_blinkTimer, m_blinkOn))
    {
        updateBoardColors();
        // Re-flash target hits on blink-on
        if(m_blinkOn)
        {
            for(auto& hit : m_hitSegments)
            {
                int ti = findTargetIndex(getSegmentSection(hit.segment));
                if(ti < 0) continue;
                // Skip if this dart just closed the target (let blue show)
                if(player.marks[ti] >= 3 && !hit.wasAlreadyClosed) continue;
                m_board.setSegmentColor(hit.segment, COLOR_HIT_FLASH);
            }
        }
    }

    // Drain dart events
    uint32_t landed = consumeDartLandedCount();

    DartPosition pos;
    bool hasPosition = popDartPosition(pos);
    if(landed > 0 && !hasPosition && m_throwsRemaining > 0)
    {
        m_statusText = "Hold";
    }

    while(hasPosition)
    {
        if(m_throwsRemaining == 0)
        {
            hasPosition = popDartPosition(pos);
            continue;
        }

        ++player.darts;
        auto segment = polarToSegment(pos.angle, pos.normalizedRadius);
        if(!segment.has_value())
        {
            // Miss — dart landed outside the scoring area. Consume the
            // throw, record the marker on the surround, no marks awarded.
            m_throwsRemaining--;
            m_statusText = "Waiting for Throw";
            m_hitPositions.push_back(pos);
            if(m_throwsRemaining == 0) m_waitingForCollect = true;
            hasPosition = popDartPosition(pos);
            continue;
        }

        uint8_t section = getSegmentSection(segment.value());
        int targetIdx = findTargetIndex(section);

        m_throwsRemaining--;
        m_statusText = "Waiting for Throw";

        // Track hit — record whether the target was already closed before this dart
        bool alreadyClosed = (targetIdx >= 0 && player.marks[targetIdx] >= 3);
        m_hitSegments.push_back({segment.value(), alreadyClosed});
        m_hitPositions.push_back(pos);
        m_board.setSegmentColor(segment.value(), COLOR_HIT_FLASH);

        if(targetIdx < 0)
        {
            // Not a target number — wasted dart
            if(m_throwsRemaining == 0) m_waitingForCollect = true;
            hasPosition = popDartPosition(pos);
            continue;
        }

        // Determine marks to add
        uint8_t marksToAdd;
        if(section == 0)
        {
            // Bull: outer = 1 mark, inner = 2 marks
            DartRing ring = getSegmentRing(segment.value());
            marksToAdd = (ring == DartRing::InnerBull) ? 2 : 1;
        }
        else
        {
            marksToAdd = getSegmentMultiplier(segment.value());
        }

        // Apply marks
        uint8_t prevMarks = player.marks[targetIdx];
        player.marks[targetIdx] += marksToAdd;
        playMarks(targetIdx, prevMarks, marksToAdd);

        // Track first player to close this target
        if(prevMarks < 3 && player.marks[targetIdx] >= 3 && m_firstToClose[targetIdx] < 0)
        {
            m_firstToClose[targetIdx] = static_cast<int8_t>(m_currentPlayerIndex);
        }

        // Only score if the number was already closed before this dart
        uint8_t scoringHits = (prevMarks >= 3) ? marksToAdd : 0;

        // Apply scoring if number isn't fully closed by all players
        if(scoringHits > 0 && !isNumberClosedByAll(targetIdx))
        {
            uint16_t faceValue = getTargetFaceValue(targetIdx);

            switch(m_scoring)
            {
                case CricketScoring::Standard:
                    player.score += scoringHits * faceValue;
                    m_effects.playVariant("points");
                    break;

                case CricketScoring::CutThroat:
                    m_effects.playEffect("cut");
                    if(scoringHits > 1 && !m_commentator.queuedSeconds())
                        m_commentator.playEffect(scoringHits == 3 ? "sting" : "thanks", 1.0f, 0.32f);
                    for(size_t i = 0; i < m_players.size(); i++)
                    {
                        if(i != m_currentPlayerIndex && m_players[i].marks[targetIdx] < 3)
                        {
                            m_players[i].score += scoringHits * faceValue;
                        }
                    }
                    break;

                case CricketScoring::NoScore:
                    break;
            }
        }

        // Update board colors to reflect new state
        updateBoardColors();
        // Re-flash target hits (skip darts that just closed a target)
        for(auto& hit : m_hitSegments)
        {
            int ti = findTargetIndex(getSegmentSection(hit.segment));
            if(ti < 0) continue;
            if(player.marks[ti] >= 3 && !hit.wasAlreadyClosed) continue;
            m_board.setSegmentColor(hit.segment, COLOR_HIT_FLASH);
        }

        // Check for win — defer game over until darts are collected
        if(checkWinCondition(m_currentPlayerIndex))
        {
            m_throwsRemaining = 0;
            m_waitingForCollect = true;
            break;
        }

        if(m_throwsRemaining == 0)
        {
            m_waitingForCollect = true;
        }

        hasPosition = popDartPosition(pos);
    }
}


void CricketGame::onDartsCollected()
{
    if(m_gameOver) return;
    // A hand at startup or a repeat pickup belongs to no new visit.
    // Detected darts and explicit misses both consume a throw.
    if(m_throwsRemaining == DARTS_PER_VISIT && !m_waitingForCollect) return;

    m_hitSegments.clear();
    m_hitPositions.clear();
    m_blinkTimer = 0.0f;
    m_blinkOn = true;
    m_waitingForCollect = false;

    // Check if current player won
    if(checkWinCondition(m_currentPlayerIndex))
    {
        m_gameOver = true;
        m_commentator.play("win");
        m_crowd.playEffect("victory", 1.0f, m_commentator.queuedSeconds());
        m_winnerIndex = m_currentPlayerIndex;
        m_gameOverCursor = 0;

        std::string mode = m_scoring == CricketScoring::Standard ? "Standard" :
                           m_scoring == CricketScoring::CutThroat ? "Cut-throat" : "No score";
        mode += m_randomNumbers ? "   /   Random" : "   /   15-20 and bull";
        mode += m_teamsMode ? "   /   Teams" : "   /   Individual";
        const auto& name = m_teamsMode ? m_turnTracker.teamName(m_winnerIndex)
                                       : getPlayerName(getPlayerByIndex(m_winnerIndex));
        const auto& winner = m_players[m_winnerIndex];
        std::vector<HighScores::Board> results{
            {HighScores::Metric::CricketDarts, mode, {{name, winner.darts}}}
        };
        if(m_scoring == CricketScoring::Standard)
            results.push_back({HighScores::Metric::CricketPoints, mode, {{name, winner.score}}});
        HighScores::record(results);
        return;
    }

    if(m_teamsMode)
    {
        m_turnTracker.advance();
        m_currentPlayerIndex = m_turnTracker.currentTeam();
    }
    else
    {
        m_currentPlayerIndex = (m_currentPlayerIndex + 1) % getPlayerCount();
    }
    m_throwsRemaining = DARTS_PER_VISIT;
    m_statusText = "Waiting for Throw";

    updateBoardColors();
}


void CricketGame::render()
{
    if(m_gameOver) { renderGameOver(); return; }
    m_board.enqueueRender(getFrameId(), true);
    renderHitMarkers(getFrameId(), m_hitPositions,
                     GameLayout::BOARD_CENTER_X, GameLayout::BOARD_CENTER_Y,
                     GameLayout::BOARD_SCALE);
    renderMarksScoreboard();
    renderPointScores();

    // Show "GAME!" banner while waiting for dart collection after a win
    if(m_waitingForCollect && checkWinCondition(m_currentPlayerIndex))
    {
        std::string winnerName = m_teamsMode
            ? m_turnTracker.teamName(m_currentPlayerIndex)
            : getPlayerName(getPlayerByIndex(m_currentPlayerIndex));
        renderAnnouncementBanner(getFrameId(), m_largeFontId, winnerName, "GAME!");
    }

}


// ============================================================================
// Marks scoreboard (left panel)
// ============================================================================

void CricketGame::renderMarksScoreboard()
{
    const UI::Canvas ui{getFrameId(), m_fontId, GameLayout::SIDEBAR_Z};
    const UI::Canvas large{getFrameId(), m_largeFontId, GameLayout::SIDEBAR_Z};
    const float col = 390.f / std::max<size_t>(1, m_players.size());
    large.text("Cricket", 40, 75, 262, .66f);
    ui.text(m_scoring == CricketScoring::Standard ? "Standard" :
            m_scoring == CricketScoring::CutThroat ? "Cut-throat" : "No score",
            498, 80, 187, .95f, Palette::SELECT, UI::Align::Right);
    ui.box(34, 143, 470, 622, Palette::BG_PANEL);
    ui.box(114 + col * m_currentPlayerIndex, 143, col, 622, Palette::BG_SELECT);
    ui.box(114 + col * m_currentPlayerIndex, 143, col, 5, Palette::SELECT);
    for(size_t i = 0; i < m_players.size(); ++i)
    {
        const auto& name = m_teamsMode ? m_turnTracker.teamName(i) : getPlayerName(getPlayerByIndex(i));
        ui.text(name, 114 + col * (i + .5f), 185, col - 9, .86f,
                i == m_currentPlayerIndex ? Palette::SELECT : Palette::TEXT_DIM, UI::Align::Center);
    }
    for(int t = 0; t < CRICKET_NUM_TARGETS; ++t)
    {
        const float y = 258 + t * 78;
        ui.box(34, y - 39, 470, 1, Palette::LINE);
        ui.text(m_targets[t] ? std::to_string(m_targets[t]) : "Bull", 74, y, 65, 1.1f,
                isNumberClosedByAll(t) ? Palette::TEXT_MUTED : Palette::TEXT, UI::Align::Center);
        for(size_t i = 0; i < m_players.size(); ++i)
        {
            const int marks = m_players[i].marks[t];
            if(!marks) continue;
            const float x = 114 + col * (i + .5f);
            if(marks >= 3)
            {
                const Color color = m_firstToClose[t] == static_cast<int>(i) ? Palette::TEAM0 : Palette::CONFIRM;
                large.text("O", x, y, col - 8, .6f, color, UI::Align::Center);
                ui.text("X", x, y, col - 12, .94f, color, UI::Align::Center);
            }
            else ui.text(marks == 1 ? "/" : "X", x, y, col - 8, 1.26f, Palette::TEXT, UI::Align::Center);
        }
    }
    ui.text("First closed", 45, 817, 194, .85f, Palette::TEAM0);
    ui.text("Also closed", 490, 817, 200, .85f, Palette::CONFIRM, UI::Align::Right);
}


// ============================================================================
// Point scores (right panel)
// ============================================================================

void CricketGame::renderPointScores()
{
    uint8_t entityCount = static_cast<uint8_t>(m_players.size());
    std::vector<ScoreboardEntry> entries;
    entries.reserve(entityCount);

    for(uint8_t i = 0; i < entityCount; i++)
    {
        std::string name = m_teamsMode
            ? m_turnTracker.teamName(i)
            : getPlayerName(getPlayerByIndex(i));

        std::string scoreStr;
        Color scoreColor = Palette::TEXT;

        if(m_scoring == CricketScoring::NoScore)
        {
            uint8_t closed = 0;
            for(int t = 0; t < CRICKET_NUM_TARGETS; t++)
            {
                if(m_players[i].marks[t] >= 3) closed++;
            }
            scoreStr = std::to_string(closed) + "/7";
        }
        else
        {
            scoreStr = std::to_string(m_players[i].score);
            if(m_scoring == CricketScoring::CutThroat && m_players[i].score > 0)
            {
                scoreColor = Palette::INVALID;
            }
        }

        ScoreboardEntry entry{name, scoreStr, scoreColor};
        if(m_scoring != CricketScoring::NoScore)
        {
            int closed = 0;
            for(auto marks : m_players[i].marks) if(marks >= 3) ++closed;
            entry.detailText = std::to_string(closed) + " of 7 closed";
        }
        entries.push_back(entry);
    }

    renderScoreboardPanel(getFrameId(), m_fontId, entries, m_currentPlayerIndex,
                          m_scoring == CricketScoring::NoScore ? "CLOSED" : "POINTS");
}


// ============================================================================
// Lifecycle
// ============================================================================

void CricketGame::shutdown()
{
    m_effects.close();
    m_commentator.close();
    m_crowd.close();
    if(m_largeFontId != INVALID_FONT_ID)
    {
        unloadFont(m_largeFontId);
        m_largeFontId = INVALID_FONT_ID;
    }

    if(m_fontId != INVALID_FONT_ID)
    {
        unloadFont(m_fontId);
        m_fontId = INVALID_FONT_ID;
    }
}


GameBarInfo CricketGame::getBarInfo() const
{
    if(m_teamsMode)
    {
        // Show the actual thrower's name, not the team
        uint8_t throwerIdx = m_turnTracker.currentPlayerIndex();
        return makeBarInfo(m_gameOver, m_waitingForCollect,
                           throwerIdx, m_throwsRemaining, m_statusText);
    }
    return makeBarInfo(m_gameOver, m_waitingForCollect,
                       m_currentPlayerIndex, m_throwsRemaining, m_statusText);
}


uint8_t CricketGame::getMaxPlayers() const
{
    return 6;
}


// ============================================================================
// Input handling (game-over menu only)
// ============================================================================

void CricketGame::onKeyDown(uint32_t keycode)
{
    if(!m_gameOver) return;

    auto action = handleGameOverKey(keycode, m_gameOverCursor);
    if(action == GameOverAction::Restart)       restartCurrentGame();
    else if(action == GameOverAction::MainMenu) loadGame(std::make_shared<MainMenu>());
}


void CricketGame::onGamepadButton(uint8_t button, bool pressed)
{
    if(!pressed || !m_gameOver) return;

    auto action = handleGameOverGamepad(button, m_gameOverCursor);
    if(action == GameOverAction::Restart)       restartCurrentGame();
    else if(action == GameOverAction::MainMenu) loadGame(std::make_shared<MainMenu>());
}


void CricketGame::onMissedThrow()
{
    // Consume one throw without scoring. Same end-of-turn handling as a
    // detected non-scoring dart: the collection handler handles
    // the player rotation once darts are off the board.
    if(m_gameOver || m_waitingForCollect || m_throwsRemaining == 0) return;

    ++m_players[m_currentPlayerIndex].darts;
    m_throwsRemaining--;
    m_statusText = "Waiting for Throw";
    if(m_throwsRemaining == 0) m_waitingForCollect = true;
}


void CricketGame::renderGameOver()
{
    std::string winnerName = m_teamsMode
        ? m_turnTracker.teamName(m_winnerIndex)
        : getPlayerName(getPlayerByIndex(m_winnerIndex));
    renderGameOverOverlay(getFrameId(), m_largeFontId, m_fontId,
                          winnerName, m_gameOverCursor);
}
