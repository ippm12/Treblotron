/**
 * main_menu.hpp
 *
 * Startup menu screen with a game shelf and a grid of utilities.
 * Supports game selection with per-game settings, and player management.
 */

#ifndef MAIN_MENU_HPP
#define MAIN_MENU_HPP

#include "game_lib/game.hpp"
#include "frame/image.hpp"
#include "game_lib/high_scores.hpp"
#include "game_lib/input_hints.hpp"
#include "game_lib/virtual_keyboard.hpp"
#include <functional>
#include <string>
#include <vector>

enum class MenuState
{
    CardGrid,
    GameSettings,
    HighScores,
    PlayerSettings
};

enum class CardType
{
    PlayerSettings,
    Vision,
    Calibration,
    HighScores,
    VisionDebug,
    TrainingCapture,
    Game,
    Audio,
    Exit
};

struct MenuCard
{
    CardType type;
    size_t   gameIndex;   // index into getRegisteredGames(), only valid for CardType::Game
    ImageID cover = INVALID_IMAGE_ID;
};

class MainMenu : public Game
{
    public:
        MainMenu();
        ~MainMenu() override = default;

        Status init(FrameID frameId) override;
        void update(float deltaTime) override;
        void render() override;
        void shutdown() override;
        uint8_t getMaxPlayers() const override;
        bool isPauseable() const override;

        // Input callbacks from GameManager
        void onKeyDown(uint32_t keycode) override;
        void onGamepadButton(uint8_t button, bool pressed) override;
        void onTextInput(const char* text) override;

    private:
        // State machine
        MenuState m_state;

        // Card grid
        std::vector<MenuCard> m_cards;
        int m_cursorCol;
        int m_cursorRow;
        static constexpr int COLUMNS = 4; // Settings and records
        static constexpr int GAME_COLUMNS = 6;
        int m_gameCount = 0;
        ImageID m_logo = INVALID_IMAGE_ID;

        // High scores are reloaded when the card opens.
        std::vector<HighScores::Board> m_boards;
        size_t m_boardIndex = 0;
        size_t m_boardPage = 0;
        bool m_scoresReadable = true;
        void handleHighScoresKey(uint32_t keycode);
        void renderHighScores();

        // Game settings sub-screen
        bool                m_audioSettings = false;
        size_t              m_selectedGameIndex;
        std::vector<size_t> m_settingChoices;
        int                 m_settingsCursor;  // 0..N-1 = settings, N = Start button

        // Player settings sub-screen
        int         m_playerCursor;         // unified cursor across players + teams sections
        int         m_playerSettingsScroll;  // first visible row for scrolling
        bool        m_renaming;
        std::string m_renameBuffer;
        bool        m_renamingTeam;
        std::string m_teamRenameBuffer;
        bool        m_showEmptyTeamWarning;
        bool        m_showDuplicateNameWarning;
        bool        m_showNoTeamsWarning;
        bool        m_showNoPlayersWarning;
        bool        m_showSimWarning;

        /**
         * Offer automatic or manual recovery when scoring is unavailable or
         * the last alignment failed. Non-scoring menu options stay accessible.
         */
        bool m_showFirstRun;

        /** Whether the check behind m_showFirstRun has run; see update(). */
        bool m_firstRunChecked;

        // Fonts
        FontID m_titleFontId;
        FontID m_cardFontId;
        FontID m_smallFontId;

        // Per-state key handlers
        void handleCardGridKey(uint32_t keycode);
        void handleGameSettingsKey(uint32_t keycode);
        void handlePlayerSettingsKey(uint32_t keycode);

        // Per-state renderers
        void renderCardGrid();
        void renderGameSettings();
        void renderPlayerSettings();

        // Helpers
        int  cardIndexAt(int col, int row) const;
        int  gameRows() const { return (m_gameCount + GAME_COLUMNS - 1) / GAME_COLUMNS; }
        void openCard();
        void clampCursor();

        // Input hints
        InputHints m_inputHints;

        // Virtual keyboard for controller text input
        VirtualKeyboard m_virtualKeyboard;
};

#endif // MAIN_MENU_HPP
