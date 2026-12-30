/**
 * main_menu.cpp
 *
 * Startup menu with a game shelf, game settings pages,
 * and player management.
 */

#include "games/main_menu.hpp"
#include "vision/vision.hpp"
#include "game_lib/ui.hpp"
#include "game_lib/components/render_image.hpp"
#include "vision/vision_link.hpp"
#include "detect/wire_calibration.hpp"
#include "alignment_screen.hpp"
#include "vision_debug.hpp"
#include "training_screen.hpp"
#include "game_lib/game_registry.hpp"
#include "game_lib/sound_player.hpp"
#include "game_lib/game_manager.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/components/render_text.hpp"
#include "frame/render_queue.hpp"
#include "players/players.hpp"

#include <algorithm>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3/SDL.h>
#include <SDL3_ttf/SDL_ttf.h>


// ============================================================================
// Layout constants
// ============================================================================

static constexpr float    WINDOW_W      = 1920.0f;
static constexpr float    WINDOW_H      = 1080.0f;

// Card grid
static constexpr float    LEFT_MARGIN   = 66.0f;
static constexpr float    CARD_GAP      = 20.0f;
static constexpr uint32_t CARD_Z        = 10;

// Font sizes
static constexpr float    TITLE_PT      = 72.0f;
static constexpr float    CARD_PT       = 42.0f;
static constexpr float    SMALL_PT      = 39.0f;

// Settings sub-screen
static constexpr float    SETTINGS_LEFT = 150.0f;
static constexpr float    SETTINGS_TOP  = 150.0f;
static constexpr float    ROW_HEIGHT    = 83.0f;
static constexpr float    ROW_PAD       = 18.0f;
static constexpr float    OPTION_X      = 900.0f;
static constexpr uint32_t SETTINGS_Z    = 10;

// Player settings
static constexpr size_t   MAX_NAME_LEN  = 20;


// ============================================================================
// Construction
// ============================================================================

MainMenu::MainMenu()
    : Game("MainMenu")
    , m_state(MenuState::CardGrid)
    , m_cursorCol(0)
    , m_cursorRow(0)
    , m_selectedGameIndex(0)
    , m_settingsCursor(0)
    , m_playerCursor(0)
    , m_playerSettingsScroll(0)
    , m_renaming(false)
    , m_renamingTeam(false)
    , m_showEmptyTeamWarning(false)
    , m_showDuplicateNameWarning(false)
    , m_showNoTeamsWarning(false)
    , m_showNoPlayersWarning(false)
    , m_showSimWarning(false)
    , m_showFirstRun(false)
    , m_firstRunChecked(false)
    , m_titleFontId(INVALID_FONT_ID)
    , m_cardFontId(INVALID_FONT_ID)
    , m_smallFontId(INVALID_FONT_ID)
{
}


// ============================================================================
// Lifecycle
// ============================================================================

Status MainMenu::init(FrameID frameId)
{
    m_frameId = frameId;

    m_titleFontId = loadFont("assets/fonts/Roboto-Regular.ttf", TITLE_PT);
    if(m_titleFontId == INVALID_FONT_ID)
    {
        return STATUS_ERROR_GENERIC;
    }

    m_cardFontId = loadFont("assets/fonts/Roboto-Regular.ttf", CARD_PT);
    if(m_cardFontId == INVALID_FONT_ID)
    {
        return STATUS_ERROR_GENERIC;
    }

    m_smallFontId = loadFont("assets/fonts/Roboto-Regular.ttf", SMALL_PT);
    if(m_smallFontId == INVALID_FONT_ID)
    {
        return STATUS_ERROR_GENERIC;
    }

    m_cards.clear();
    m_logo = loadImage("assets/branding/icon-256.png");
    const auto& games = getRegisteredGames();
    m_gameCount = static_cast<int>(games.size());
    for(size_t i = 0; i < games.size(); ++i)
    {
        ImageID cover = games[i].coverPath.empty() ? INVALID_IMAGE_ID : loadImage(games[i].coverPath.c_str());
        // Covers fill the card edge to edge, so no destination blending is needed.
        if(cover != INVALID_IMAGE_ID && frameId != INVALID_FRAME_ID)
            if(auto* tex = getImageTexture(frameId, cover))
            {
                SDL_SetTextureBlendMode(tex, SDL_BLENDMODE_NONE);
                // Software rendering otherwise resamples all five covers with
                // bilinear filtering on every menu frame.
                if(SDL_strcmp(SDL_GetRendererName(getFrameRenderer(frameId)), "software") == 0)
                    SDL_SetTextureScaleMode(tex, SDL_SCALEMODE_NEAREST);
            }
        m_cards.push_back({CardType::Game, i, cover});
    }
    m_cards.push_back({CardType::PlayerSettings, 0});
    // Skipped only on the simulated source: it invents darts, so there is
    // neither a server to address nor a threshold to turn. Every other build
    // has at least the detection settings to offer.
    if(visionHasDetector()) m_cards.push_back({CardType::Vision, 0});
    m_cards.push_back({CardType::Calibration, 0});
    m_cards.push_back({CardType::HighScores, 0});
#ifndef TREBLOTRON_USE_SIM
    m_cards.push_back({CardType::TrainingCapture, 0});
#endif
    m_cards.push_back({CardType::VisionDebug, 0});

    m_cards.push_back({CardType::Audio, 0});
    m_cards.push_back({CardType::Exit, 0});

    m_cursorCol = 0;
    m_cursorRow = getPlayerCount() ? 0 : gameRows();
    m_state = MenuState::CardGrid;

    m_inputHints.init();
    m_virtualKeyboard.init(m_smallFontId, m_cardFontId);

    // Deliberately not decided here: startup.cpp builds the menu before
    // initializeVisionModule(), so at this point no calibration has been loaded
    // and no camera has been opened. Checking now would report "0 of 3 cameras,
    // not calibrated" on a perfectly set up machine. See update().
    m_firstRunChecked = false;
    m_showFirstRun    = false;

    return STATUS_OK;
}


void MainMenu::update(float /*deltaTime*/)
{
    // Decided on the first frame of the real game loop, which is the earliest
    // point at which the vision module has loaded the calibration and opened
    // the cameras.
    //
    // Nothing about a detecting build scores a dart until the board has been
    // calibrated, and there is no other moment where the program would say so:
    // an uncalibrated system looks exactly like a working one until darts stop
    // registering.
    if(!m_firstRunChecked && m_state==MenuState::CardGrid && !alignment::cameraSetupPending())
    {
        m_firstRunChecked = true;

        if(visionHasDetector())
        {
            m_showFirstRun = !alignment::scoringReady() || alignment::setupFailed();
            if(m_showFirstRun)
            {
                LOG_INFO(GAME_MANAGER_LOG_ID,
                         "Check camera setup — showing board alignment panel");
            }
        }
    }

    // Rest of the interaction is event-driven.
}


void MainMenu::render()
{
    switch(m_state)
    {
        case MenuState::HighScores:     renderHighScores();     break;
        case MenuState::CardGrid:       renderCardGrid();       break;
        case MenuState::GameSettings:   renderGameSettings();   break;
        case MenuState::PlayerSettings: renderPlayerSettings(); break;
    }
}


void MainMenu::shutdown()
{
    m_virtualKeyboard.close();
    m_inputHints.shutdown();
    for(const auto& card : m_cards)
        if(card.cover != INVALID_IMAGE_ID) unloadImage(card.cover);
    m_cards.clear();
    if(m_logo != INVALID_IMAGE_ID) unloadImage(m_logo);
    m_logo = INVALID_IMAGE_ID;

    if(m_smallFontId != INVALID_FONT_ID)
    {
        unloadFont(m_smallFontId);
        m_smallFontId = INVALID_FONT_ID;
    }
    if(m_cardFontId != INVALID_FONT_ID)
    {
        unloadFont(m_cardFontId);
        m_cardFontId = INVALID_FONT_ID;
    }
    if(m_titleFontId != INVALID_FONT_ID)
    {
        unloadFont(m_titleFontId);
        m_titleFontId = INVALID_FONT_ID;
    }
}


uint8_t MainMenu::getMaxPlayers() const
{
    return 0;  // No player limit — skip validation
}


bool MainMenu::isPauseable() const
{
    return false;
}


// ============================================================================
// Input dispatch
// ============================================================================

void MainMenu::onKeyDown(uint32_t keycode)
{
    if(!m_renaming && !m_renamingTeam)
    {
        if(keycode == SDLK_UP || keycode == SDLK_DOWN ||
           ((keycode == SDLK_LEFT || keycode == SDLK_RIGHT) &&
            m_state != MenuState::PlayerSettings && !(m_state == MenuState::GameSettings && m_audioSettings)))
            interfaceSounds().playVariant("move");
        if(keycode == SDLK_ESCAPE) interfaceSounds().playEffect("back");
    }
    switch(m_state)
    {
        case MenuState::HighScores:     handleHighScoresKey(keycode);     break;
        case MenuState::CardGrid:       handleCardGridKey(keycode);       break;
        case MenuState::GameSettings:   handleGameSettingsKey(keycode);   break;
        case MenuState::PlayerSettings: handlePlayerSettingsKey(keycode); break;
    }
}


