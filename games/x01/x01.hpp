/**
 * x01.hpp
 *
 * X01 dart game (301, 501, 701, etc.). Players take turns throwing
 * three darts per round, counting down from the starting score to
 * exactly zero.
 */

#ifndef X01_HPP
#define X01_HPP

#include "game_lib/game.hpp"
#include "game_lib/sound_player.hpp"
#include "game_lib/entities/dart_board.hpp"
#include <string>
#include <vector>

/** Starting score variants for X01 games. */
enum class X01Variant : uint16_t
{
    V301 = 301,
    V501 = 501,
    V701 = 701,
    V1001 = 1001
};

/** In/Out rule variants. */
enum class X01InOutRule : uint8_t
{
    Any,     // No restriction
    Double,  // Must hit a double (or inner bull)
    Master   // Must hit a double, triple, or inner bull
};

/** Who throws first in the next leg. */
enum class X01StartingPlayer : uint8_t
{
    Rotate,  // Starting player advances each leg
    Winner,  // Leg winner starts next
    Loser    // Next player after winner starts next
};

class X01Game : public Game
{
    public:
        explicit X01Game(X01Variant variant = X01Variant::V501,
                        X01InOutRule outRule = X01InOutRule::Double,
                        X01InOutRule inRule  = X01InOutRule::Any,
                        uint8_t legsToWin = 1,
                        X01StartingPlayer startingPlayer = X01StartingPlayer::Rotate,
                        bool announcer = true, bool crowd = true);
        ~X01Game() override = default;

        Status init(FrameID frameId) override;
        void update(float deltaTime) override;
        void render() override;
        void shutdown() override;
        GameBarInfo getBarInfo() const override;
        uint8_t getMaxPlayers() const override;

        // Input callbacks from GameManager
        void onKeyDown(uint32_t keycode) override;
        void onGamepadButton(uint8_t button, bool pressed) override;
        void onMissedThrow() override;
        void onDartsCollected() override;
        bool awaitingCollection() const override { return m_waitingForCollect; }

    private:
        void renderRightScoreboard();
        void renderLeftPlayerDetail();
        void renderGameOver();
        void finishVisit();
        void announceNumber(uint16_t points, bool checkoutPrompt);
        bool canCheckOut(uint16_t score) const;

        void missedDouble(uint16_t before);
        SoundPlayer m_caller;
        SoundPlayer m_crowd;
        bool m_gasped = false;
        bool m_lastDartMissedDouble = false;
        std::vector<uint32_t> m_legDarts;

        X01Variant        m_variant;
        X01InOutRule      m_outRule;
        X01InOutRule      m_inRule;
        uint8_t           m_legsToWin;
        X01StartingPlayer m_startingPlayer;
        bool         m_announcerEnabled;
        bool         m_crowdEnabled;
        FontID       m_fontId;
        FontID       m_largeFontId;
        DartBoard    m_board;

        // Per-player scores indexed by player index
        std::vector<uint16_t> m_playerScores;

        // Per-player in-rule tracking (true = player has satisfied the in rule)
        std::vector<bool> m_playerStarted;

        // Turn progression tracking
        uint16_t              m_turnStartScore = 0;
        std::vector<uint16_t> m_turnScoreProgression;

        uint8_t     m_currentPlayerIndex = 0;
        uint8_t     m_throwsRemaining   = 3;
        bool        m_waitingForCollect = false;
        std::string m_statusText        = "Waiting for Throw";

        // Blink state for highlighted segments
        std::vector<DartSegment> m_hitSegments;
        std::vector<DartPosition> m_hitPositions; // exact hit locations for markers
        float       m_blinkTimer   = 0.0f;
        bool        m_blinkOn      = true;

        // Bust display (shown until darts are collected)
        bool        m_showBust  = false;

        // PPR (Points Per Round) tracking — cumulative across all legs
        std::vector<uint32_t> m_playerTotalPoints; // total points scored
        std::vector<uint16_t> m_playerTotalDarts;  // total darts thrown

        // Leg tracking
        std::vector<uint8_t> m_playerLegs;       // per-player leg win count
        uint8_t              m_legStartPlayer = 0; // who threw first this leg
        uint8_t              m_currentLeg     = 1; // current leg number (1-based)
        uint8_t              m_legWinnerIndex = 0;    // who won the last leg (for banner)

        // Game over state
        bool        m_gameOver       = false;
        uint8_t     m_winnerIndex    = 0;
        uint8_t     m_gameOverCursor = 0; // 0 = Restart, 1 = Main Menu
};

#endif // X01_HPP