void MainMenu::onTextInput(const char* text)
{
    if(m_state != MenuState::PlayerSettings || text == nullptr)
    {
        return;
    }

    if(!m_renaming && !m_renamingTeam)
    {
        return;
    }

    // Route to virtual keyboard if it's open
    if(m_virtualKeyboard.isOpen())
    {
        m_virtualKeyboard.handleTextInput(text);
        return;
    }

    // Append text to the active rename buffer (may be multi-byte UTF-8)
    std::string input(text);
    if(m_renaming)
    {
        if(m_renameBuffer.length() + input.length() <= MAX_NAME_LEN)
        {
            m_renameBuffer += input;
        }
    }
    else if(m_renamingTeam)
    {
        if(m_teamRenameBuffer.length() + input.length() <= MAX_NAME_LEN)
        {
            m_teamRenameBuffer += input;
        }
    }
}


void MainMenu::onGamepadButton(uint8_t button, bool pressed)
{
    if(!pressed) return;

    // Map gamepad buttons to equivalent keyboard actions
    switch(button)
    {
        case SDL_GAMEPAD_BUTTON_DPAD_UP:
            onKeyDown(SDLK_UP);
            break;
        case SDL_GAMEPAD_BUTTON_DPAD_DOWN:
            onKeyDown(SDLK_DOWN);
            break;
        case SDL_GAMEPAD_BUTTON_DPAD_LEFT:
            onKeyDown(SDLK_LEFT);
            break;
        case SDL_GAMEPAD_BUTTON_DPAD_RIGHT:
            onKeyDown(SDLK_RIGHT);
            break;
        case SDL_GAMEPAD_BUTTON_SOUTH:  // A button
            onKeyDown(SDLK_RETURN);
            break;
        case SDL_GAMEPAD_BUTTON_EAST:   // B button
            onKeyDown(SDLK_ESCAPE);
            break;
        case SDL_GAMEPAD_BUTTON_WEST:   // X button
            onKeyDown(SDLK_DELETE);
            break;
        case SDL_GAMEPAD_BUTTON_NORTH:  // Y button
            onKeyDown(SDLK_TAB);
            break;
        case SDL_GAMEPAD_BUTTON_LEFT_SHOULDER:  // LB button
            onKeyDown(SDLK_HOME);
            break;
        default:
            break;
    }
}


// ============================================================================
// Card Grid
// ============================================================================

int MainMenu::cardIndexAt(int col, int row) const
{
    if(col < 0 || col >= (row < gameRows() ? GAME_COLUMNS : COLUMNS) || row < 0) return -1;
    if(row < gameRows())
    {
        int game = row * GAME_COLUMNS + col;
        return game < m_gameCount ? game : -1;
    }
    int index = m_gameCount + (row - gameRows()) * COLUMNS + col;
    return index < static_cast<int>(m_cards.size()) ? index : -1;
}

void MainMenu::clampCursor()
{
    const int utilities = static_cast<int>(m_cards.size()) - m_gameCount;
    m_cursorRow = std::clamp(m_cursorRow, 0, gameRows() + (utilities - 1) / COLUMNS);
    m_cursorCol = std::clamp(m_cursorCol, 0, (m_cursorRow < gameRows() ? GAME_COLUMNS : COLUMNS) - 1);
    while(m_cursorCol > 0 && cardIndexAt(m_cursorCol, m_cursorRow) < 0) --m_cursorCol;
}


static GameDescriptor audioSettings()
{
    GameDescriptor desc;
    desc.name = "Audio Settings";
    desc.description = "Changes apply to every game and save automatically.";
    for(const char* name : {"Announcers", "Sound Effects", "Crowd", "Interface"})
    {
        const auto group = static_cast<AudioGroup>(desc.settings.size());
        GameSetting row{name, {{"Off"}}, static_cast<size_t>(audioLevel(group))};
        for(int level = 10; level <= 100; level += 10)
            row.options.push_back({std::to_string(level) + "%"});
        desc.settings.push_back(row);
    }
    return desc;
}

void MainMenu::openCard()
{
    int idx = cardIndexAt(m_cursorCol, m_cursorRow);
    if(idx < 0) return;

    const MenuCard& card = m_cards[idx];
#ifdef TREBLOTRON_USE_SIM
    if(card.type != CardType::Calibration)
#endif
        interfaceSounds().playEffect("select");
    if(card.type == CardType::PlayerSettings)
    {
        m_state = MenuState::PlayerSettings;
        m_playerCursor = 0;
        m_playerSettingsScroll = 0;
        m_renaming = false;
        m_renamingTeam = false;
        m_showEmptyTeamWarning = false;
        m_showDuplicateNameWarning = false;
    }
    else if(card.type == CardType::HighScores)
    {
        m_boardIndex = m_boardPage = 0;
        m_scoresReadable = HighScores::load(m_boards);
        // Hole records appear together on the scorecard, not as nine extra pages per course.
        std::erase_if(m_boards, [](const auto& board) { return board.metric == HighScores::Metric::GolfHole; });
        m_state = MenuState::HighScores;
    }
    else if(card.type == CardType::Vision)
    {
        openVisionSettings();
    }
    else if(card.type == CardType::Calibration)
    {
#ifdef TREBLOTRON_USE_SIM
        interfaceSounds().playEffect("invalid");
        m_showSimWarning = true;
#else
        loadGame(std::make_shared<AlignmentScreen>());
#endif
    }
    else if(card.type == CardType::TrainingCapture)
    {
        if(alignment::cameraSetupPending())
        {
            m_showFirstRun=true;
            return;
        }
        loadGame(std::make_shared<TrainingScreen>());
    }
    else if(card.type == CardType::VisionDebug)
    {
        loadGame(std::make_shared<VisionDebugScreen>());
    }
    else if(card.type == CardType::Exit)
    {
        // Push a quit event into SDL's queue — pollFrames() in the main
        // loop returns false on SDL_EVENT_QUIT and the app shuts down
        // cleanly through its normal teardown sequence in startup.cpp.
        SDL_Event quit{};
        quit.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&quit);
    }
    else
    {
        m_state = MenuState::GameSettings;
        m_audioSettings = card.type == CardType::Audio;
        m_selectedGameIndex = card.gameIndex;

        // Initialize setting choices to defaults
        auto desc = m_audioSettings ? audioSettings() : getRegisteredGames()[m_selectedGameIndex];
        if(desc.updateSettings) desc.updateSettings(desc.settings,m_settingChoices);
        m_settingChoices.clear();
        for(const auto& setting : desc.settings)
        {
            m_settingChoices.push_back(setting.defaultIndex);
        }
        m_settingsCursor = 0;
    }
}


void MainMenu::handleCardGridKey(uint32_t keycode)
{
    // Opening setup is deliberate. A missing board should never trigger a solve.
    if(m_showFirstRun)
    {
        m_showFirstRun = false;
        if(keycode==SDLK_M && !alignment::cameraSetupPending())
        {
            openManualWireCalibration();
        }
        else if(keycode == SDLK_RETURN || keycode == SDLK_KP_ENTER)
        {
            loadGame(std::make_shared<AlignmentScreen>());
        }
        return;
    }

    if(m_showSimWarning)
    {
        m_showSimWarning = false;
        return;
    }

    switch(keycode)
    {
        case SDLK_UP:
            if(m_cursorRow > 0)
            {
                m_cursorRow--;
            }
            clampCursor();
            break;
        case SDLK_DOWN:
            ++m_cursorRow;
            clampCursor();
            break;
        case SDLK_LEFT:
            m_cursorCol--;
            clampCursor();
            break;
        case SDLK_RIGHT:
            m_cursorCol++;
            clampCursor();
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            openCard();
            break;
        default:
            break;
    }
}


void MainMenu::renderCardGrid()
{
    FrameID fid = getFrameId();

    const UI::Canvas ui{fid, m_cardFontId, CARD_Z};
    const UI::Canvas title{fid, m_titleFontId, CARD_Z};
    auto picture = [&](ImageID id, float x, float y, float w, float h) {
        if(id == INVALID_IMAGE_ID) return;
        auto img = std::make_shared<RenderImage>();
        img->m_imageId = id;
        img->m_x = x;
        img->m_y = y;
        img->m_z = CARD_Z;
        img->m_width = w;
        img->m_height = h;
        renderQueueAdd(fid, img);
    };
    picture(m_logo, LEFT_MARGIN, 32, 82, 82);
    title.text("Treblotron", 168, 73, 900, .90f);
    const int count = getPlayerCount();
    ui.text(std::to_string(count) + (count == 1 ? " player" : " players"),
            WINDOW_W - LEFT_MARGIN, 78, 420, .84f, Palette::TEXT_DIM, UI::Align::Right);
    const int shelf = std::min(m_cursorRow, gameRows() - 1);
    std::string play = "PLAY";
    if(gameRows() > 1) play += "   " + std::to_string(shelf+1) + " / " + std::to_string(gameRows());
    ui.text(play, LEFT_MARGIN, 160, 190, .68f, Palette::SELECT);
    float lineX = gameRows() > 1 ? 265 : 163;
    ui.box(lineX, 160, WINDOW_W - LEFT_MARGIN - lineX, 2, Palette::LINE);
    ui.text("SETTINGS & RECORDS", LEFT_MARGIN, 600, 345, .68f, Palette::SELECT);
    ui.box(396, 600, WINDOW_W - LEFT_MARGIN - 396, 2, Palette::LINE);

    for(int row = std::max(0, shelf); row < gameRows() + 2; ++row)
    {
        if(row < gameRows() && row != shelf) continue;
        const int columns = row < gameRows() ? GAME_COLUMNS : COLUMNS;
        const float width = (WINDOW_W - 2*LEFT_MARGIN - (columns-1)*CARD_GAP)/columns;
        for(int col = 0; col < columns; ++col)
        {
            int idx = cardIndexAt(col, row);
            if(idx < 0) continue;
            const auto& card = m_cards[idx];
            const bool active = col == m_cursorCol && row == m_cursorRow;
            const float x = LEFT_MARGIN + col * (width + CARD_GAP);
            std::string cardTitle;
            std::string cardDesc;
            if(card.type == CardType::PlayerSettings)
            {
                cardTitle = "Player Settings";
                uint8_t count = getPlayerCount();
                cardDesc = std::to_string(count) + " player" + (count != 1 ? "s" : "");
            }
            else if(card.type == CardType::HighScores)
            {
                cardTitle = "High Scores";
                cardDesc = HighScores::lastSaveFailed() ? "Last score save failed" : "Player and team records";
            }
            else if(card.type == CardType::Vision)
            {
                cardTitle = "Vision";
                // The link is the headline when there is one; otherwise say
                // what the card holds, rather than leaving it blank on a build
                // that does its own inference.
                cardDesc  = getVisionLinkDetail();
                if(cardDesc.empty()) cardDesc = "Detection settings";
            }
            else if(card.type == CardType::Calibration)
            {
                cardTitle = "Board Alignment";
                cardDesc  = "Automatic fit or manual wires";
            }
            else if(card.type == CardType::TrainingCapture)
            {
                cardTitle = "Training Capture";
                cardDesc = "Manual three-camera visits";
            }
            else if(card.type == CardType::VisionDebug)
            {
                cardTitle = "Vision Debug";
                cardDesc  = "AI model output & dart tracking";
            }
            else if(card.type == CardType::Audio)
            {
                cardTitle = "Audio Settings";
                cardDesc = "Voice, effects, crowd and interface";
            }
            else if(card.type == CardType::Exit)
            {
                cardTitle = "Exit";
                cardDesc  = "Quit Treblotron";
            }
            else
            {
                const auto& desc = getRegisteredGames()[card.gameIndex];
                cardTitle = desc.name;
                cardDesc = desc.caption.empty() ? desc.description : desc.caption;
            }


            if(card.type == CardType::Game)
            {
                constexpr float y = 201, height = 338;
                if(active) ui.box(x-5, y-5, width+10, height+10, Palette::SELECT);
                ui.box(x, y, width, height, active ? Palette::BG_SELECT : Palette::BG_PANEL);
                const float coverHeight = width*208/432;
                picture(card.cover, x, y, width, coverHeight);
                ui.text(cardTitle, x+18, y+coverHeight+46, width-36, .98f, active ? Palette::SELECT : Palette::TEXT);
                ui.text("Max " + std::to_string(getRegisteredGames()[card.gameIndex].maxPlayers),
                        x+18, y+coverHeight+141, 120, .56f, Palette::TEXT_DIM);
                ui.text(cardDesc, x+18, y+coverHeight+91, width-36, .64f, Palette::TEXT_DIM);
            }
            else
            {
                const float y = 640 + (row - gameRows()) * 119;
                ui.row(x, y, width, 103, active);
                ui.text(cardTitle, x+22, y+34, width-44, .83f, active ? Palette::SELECT : Palette::TEXT);
                ui.text(cardDesc, x+22, y+74, width-44, .60f, Palette::TEXT_DIM);
            }
        }
    }

    m_inputHints.render(fid, m_smallFontId, LEFT_MARGIN, 945.0f, CARD_Z, {
        {SDLK_UP,     GAMEPAD_ICON_LEFT_STICK,       "navigate"},
        {SDLK_RETURN, SDL_GAMEPAD_BUTTON_SOUTH,      "select"}
    });

    // ---- Sim mode warning popup ----
    if(m_showSimWarning)
    {
        auto overlay = std::make_shared<RenderShape>();
        overlay->m_type   = ShapeType::Box;
        overlay->m_color  = Palette::BG;
        overlay->m_x      = 0.0f;
        overlay->m_y      = 0.0f;
        overlay->m_z      = CARD_Z + 80;
        overlay->m_width  = WINDOW_W;
        overlay->m_height = WINDOW_H;
        renderQueueAdd(fid, overlay);

        float panelW = 930.0f;
        float panelH = 180.0f;
        float panelX = (WINDOW_W - panelW) * 0.5f;
        float panelY = (WINDOW_H - panelH) * 0.5f - 45.0f;

        auto panel = std::make_shared<RenderShape>();
        panel->m_type   = ShapeType::Box;
        panel->m_color  = Palette::BG_PANEL;
        panel->m_x      = panelX;
        panel->m_y      = panelY;
        panel->m_z      = CARD_Z + 81;
        panel->m_width  = panelW;
        panel->m_height = panelH;
        renderQueueAdd(fid, panel);

        std::string msg = "Calibration requires live camera mode.";
        TTF_Font* cardFont = getFont(m_cardFontId);

        auto msgText = std::make_shared<RenderText>();
        msgText->m_text     = msg;
        msgText->m_color    = Palette::WARNING;
        msgText->m_fontId   = m_cardFontId;
        msgText->m_rotation = 0.0f;
        msgText->m_scaleX   = 1.0f;
        msgText->m_scaleY   = 1.0f;
        msgText->m_z        = CARD_Z + 82;
        msgText->m_y        = panelY + 37.5f;
        int msgW = 0, msgH = 0;
        if(cardFont) TTF_GetStringSize(cardFont, msg.c_str(), 0, &msgW, &msgH);
        msgText->m_x = panelX + (panelW - msgW) * 0.5f;
        renderQueueAdd(fid, msgText);

        std::string dismiss = "Press any key to dismiss";
        auto dismissText = std::make_shared<RenderText>();
        dismissText->m_text     = dismiss;
        dismissText->m_color    = Palette::TEXT_MUTED;
        dismissText->m_fontId   = m_smallFontId;
        dismissText->m_rotation = 0.0f;
        dismissText->m_scaleX   = 1.0f;
        dismissText->m_scaleY   = 1.0f;
        dismissText->m_z        = CARD_Z + 82;
        dismissText->m_y        = panelY + 112.5f;
        TTF_Font* smallFont = getFont(m_smallFontId);
        int dW = 0, dH = 0;
        if(smallFont) TTF_GetStringSize(smallFont, dismiss.c_str(), 0, &dW, &dH);
        dismissText->m_x = panelX + (panelW - dW) * 0.5f;
        renderQueueAdd(fid, dismissText);
    }

    // ---- First-run setup panel ----
    //
    // Reports state rather than instructions: how many cameras were found and
    // whether the board is calibrated. "Connect three cameras" is unhelpful to
    // someone who believes they already have; "Cameras detected: 1 of 3" is
    // not.
    if(m_showFirstRun)
    {
        auto overlay = std::make_shared<RenderShape>();
        overlay->m_type   = ShapeType::Box;
        overlay->m_color  = Palette::BG;
        overlay->m_x      = 0.0f;
        overlay->m_y      = 0.0f;
        overlay->m_z      = CARD_Z + 80;
        overlay->m_width  = WINDOW_W;
        overlay->m_height = WINDOW_H;
        renderQueueAdd(fid, overlay);

        const float panelW = 1080.0f;
        const float panelH = 495.0f;
        const float panelX = (WINDOW_W - panelW) * 0.5f;
        const float panelY = (WINDOW_H - panelH) * 0.5f - 45.0f;

        auto panel = std::make_shared<RenderShape>();
        panel->m_type   = ShapeType::Box;
        panel->m_color  = Palette::BG_PANEL;
        panel->m_x      = panelX;
        panel->m_y      = panelY;
        panel->m_z      = CARD_Z + 81;
        panel->m_width  = panelW;
        panel->m_height = panelH;
        renderQueueAdd(fid, panel);

        TTF_Font* cardFont  = getFont(m_cardFontId);
        TTF_Font* smallFont = getFont(m_smallFontId);

        auto centred = [&](const std::string& s, FontID font, TTF_Font* metrics,
                           float y, Color colour)
        {
            auto t = std::make_shared<RenderText>();
            t->m_text     = s;
            t->m_color    = colour;
            t->m_fontId   = font;
            t->m_rotation = 0.0f;
            t->m_scaleX   = 1.0f;
            t->m_scaleY   = 1.0f;
            t->m_z        = CARD_Z + 82;
            t->m_y        = y;
            int w = 0, h = 0;
            if(metrics) TTF_GetStringSize(metrics, s.c_str(), 0, &w, &h);
            t->m_scaleX=t->m_scaleY=std::min(1.f,(panelW-70)/std::max(1,w));
            t->m_x = panelX + (panelW - w*t->m_scaleX) * 0.5f;
            renderQueueAdd(fid, t);
        };

        centred("Board Alignment", m_cardFontId, cardFont, panelY + 28.0f,
                Palette::TEXT);
        const bool ready=alignment::scoringReady();
        centred(ready ? "Previous calibration retained. Check before playing." :
                        "Check the live cameras and calibration before scoring.",
                m_smallFontId, smallFont, panelY + 84.0f, {180, 180, 190});

        const uint32_t cams = getCameraCount();
        const std::string camLine =
            "Cameras detected:  " + std::to_string(cams) + " of "
            + std::to_string(EXPECTED_CAMERA_COUNT);
        centred(camLine, m_smallFontId, smallFont, panelY + 142.0f,
                cams >= EXPECTED_CAMERA_COUNT ? Palette::CONFIRM
                                              : Palette::WARNING);

        centred(alignment::cameraSetupPending() ? "Checking cameras..." :
                alignment::setupFailed() ? "Alignment check failed. Retry or choose Start over." :
                "No usable alignment yet.", m_smallFontId, smallFont,
                panelY + 192.0f, Palette::WARNING);

        if(visionUsesRemoteServer())
        {
            const std::string address = getInferenceServerAddress();
            centred("Inference server:  " + (address.empty()
                        ? std::string("not set - use the Vision card")
                        : address),
                    m_smallFontId, smallFont, panelY + 242.0f,
                    address.empty() ? Palette::WARNING : Palette::CONFIRM);
        }

        centred(cams<3 ? "Connect three cameras and restart for automatic fitting." :
                         "Clear the board and check all three views.",
                m_smallFontId, smallFont, panelY + 306.0f, Palette::TEXT_DIM);
        centred("Enter    Board Alignment       M    Manual wires",
                m_smallFontId, smallFont, panelY + 371.0f, Palette::SELECT);

        centred("Any other key    Explore menu and Training Capture",
                m_smallFontId, smallFont, panelY + 427.0f,
                Palette::TEXT_DIM);
    }
}


// ============================================================================
// Game Settings sub-screen
// ============================================================================

void MainMenu::handleGameSettingsKey(uint32_t keycode)
{
    // Dismiss warning on any key
    if(m_showNoTeamsWarning)
    {
        m_showNoTeamsWarning = false;
        return;
    }
    if(m_showNoPlayersWarning)
    {
        m_showNoPlayersWarning = false;
        return;
    }

    auto desc = m_audioSettings ? audioSettings() : getRegisteredGames()[m_selectedGameIndex];
    if(desc.updateSettings) desc.updateSettings(desc.settings,m_settingChoices);
    int settingCount = static_cast<int>(desc.settings.size());
    int totalRows = settingCount + 1;
    if(m_audioSettings && m_settingsCursor < settingCount && (keycode == SDLK_LEFT || keycode == SDLK_RIGHT))
    {
        auto& level = m_settingChoices[m_settingsCursor];
        level = std::clamp(static_cast<int>(level) + (keycode == SDLK_LEFT ? -1 : 1), 0, 10);
        setAudioLevel(static_cast<AudioGroup>(m_settingsCursor), static_cast<int>(level));
        interfaceSounds().playVariant("move");
        return;
    }

    switch(keycode)
    {
        case SDLK_UP:
            m_settingsCursor--;
            if(m_settingsCursor < 0) m_settingsCursor = totalRows - 1;
            break;
        case SDLK_DOWN:
            m_settingsCursor++;
            if(m_settingsCursor >= totalRows) m_settingsCursor = 0;
            break;
        case SDLK_LEFT:
            if(m_settingsCursor < settingCount)
            {
                // Cycle option left
                size_t optCount = desc.settings[m_settingsCursor].options.size();
                if(optCount > 0)
                {
                    m_settingChoices[m_settingsCursor] =
                        (m_settingChoices[m_settingsCursor] + optCount - 1) % optCount;
                }
            }
            break;
        case SDLK_RIGHT:
            if(m_settingsCursor < settingCount)
            {
                // Cycle option right
                size_t optCount = desc.settings[m_settingsCursor].options.size();
                if(optCount > 0)
                {
                    m_settingChoices[m_settingsCursor] =
                        (m_settingChoices[m_settingsCursor] + 1) % optCount;
                }
            }
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if(m_settingsCursor == settingCount)
            {
                if(m_audioSettings)
                {
                    interfaceSounds().playEffect("select");
                    m_state = MenuState::CardGrid;
                    return;
                }
                if(visionHasDetector() && !alignment::scoringReady())
                {
                    m_state=MenuState::CardGrid;
                    m_showFirstRun=true;
                    return;
                }
                if(desc.rosterError)
                {
                    if(!desc.rosterError(m_settingChoices).empty())
                    {
                        interfaceSounds().playEffect("invalid");
                        return;
                    }
                }
                else if(getPlayerCount() == 0)
                {
                    interfaceSounds().playEffect("invalid");
                    m_showNoPlayersWarning = true;
                    return;
                }

                // Check if any "Teams" setting is enabled but no teams exist
                for(int s = 0; !desc.rosterError && s < settingCount; s++)
                {
                    if(desc.settings[s].name == "Teams" && m_settingChoices[s] > 0
                       && getTeamCount() == 0)
                    {
                        interfaceSounds().playEffect("invalid");
                        m_showNoTeamsWarning = true;
                        return;
                    }
                }

                // Start game with restart factory
                auto choices = m_settingChoices;
                auto factory = [desc, choices]() -> GamePtr {
                    return desc.createGame(choices);
                };
                auto game = factory();
                if(game)
                {
                    loadGame(game, factory);
                }
            }
            break;
        case SDLK_ESCAPE:
            m_state = MenuState::CardGrid;
            break;
        default:
            break;
    }
}


void MainMenu::renderGameSettings()
{
    FrameID fid = getFrameId();
    auto desc = m_audioSettings ? audioSettings() : getRegisteredGames()[m_selectedGameIndex];
    if(desc.updateSettings) desc.updateSettings(desc.settings,m_settingChoices);
    int settingCount = static_cast<int>(desc.settings.size());

    const UI::Canvas ui{fid, m_cardFontId, SETTINGS_Z};
    const UI::Canvas title{fid, m_titleFontId, SETTINGS_Z};
    constexpr float w = WINDOW_W - 2*SETTINGS_LEFT;
    const float rowsWidth = desc.preview ? w-560 : w;
    const float pitch = desc.preview ? std::min(ROW_HEIGHT,610.f/std::max(1,settingCount)) : ROW_HEIGHT;
    const float height = pitch-9;
    title.text(desc.name, SETTINGS_LEFT, 72, w, .90f);
    ui.text(desc.description, SETTINGS_LEFT, 139, w, .78f, Palette::TEXT_DIM);

    for(int i = 0; i < settingCount; ++i)
    {
        const bool active = i == m_settingsCursor;
        const float y = 194 + i * pitch;
        const auto choice = m_settingChoices[i];
        const auto& setting = desc.settings[i];
        ui.row(SETTINGS_LEFT, y, rowsWidth, height, active);
        ui.text(setting.name, SETTINGS_LEFT+28, y+height/2, rowsWidth*.44f, .88f);
        if(m_audioSettings)
        {
            for(size_t j = 0; j < 10; ++j)
                ui.box(838 + j*60, y+26, 50, 22, j >= choice ? Palette::LINE :
                    active ? Palette::SELECT : Palette::TEXT_DIM);
        }
        ui.text("<   " + setting.options[choice].label + "   >", SETTINGS_LEFT+rowsWidth-28, y+height/2,
                m_audioSettings ? 285 : rowsWidth*.50f, .88f, active ? Palette::SELECT : Palette::TEXT_DIM, UI::Align::Right);
    }
    if(desc.preview) desc.preview(ui,m_settingChoices,SETTINGS_LEFT+rowsWidth+32,194,528,settingCount*pitch-9);
    const bool ready = m_settingsCursor == settingCount;
    const float y = 220 + settingCount * pitch;
    ui.box(SETTINGS_LEFT, y, 404, 78, ready ? Palette::SELECT : Palette::BG_RAISED);
    ui.text(m_audioSettings ? "Done" : "Start Game", SETTINGS_LEFT+202, y+39, 360, .9f,
            ready ? Palette::BG : Palette::TEXT, UI::Align::Center);
    if(desc.rosterError)
    {
        const auto error = desc.rosterError(m_settingChoices);
        if(!error.empty()) ui.text(error, SETTINGS_LEFT+440, y+39, w-440, .76f, Palette::WARNING);
    }

    // Hints
    m_inputHints.render(fid, m_smallFontId, SETTINGS_LEFT, 945.0f, SETTINGS_Z, {
        {SDLK_UP,     GAMEPAD_ICON_LEFT_STICK,       "navigate"},
        {SDLK_LEFT,   GAMEPAD_ICON_LEFT_STICK,       "change"},
        {SDLK_RETURN, SDL_GAMEPAD_BUTTON_SOUTH,      "confirm"},
        {SDLK_ESCAPE, SDL_GAMEPAD_BUTTON_EAST,       "back"}
    });

    // ---- No-teams warning popup ----
    if(m_showNoTeamsWarning)
    {
        // Dark overlay
        auto overlay = std::make_shared<RenderShape>();
        overlay->m_type   = ShapeType::Box;
        overlay->m_color  = Palette::BG;
        overlay->m_x      = 0.0f;
        overlay->m_y      = 0.0f;
        overlay->m_z      = SETTINGS_Z + 80;
        overlay->m_width  = WINDOW_W;
        overlay->m_height = WINDOW_H;
        renderQueueAdd(fid, overlay);

        // Panel
        float panelW = 870.0f;
        float panelH = 210.0f;
        float panelX = (WINDOW_W - panelW) * 0.5f;
        float panelY = (WINDOW_H - panelH) * 0.5f - 45.0f;

        auto panel = std::make_shared<RenderShape>();
        panel->m_type   = ShapeType::Box;
        panel->m_color  = Palette::BG_PANEL;
        panel->m_x      = panelX;
        panel->m_y      = panelY;
        panel->m_z      = SETTINGS_Z + 81;
        panel->m_width  = panelW;
        panel->m_height = panelH;
        renderQueueAdd(fid, panel);

        // Warning text
        std::string msg1 = "Teams mode requires at least";
        std::string msg2 = "one team. Create teams in Player Settings.";

        TTF_Font* cardFont = getFont(m_cardFontId);

        auto line1 = std::make_shared<RenderText>();
        line1->m_text     = msg1;
        line1->m_color    = Palette::WARNING;
        line1->m_fontId   = m_cardFontId;
        line1->m_rotation = 0.0f;
        line1->m_scaleX   = 1.0f;
        line1->m_scaleY   = 1.0f;
        line1->m_z        = SETTINGS_Z + 82;
        line1->m_y        = panelY + 37.5f;
        int w1 = 0, h1 = 0;
        if(cardFont) TTF_GetStringSize(cardFont, msg1.c_str(), 0, &w1, &h1);
        line1->m_x = panelX + (panelW - w1) * 0.5f;
        renderQueueAdd(fid, line1);

        auto line2 = std::make_shared<RenderText>();
        line2->m_text     = msg2;
        line2->m_color    = Palette::WARNING;
        line2->m_fontId   = m_cardFontId;
        line2->m_rotation = 0.0f;
        line2->m_scaleX   = 1.0f;
        line2->m_scaleY   = 1.0f;
        line2->m_z        = SETTINGS_Z + 82;
        line2->m_y        = panelY + 90.0f;
        int w2 = 0, h2 = 0;
        if(cardFont) TTF_GetStringSize(cardFont, msg2.c_str(), 0, &w2, &h2);
        line2->m_x = panelX + (panelW - w2) * 0.5f;
        renderQueueAdd(fid, line2);

        // Dismiss hint
        std::string dismiss = "Press any key to dismiss";
        auto dismissText = std::make_shared<RenderText>();
        dismissText->m_text     = dismiss;
        dismissText->m_color    = Palette::TEXT_MUTED;
        dismissText->m_fontId   = m_smallFontId;
        dismissText->m_rotation = 0.0f;
        dismissText->m_scaleX   = 1.0f;
        dismissText->m_scaleY   = 1.0f;
        dismissText->m_z        = SETTINGS_Z + 82;
        dismissText->m_y        = panelY + 150.0f;
        TTF_Font* smallFont = getFont(m_smallFontId);
        int w3 = 0, h3 = 0;
        if(smallFont) TTF_GetStringSize(smallFont, dismiss.c_str(), 0, &w3, &h3);
        dismissText->m_x = panelX + (panelW - w3) * 0.5f;
        renderQueueAdd(fid, dismissText);
    }

    // ---- No-players warning popup ----
    if(m_showNoPlayersWarning)
    {
        auto npOverlay = std::make_shared<RenderShape>();
        npOverlay->m_type   = ShapeType::Box;
        npOverlay->m_color  = Palette::BG;
        npOverlay->m_x      = 0.0f;
        npOverlay->m_y      = 0.0f;
        npOverlay->m_z      = SETTINGS_Z + 80;
        npOverlay->m_width  = WINDOW_W;
        npOverlay->m_height = WINDOW_H;
        renderQueueAdd(fid, npOverlay);

        float npPanelW = 870.0f;
        float npPanelH = 180.0f;
        float npPanelX = (WINDOW_W - npPanelW) * 0.5f;
        float npPanelY = (WINDOW_H - npPanelH) * 0.5f - 45.0f;

        auto npPanel = std::make_shared<RenderShape>();
        npPanel->m_type   = ShapeType::Box;
        npPanel->m_color  = Palette::BG_PANEL;
        npPanel->m_x      = npPanelX;
        npPanel->m_y      = npPanelY;
        npPanel->m_z      = SETTINGS_Z + 81;
        npPanel->m_width  = npPanelW;
        npPanel->m_height = npPanelH;
        renderQueueAdd(fid, npPanel);

        std::string npMsg = "Add at least one player in Player Settings.";
        TTF_Font* cardFont = getFont(m_cardFontId);

        auto npText = std::make_shared<RenderText>();
        npText->m_text     = npMsg;
        npText->m_color    = Palette::WARNING;
        npText->m_fontId   = m_cardFontId;
        npText->m_rotation = 0.0f;
        npText->m_scaleX   = 1.0f;
        npText->m_scaleY   = 1.0f;
        npText->m_z        = SETTINGS_Z + 82;
        npText->m_y        = npPanelY + 37.5f;
        int npW = 0, npH = 0;
        if(cardFont) TTF_GetStringSize(cardFont, npMsg.c_str(), 0, &npW, &npH);
        npText->m_x = npPanelX + (npPanelW - npW) * 0.5f;
        renderQueueAdd(fid, npText);

        std::string npDismiss = "Press any key to dismiss";
        auto npDismissText = std::make_shared<RenderText>();
        npDismissText->m_text     = npDismiss;
        npDismissText->m_color    = Palette::TEXT_MUTED;
        npDismissText->m_fontId   = m_smallFontId;
        npDismissText->m_rotation = 0.0f;
        npDismissText->m_scaleX   = 1.0f;
        npDismissText->m_scaleY   = 1.0f;
        npDismissText->m_z        = SETTINGS_Z + 82;
        npDismissText->m_y        = npPanelY + 112.5f;
        TTF_Font* npSmallFont = getFont(m_smallFontId);
        int npDW = 0, npDH = 0;
        if(npSmallFont) TTF_GetStringSize(npSmallFont, npDismiss.c_str(), 0, &npDW, &npDH);
        npDismissText->m_x = npPanelX + (npPanelW - npDW) * 0.5f;
        renderQueueAdd(fid, npDismissText);
    }
}


// ============================================================================
// Player Settings sub-screen
// ============================================================================

/** Helper: compute the total number of selectable rows in the player settings screen. */
static int playerSettingsRowCount()
{
    // players + "Add Player" + teams + "Add Team"
    return getPlayerCount() + 1 + getTeamCount() + 1;
}

/** Helper: clamp the player settings scroll so cursor is visible. */
static constexpr int VISIBLE_SETTINGS_ROWS = 8;

static void clampPlayerSettingsScroll(int cursor, int& scroll)
{
    // Account for the visual divider taking a row of space.
    // The divider appears after the "Add Player" row (logical row = playerCount).
    // Visual row = logical row + (1 if past Add Player, to account for divider).
    int playerCount = getPlayerCount();
    int visualRow = cursor;
    if(cursor > playerCount)
    {
        visualRow = cursor + 1; // +1 for the divider
    }

    if(visualRow < scroll)
    {
        scroll = visualRow;
    }
    if(visualRow >= scroll + VISIBLE_SETTINGS_ROWS)
    {
        scroll = visualRow - VISIBLE_SETTINGS_ROWS + 1;
    }
    if(scroll < 0) scroll = 0;
}


/** Check if a player name is already used by another player (excluding excludeId). */
static bool isPlayerNameTaken(const std::string& name, PlayerID excludeId)
{
    uint8_t count = getPlayerCount();
    for(uint8_t i = 0; i < count; i++)
    {
        PlayerID pid = getPlayerByIndex(i);
        if(pid != excludeId && getPlayerName(pid) == name)
        {
            return true;
        }
    }
    return false;
}

/** Check if a team name is already used by another team (excluding excludeId). */
static bool isTeamNameTaken(const std::string& name, TeamID excludeId)
{
    uint8_t count = getTeamCount();
    for(uint8_t i = 0; i < count; i++)
    {
        TeamID tid = getTeamByIndex(i);
        if(tid != excludeId && getTeamName(tid) == name)
        {
            return true;
        }
    }
    return false;
}

/** Generate a unique player name like "Player 3" that doesn't collide. */
static std::string generateUniquePlayerName()
{
    for(int n = getPlayerCount() + 1; ; n++)
    {
        std::string candidate = "Player " + std::to_string(n);
        if(!isPlayerNameTaken(candidate, INVALID_PLAYER_ID))
        {
            return candidate;
        }
    }
}

/** Generate a unique team name like "Team 2" that doesn't collide. */
static std::string generateUniqueTeamName()
{
    for(int n = getTeamCount() + 1; ; n++)
    {
        std::string candidate = "Team " + std::to_string(n);
        if(!isTeamNameTaken(candidate, INVALID_TEAM_ID))
        {
            return candidate;
        }
    }
}


void MainMenu::handlePlayerSettingsKey(uint32_t keycode)
{
    uint8_t playerCount = getPlayerCount();
    uint8_t teamCount = getTeamCount();
    int totalRows = playerSettingsRowCount();

    // Row ranges:
    // 0..playerCount-1              = player rows
    // playerCount                   = "Add Player"
    // playerCount+1..playerCount+teamCount = team rows
    // playerCount+teamCount+1       = "Add Team"

    // Dismiss warnings on any key
    if(m_showEmptyTeamWarning || m_showDuplicateNameWarning)
    {
        m_showEmptyTeamWarning = false;
        m_showDuplicateNameWarning = false;
        return;
    }

    bool onPlayerRow    = (m_playerCursor < playerCount);
    bool onAddPlayer    = (m_playerCursor == playerCount);
    bool onTeamRow      = (m_playerCursor > playerCount && m_playerCursor <= playerCount + teamCount);
    bool onAddTeam      = (m_playerCursor == playerCount + teamCount + 1);
    (void)onAddPlayer; // used implicitly below
    (void)onAddTeam;

    // If virtual keyboard is open, route input there
    if(m_virtualKeyboard.isOpen())
    {
        VirtualKeyboardResult result = m_virtualKeyboard.handleKey(keycode);
        if(result == VirtualKeyboardResult::Confirmed)
        {
            std::string newName = m_virtualKeyboard.getText();
            if(m_renaming)
            {
                PlayerID pid = getPlayerByIndex(static_cast<uint8_t>(m_playerCursor));
                if(pid != INVALID_PLAYER_ID)
                {
                    if(!newName.empty() && isPlayerNameTaken(newName, pid))
                    {
                        interfaceSounds().playEffect("invalid");
                        m_showDuplicateNameWarning = true;
                    }
                    else if(!newName.empty())
                    {
                        setPlayerName(pid, newName);
                    }
                }
                m_renaming = false;
            }
            else if(m_renamingTeam)
            {
                int teamIdx = m_playerCursor - playerCount - 1;
                TeamID tid = getTeamByIndex(static_cast<uint8_t>(teamIdx));
                if(tid != INVALID_TEAM_ID)
                {
                    if(!newName.empty() && isTeamNameTaken(newName, tid))
                    {
                        interfaceSounds().playEffect("invalid");
                        m_showDuplicateNameWarning = true;
                    }
                    else if(!newName.empty())
                    {
                        setTeamName(tid, newName);
                    }
                }
                m_renamingTeam = false;
            }
            m_virtualKeyboard.close();
        }
        else if(result == VirtualKeyboardResult::Cancelled)
        {
            m_renaming = false;
            m_renamingTeam = false;
            m_virtualKeyboard.close();
        }
        return;
    }

    // Physical keyboard rename mode (player)
    if(m_renaming)
    {
        switch(keycode)
        {
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
            {
                if(!m_renameBuffer.empty())
                {
                    PlayerID pid = getPlayerByIndex(static_cast<uint8_t>(m_playerCursor));
                    if(pid != INVALID_PLAYER_ID)
                    {
                        if(isPlayerNameTaken(m_renameBuffer, pid))
                        {
                            interfaceSounds().playEffect("invalid");
                            m_showDuplicateNameWarning = true;
                        }
                        else
                        {
                            setPlayerName(pid, m_renameBuffer);
                        }
                    }
                }
                m_renaming = false;
                SDL_StopTextInput(SDL_GetKeyboardFocus());
                break;
            }
            case SDLK_ESCAPE:
                m_renaming = false;
                SDL_StopTextInput(SDL_GetKeyboardFocus());
                break;
            case SDLK_BACKSPACE:
                if(!m_renameBuffer.empty())
                {
                    m_renameBuffer.pop_back();
                }
                break;
            default:
                break;
        }
        return;
    }

    // Physical keyboard rename mode (team)
    if(m_renamingTeam)
    {
        switch(keycode)
        {
            case SDLK_RETURN:
            case SDLK_KP_ENTER:
            {
                if(!m_teamRenameBuffer.empty())
                {
                    int teamIdx = m_playerCursor - playerCount - 1;
                    TeamID tid = getTeamByIndex(static_cast<uint8_t>(teamIdx));
                    if(tid != INVALID_TEAM_ID)
                    {
                        if(isTeamNameTaken(m_teamRenameBuffer, tid))
                        {
                            interfaceSounds().playEffect("invalid");
                            m_showDuplicateNameWarning = true;
                        }
                        else
                        {
                            setTeamName(tid, m_teamRenameBuffer);
                        }
                    }
                }
                m_renamingTeam = false;
                SDL_StopTextInput(SDL_GetKeyboardFocus());
                break;
            }
            case SDLK_ESCAPE:
                m_renamingTeam = false;
                SDL_StopTextInput(SDL_GetKeyboardFocus());
                break;
            case SDLK_BACKSPACE:
                if(!m_teamRenameBuffer.empty())
                {
                    m_teamRenameBuffer.pop_back();
                }
                break;
            default:
                break;
        }
        return;
    }

    // Normal navigation
    switch(keycode)
    {
        case SDLK_UP:
            m_playerCursor--;
            if(m_playerCursor < 0) m_playerCursor = totalRows - 1;
            clampPlayerSettingsScroll(m_playerCursor, m_playerSettingsScroll);
            break;
        case SDLK_DOWN:
            m_playerCursor++;
            if(m_playerCursor >= totalRows) m_playerCursor = 0;
            clampPlayerSettingsScroll(m_playerCursor, m_playerSettingsScroll);
            break;
        case SDLK_LEFT:
            // Cycle team assignment backward on player rows
            if(onPlayerRow && teamCount > 0)
            {
                PlayerID pid = getPlayerByIndex(static_cast<uint8_t>(m_playerCursor));
                if(pid != INVALID_PLAYER_ID)
                {
                    TeamID currentTeam = getPlayerTeam(pid);
                    // Find index of current team, then cycle backward
                    for(uint8_t t = 0; t < teamCount; t++)
                    {
                        if(getTeamByIndex(t) == currentTeam)
                        {
                            uint8_t prevIdx = (t == 0) ? teamCount - 1 : t - 1;
                            const Status status = setPlayerTeam(pid, getTeamByIndex(prevIdx));
                            interfaceSounds().playEffect(status == STATUS_OK ? "team" : "invalid");
                            break;
                        }
                    }
                }
            }
            break;
        case SDLK_RIGHT:
            // Cycle team assignment forward on player rows
            if(onPlayerRow && teamCount > 0)
            {
                PlayerID pid = getPlayerByIndex(static_cast<uint8_t>(m_playerCursor));
                if(pid != INVALID_PLAYER_ID)
                {
                    TeamID currentTeam = getPlayerTeam(pid);
                    for(uint8_t t = 0; t < teamCount; t++)
                    {
                        if(getTeamByIndex(t) == currentTeam)
                        {
                            uint8_t nextIdx = (t + 1) % teamCount;
                            const Status status = setPlayerTeam(pid, getTeamByIndex(nextIdx));
                            interfaceSounds().playEffect(status == STATUS_OK ? "team" : "invalid");
                            break;
                        }
                    }
                }
            }
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
            if(onPlayerRow)
            {
                // Start renaming this player
                PlayerID pid = getPlayerByIndex(static_cast<uint8_t>(m_playerCursor));
                if(pid != INVALID_PLAYER_ID)
                {
                    m_renaming = true;
                    m_renameBuffer = getPlayerName(pid);
                    if(getLastInputDevice() == InputDevice::Gamepad)
                    {
                        m_virtualKeyboard.open(m_renameBuffer, MAX_NAME_LEN);
                    }
                    else
                    {
                        SDL_StartTextInput(SDL_GetKeyboardFocus());
                    }
                }
            }
            else if(onAddPlayer)
            {
                const auto player = createPlayer(generateUniquePlayerName());
                interfaceSounds().playEffect(player != INVALID_PLAYER_ID ? "join" : "invalid");
            }
            else if(onTeamRow)
            {
                // Start renaming this team
                int teamIdx = m_playerCursor - playerCount - 1;
                TeamID tid = getTeamByIndex(static_cast<uint8_t>(teamIdx));
                if(tid != INVALID_TEAM_ID)
                {
                    m_renamingTeam = true;
                    m_teamRenameBuffer = getTeamName(tid);
                    if(getLastInputDevice() == InputDevice::Gamepad)
                    {
                        m_virtualKeyboard.open(m_teamRenameBuffer, MAX_NAME_LEN);
                    }
                    else
                    {
                        SDL_StartTextInput(SDL_GetKeyboardFocus());
                    }
                }
            }
            else if(onAddTeam)
            {
                const auto team = createTeam(generateUniqueTeamName());
                interfaceSounds().playEffect(team != INVALID_TEAM_ID ? "team" : "invalid");
            }
            break;
        case SDLK_DELETE:
        case SDLK_BACKSPACE:
            if(onPlayerRow)
            {
                PlayerID pid = getPlayerByIndex(static_cast<uint8_t>(m_playerCursor));
                if(pid != INVALID_PLAYER_ID)
                {
                    removePlayer(pid);
                    int newTotal = playerSettingsRowCount();
                    if(m_playerCursor >= newTotal)
                    {
                        m_playerCursor = newTotal - 1;
                    }
                    clampPlayerSettingsScroll(m_playerCursor, m_playerSettingsScroll);
                }
            }
            else if(onTeamRow)
            {
                int teamIdx = m_playerCursor - playerCount - 1;
                TeamID tid = getTeamByIndex(static_cast<uint8_t>(teamIdx));
                if(tid != INVALID_TEAM_ID)
                {
                    removeTeam(tid);
                    int newTotal = playerSettingsRowCount();
                    if(m_playerCursor >= newTotal)
                    {
                        m_playerCursor = newTotal - 1;
                    }
                    clampPlayerSettingsScroll(m_playerCursor, m_playerSettingsScroll);
                }
            }
            break;
        case SDLK_ESCAPE:
        {
            // Validate: if teams exist, every team must have at least 1 player
            if(teamCount > 0)
            {
                for(uint8_t t = 0; t < teamCount; t++)
                {
                    TeamID tid = getTeamByIndex(t);
                    if(getPlayerIndicesForTeam(tid).empty())
                    {
                        interfaceSounds().playEffect("invalid");
                        m_showEmptyTeamWarning = true;
                        return;
                    }
                }
            }
            m_state = MenuState::CardGrid;
            break;
        }
        default:
            break;
    }
}


void MainMenu::renderPlayerSettings()
{
    FrameID fid = getFrameId();
    uint8_t playerCount = getPlayerCount();
    uint8_t teamCount = getTeamCount();
    TTF_Font* cardFont = getFont(m_cardFontId);

    const UI::Canvas ui{fid, m_cardFontId, SETTINGS_Z};
    UI::Canvas{fid, m_titleFontId, SETTINGS_Z}.text("Player Settings", SETTINGS_LEFT, 72, 1400, .90f);
    ui.text("Players", SETTINGS_LEFT, 135, 600, .75f, Palette::SELECT);

    // Visual rows are laid out as:
    //   0..playerCount-1              = player rows
    //   playerCount                   = "Add Player"
    //   playerCount+1                 = divider / "Teams" header (visual only)
    //   playerCount+2..+1+teamCount   = team rows
    //   playerCount+2+teamCount       = "Add Team"
    // But logical (selectable) cursor rows skip the divider:
    //   0..playerCount-1              = player rows
    //   playerCount                   = "Add Player"
    //   playerCount+1..+teamCount     = team rows
    //   playerCount+teamCount+1       = "Add Team"

    // Helper: convert logical cursor row to visual row (accounting for divider)
    auto logicalToVisualRow = [&](int logical) -> int {
        if(logical > playerCount)
        {
            return logical + 1; // +1 for divider
        }
        return logical;
    };

    float contentStartY = SETTINGS_TOP + 15.0f;

    // ---- Player rows ----
    for(uint8_t i = 0; i < playerCount; i++)
    {
        int visualRow = logicalToVisualRow(i);
        int screenRow = visualRow - m_playerSettingsScroll;
        if(screenRow < 0 || screenRow >= VISIBLE_SETTINGS_ROWS) continue;

        float rowY = contentStartY + screenRow * ROW_HEIGHT;
        bool isSelected = (static_cast<int>(i) == m_playerCursor);

        // Row highlight
        ui.row(SETTINGS_LEFT - 15, rowY - 7.5f,
            WINDOW_W - 2 * SETTINGS_LEFT + 30, ROW_HEIGHT - 6, isSelected);

        PlayerID pid = getPlayerByIndex(i);
        std::string name;
        if(m_renaming && isSelected)
        {
            if(m_virtualKeyboard.isOpen())
            {
                name = m_virtualKeyboard.getText() + "_";
            }
            else
            {
                name = m_renameBuffer + "_";
            }
        }
        else
        {
            name = (pid != INVALID_PLAYER_ID) ? getPlayerName(pid) : "???";
        }

        float boxY = rowY - 7.5f;
        float boxH = ROW_HEIGHT - 6.0f;
        ui.text(name, SETTINGS_LEFT+12, boxY+boxH/2, 704, .91f, isSelected ? Palette::TEXT : Palette::TEXT_DIM);

        // Team assignment label (right side)
        if(teamCount > 0 && pid != INVALID_PLAYER_ID && !m_renaming)
        {
            TeamID tid = getPlayerTeam(pid);
            std::string teamLabel;
            if(isSelected)
            {
                teamLabel = "<  " + getTeamName(tid) + "  >";
            }
            else
            {
                teamLabel = getTeamName(tid);
            }

            ui.text(teamLabel, OPTION_X, boxY+boxH/2, 396, .86f, isSelected ? Palette::SELECT : Palette::TEXT_MUTED);
        }

        // Action hints for selected player row (not renaming)
        if(isSelected && !m_renaming)
        {
            float hintsX = (teamCount > 0) ? OPTION_X + 420.0f : OPTION_X;
            float hintsY = boxY + (boxH - 54.0f) * 0.5f;
            m_inputHints.render(fid, m_smallFontId, hintsX, hintsY, SETTINGS_Z, {
                {SDLK_RETURN, SDL_GAMEPAD_BUTTON_SOUTH, "rename"},
                {SDLK_DELETE, SDL_GAMEPAD_BUTTON_WEST,  "remove"}
            });
        }
    }

    // ---- "Add Player" row ----
    {
        int visualRow = logicalToVisualRow(playerCount);
        int screenRow = visualRow - m_playerSettingsScroll;
        if(screenRow >= 0 && screenRow < VISIBLE_SETTINGS_ROWS)
        {
            float rowY = contentStartY + screenRow * ROW_HEIGHT;
            bool isSelected = (m_playerCursor == playerCount);
            float addBoxY = rowY - 7.5f;
            float addBoxH = ROW_HEIGHT - 6.0f;

            if(isSelected) ui.row(SETTINGS_LEFT-15, addBoxY, 450, addBoxH, true);
            ui.text("+ Add Player", SETTINGS_LEFT+12, addBoxY+addBoxH/2, 378, .91f,
                    isSelected ? Palette::SELECT : Palette::TEXT_DIM);
        }
    }

    // ---- Divider / "Teams" header (visual row = playerCount + 1) ----
    {
        int dividerVisualRow = playerCount + 1;
        int screenRow = dividerVisualRow - m_playerSettingsScroll;
        if(screenRow >= 0 && screenRow < VISIBLE_SETTINGS_ROWS)
        {
            float divY = contentStartY + screenRow * ROW_HEIGHT;

            // Divider line
            auto line = std::make_shared<RenderShape>();
            line->m_type   = ShapeType::Box;
            line->m_color  = Palette::LINE;
            line->m_x      = SETTINGS_LEFT - 15.0f;
            line->m_y      = divY + 7.5f;
            line->m_z      = SETTINGS_Z;
            line->m_width  = WINDOW_W - 2 * SETTINGS_LEFT + 30.0f;
            line->m_height = 3.0f;
            renderQueueAdd(fid, line);

            // "Teams" header text
            auto header = std::make_shared<RenderText>();
            header->m_text     = "Teams";
            header->m_color    = Palette::SELECT;
            header->m_fontId   = m_smallFontId;
            header->m_rotation = 0.0f;
            header->m_scaleX   = 1.0f;
            header->m_scaleY   = 1.0f;
            header->m_x        = SETTINGS_LEFT;
            header->m_y        = divY + 27.0f;
            header->m_z        = SETTINGS_Z + 1;
            renderQueueAdd(fid, header);
        }
    }

    // ---- Team rows ----
    for(uint8_t t = 0; t < teamCount; t++)
    {
        int logicalRow = playerCount + 1 + t;
        int visualRow = logicalToVisualRow(logicalRow);
        int screenRow = visualRow - m_playerSettingsScroll;
        if(screenRow < 0 || screenRow >= VISIBLE_SETTINGS_ROWS) continue;

        float rowY = contentStartY + screenRow * ROW_HEIGHT;
        bool isSelected = (logicalRow == m_playerCursor);

        ui.row(SETTINGS_LEFT - 15, rowY - 7.5f,
            WINDOW_W - 2 * SETTINGS_LEFT + 30, ROW_HEIGHT - 6, isSelected);

        TeamID tid = getTeamByIndex(t);
        std::string teamName;
        if(m_renamingTeam && isSelected)
        {
            if(m_virtualKeyboard.isOpen())
            {
                teamName = m_virtualKeyboard.getText() + "_";
            }
            else
            {
                teamName = m_teamRenameBuffer + "_";
            }
        }
        else
        {
            teamName = (tid != INVALID_TEAM_ID) ? getTeamName(tid) : "???";
        }

        float boxY = rowY - 7.5f;
        float boxH = ROW_HEIGHT - 6.0f;
        ui.text(teamName, SETTINGS_LEFT+12, boxY+boxH/2, 704, .91f, isSelected ? Palette::TEXT : Palette::TEXT_DIM);

        // Action hints for selected team row (not renaming)
        if(isSelected && !m_renamingTeam)
        {
            float hintsY = boxY + (boxH - 54.0f) * 0.5f;
            m_inputHints.render(fid, m_smallFontId, OPTION_X, hintsY, SETTINGS_Z, {
                {SDLK_RETURN, SDL_GAMEPAD_BUTTON_SOUTH, "rename"},
                {SDLK_DELETE, SDL_GAMEPAD_BUTTON_WEST,  "remove"}
            });
        }
    }

    // ---- "Add Team" row ----
    {
        int logicalRow = playerCount + teamCount + 1;
        int visualRow = logicalToVisualRow(logicalRow);
        int screenRow = visualRow - m_playerSettingsScroll;
        if(screenRow >= 0 && screenRow < VISIBLE_SETTINGS_ROWS)
        {
            float rowY = contentStartY + screenRow * ROW_HEIGHT;
            bool isSelected = (m_playerCursor == logicalRow);
            float addBoxY = rowY - 7.5f;
            float addBoxH = ROW_HEIGHT - 6.0f;

            if(isSelected) ui.row(SETTINGS_LEFT-15, addBoxY, 450, addBoxH, true);
            ui.text("+ Add Team", SETTINGS_LEFT+12, addBoxY+addBoxH/2, 378, .91f,
                    isSelected ? Palette::SELECT : Palette::TEXT_DIM);
        }
    }

    // ---- Bottom hints and overlays ----
    if(m_virtualKeyboard.isOpen())
    {
        m_virtualKeyboard.render(fid, SETTINGS_Z + 90);
    }
    else if(m_renaming || m_renamingTeam)
    {
        m_inputHints.render(fid, m_smallFontId, SETTINGS_LEFT, 945.0f, SETTINGS_Z, {
            {SDLK_RETURN, SDL_GAMEPAD_BUTTON_SOUTH, "confirm"},
            {SDLK_ESCAPE, SDL_GAMEPAD_BUTTON_EAST,  "cancel"}
        });
    }
    else
    {
        bool onPlayerRow = (m_playerCursor < playerCount);
        std::vector<InputHint> hints = {
            {SDLK_UP,     GAMEPAD_ICON_LEFT_STICK,    "navigate"},
            {SDLK_RETURN, SDL_GAMEPAD_BUTTON_SOUTH,   "select"},
            {SDLK_ESCAPE, SDL_GAMEPAD_BUTTON_EAST,    "back"}
        };
        if(onPlayerRow && teamCount > 0)
        {
            hints.insert(hints.begin() + 1, {SDLK_LEFT, GAMEPAD_ICON_LEFT_STICK, "team"});
        }
        m_inputHints.render(fid, m_smallFontId, SETTINGS_LEFT, 945.0f, SETTINGS_Z, hints);
    }

    // ---- Warning popups ----
    bool showWarning = m_showEmptyTeamWarning || m_showDuplicateNameWarning;
    std::string warningLine1;
    std::string warningLine2;
    if(m_showEmptyTeamWarning)
    {
        warningLine1 = "Every team must have at least";
        warningLine2 = "one player assigned to it.";
    }
    else if(m_showDuplicateNameWarning)
    {
        warningLine1 = "That name is already taken.";
        warningLine2 = "Names must be unique.";
    }

    if(showWarning)
    {
        // Dark overlay
        auto overlay = std::make_shared<RenderShape>();
        overlay->m_type   = ShapeType::Box;
        overlay->m_color  = Palette::BG;
        overlay->m_x      = 0.0f;
        overlay->m_y      = 0.0f;
        overlay->m_z      = SETTINGS_Z + 80;
        overlay->m_width  = WINDOW_W;
        overlay->m_height = WINDOW_H;
        renderQueueAdd(fid, overlay);

        // Panel
        float panelW = 750.0f;
        float panelH = 210.0f;
        float panelX = (WINDOW_W - panelW) * 0.5f;
        float panelY = (WINDOW_H - panelH) * 0.5f - 45.0f;

        auto panel = std::make_shared<RenderShape>();
        panel->m_type   = ShapeType::Box;
        panel->m_color  = Palette::BG_PANEL;
        panel->m_x      = panelX;
        panel->m_y      = panelY;
        panel->m_z      = SETTINGS_Z + 81;
        panel->m_width  = panelW;
        panel->m_height = panelH;
        renderQueueAdd(fid, panel);

        // Warning text
        std::string msg1 = warningLine1;
        std::string msg2 = warningLine2;

        auto line1 = std::make_shared<RenderText>();
        line1->m_text     = msg1;
        line1->m_color    = Palette::WARNING;
        line1->m_fontId   = m_cardFontId;
        line1->m_rotation = 0.0f;
        line1->m_scaleX   = 1.0f;
        line1->m_scaleY   = 1.0f;
        line1->m_z        = SETTINGS_Z + 82;
        line1->m_y        = panelY + 37.5f;
        // Center horizontally
        int w1 = 0, h1 = 0;
        if(cardFont) TTF_GetStringSize(cardFont, msg1.c_str(), 0, &w1, &h1);
        line1->m_x = panelX + (panelW - w1) * 0.5f;
        renderQueueAdd(fid, line1);

        auto line2 = std::make_shared<RenderText>();
        line2->m_text     = msg2;
        line2->m_color    = Palette::WARNING;
        line2->m_fontId   = m_cardFontId;
        line2->m_rotation = 0.0f;
        line2->m_scaleX   = 1.0f;
        line2->m_scaleY   = 1.0f;
        line2->m_z        = SETTINGS_Z + 82;
        line2->m_y        = panelY + 90.0f;
        int w2 = 0, h2 = 0;
        if(cardFont) TTF_GetStringSize(cardFont, msg2.c_str(), 0, &w2, &h2);
        line2->m_x = panelX + (panelW - w2) * 0.5f;
        renderQueueAdd(fid, line2);

        // Dismiss hint
        std::string dismiss = "Press any key to dismiss";
        auto dismissText = std::make_shared<RenderText>();
        dismissText->m_text     = dismiss;
        dismissText->m_color    = Palette::TEXT_MUTED;
        dismissText->m_fontId   = m_smallFontId;
        dismissText->m_rotation = 0.0f;
        dismissText->m_scaleX   = 1.0f;
        dismissText->m_scaleY   = 1.0f;
        dismissText->m_z        = SETTINGS_Z + 82;
        dismissText->m_y        = panelY + 150.0f;
        TTF_Font* smallFont = getFont(m_smallFontId);
        int w3 = 0, h3 = 0;
        if(smallFont) TTF_GetStringSize(smallFont, dismiss.c_str(), 0, &w3, &h3);
        dismissText->m_x = panelX + (panelW - w3) * 0.5f;
        renderQueueAdd(fid, dismissText);
    }
}
