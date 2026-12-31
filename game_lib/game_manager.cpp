/**
 * game_manager.cpp
 *
 * Implementation of the game manager module.
 */

#include <SDL3/SDL.h>
#include <SDL3/SDL_keycode.h>
#include <SDL3/SDL_gamepad.h>
#include <SDL3_ttf/SDL_ttf.h>
#include <string>
#include <vector>
#include "common_inc.hpp"
#include "frame/frame.hpp"
#include "frame/render_queue.hpp"
#include "game_lib/game_helpers.hpp"
#include "game_lib/ui.hpp"
#include "game_lib/sound_player.hpp"
#include "game_lib/game_manager.hpp"
#include "game_lib/components/render_shape.hpp"
#include "game_lib/components/render_text.hpp"
#include "games/main_menu.hpp"
#include "game_manager_class.hpp"
#include "vision/vision.hpp"
#include "vision/vision_link.hpp"
#include "players/players.hpp"

namespace {
constexpr float MISS_X = GameLayout::RIGHT_PANEL_X;
constexpr float MISS_Y = GameLayout::BAR_Y - 60.f;
constexpr float MISS_W = 278.f;
constexpr float MISS_H = 56.f;
}


// ============================================================================
// Game base class
// ============================================================================

Game::Game(const std::string& pName)
    : m_name(pName)
{
}


Game::~Game()
{
}


std::string Game::getName() const
{
    return m_name;
}


FrameID Game::getFrameId() const
{
    return m_frameId;
}


void Game::onDartLanded()
{
    m_dartLandedCount.fetch_add(1, std::memory_order_release);
}


void Game::onDartPositionCalculated(float angle, float normalizedRadius)
{
    std::lock_guard<std::mutex> lock(m_dartPositionMutex);
    m_dartPositionQueue.push({angle, normalizedRadius});
}


uint32_t Game::consumeDartLandedCount()
{
    return m_dartLandedCount.exchange(0, std::memory_order_acquire);
}


bool Game::popDartPosition(DartPosition& out)
{
    std::lock_guard<std::mutex> lock(m_dartPositionMutex);
    if(m_dartPositionQueue.empty())
    {
        return false;
    }
    out = m_dartPositionQueue.front();
    m_dartPositionQueue.pop();
    return true;
}


void Game::onDartsCollected()
{
    // Capture this turn's budget. A miss can synchronously start the next
    // turn, so stop when a game replenishes the available throws.
    const GameBarInfo original=getBarInfo();
    if(original.state!=GameState::PlayerTurn) return;
    const int remaining=std::min<int>(original.throwsRemaining,16);
    for(int skipped=0;skipped<remaining;++skipped)
    {
        const GameBarInfo before=getBarInfo();
        if(before.state!=GameState::PlayerTurn || before.throwsRemaining==0 ||
           before.playerName!=original.playerName) break;
        onMissedThrow();
        const GameBarInfo after=getBarInfo();
        if(after.throwsRemaining>=before.throwsRemaining) break;
    }
}


// ============================================================================
// GameManager class
// ============================================================================

static constexpr size_t WINDOW_WIDTH  = 1920;
static constexpr size_t WINDOW_HEIGHT = 1080;


GameManager::GameManager()
    : m_initialized(false), m_currentGame(nullptr),
      m_lastTickNs(0), m_frameId(INVALID_FRAME_ID), m_barFontId(INVALID_FONT_ID),
      m_pauseFontId(INVALID_FONT_ID)
#ifdef TREBLOTRON_SHOW_FPS
    , m_fpsFontId(INVALID_FONT_ID), m_fpsAccumulator(0.0f), m_fpsFrameCount(0), m_fpsDisplay(0)
#endif
{
}


GameManager::~GameManager()
{
    shutdown();
}


Status GameManager::initialize()
{
    if(m_initialized)
    {
        LOG_ERROR(GAME_MANAGER_LOG_ID, "Game Manager already initialized");
        return STATUS_ERROR_INVALID_STATE;
    }

    // Create the main window
    Status stat = createNewFrame("Treblotron", WINDOW_WIDTH, WINDOW_HEIGHT, m_frameId);
    if(IS_STATUS_NOT_OK(stat))
    {
        LOG_ERROR(GAME_MANAGER_LOG_ID, "Failed to create main window");
        return stat;
    }

    // On real-camera builds (local inference / network client) we run on a cabinet
    // display, so come up fullscreen. The sim build is used for development
    // on a desktop where a windowed mode is more useful.
#ifndef TREBLOTRON_USE_SIM
    setFrameFullscreen(m_frameId, true);
#endif

    // Set logical presentation so all game code uses 1920x1080 coordinates.
    // SDL auto-scales to the actual monitor resolution (letterboxed).
    SDL_SetRenderLogicalPresentation(getFrameRenderer(m_frameId),
        WINDOW_WIDTH, WINDOW_HEIGHT, SDL_LOGICAL_PRESENTATION_LETTERBOX);

    // Load the status bar font
    m_barFontId = loadFont("assets/fonts/Roboto-Regular.ttf", 63.0f);
    if(m_barFontId == INVALID_FONT_ID)
    {
        LOG_ERROR(GAME_MANAGER_LOG_ID, "Failed to load bar font");
        deleteFrame(m_frameId);
        m_frameId = INVALID_FRAME_ID;
        return STATUS_ERROR_GENERIC;
    }

    // Load the pause menu font
    m_pauseFontId = loadFont("assets/fonts/Roboto-Regular.ttf", 42.0f);
    if(m_pauseFontId == INVALID_FONT_ID)
    {
        LOG_WARNING(GAME_MANAGER_LOG_ID, "Failed to load pause menu font");
    }

    // The address editor needs its fonts before it can draw anything. Without
    // this it still paints its full-width backdrop but every key and label is
    // invisible, which looks like a bare dark box swallowing the lower screen.
    {
        const FontID kbFont = (m_pauseFontId != INVALID_FONT_ID) ? m_pauseFontId : m_barFontId;
        m_settingsKeyboard.init(kbFont, kbFont);
    }

    // Shortcut to the vision settings.
    //
    // Was live only while the link was down, back when the screen held nothing
    // but a server address — there was no reason to open it while connected.
    // Now that the detection thresholds are on it, the moment you want it most
    // is mid-leg with everything connected and a dart being counted twice, so
    // it is bound whenever a game is running.
    //
    // Except on the simulated source, which has neither a server nor a
    // threshold: there the screen would be a panel containing only "Close", and
    // a shortcut to that is worse than no shortcut.
    const bool settingsShortcut = visionHasDetector();
    constexpr uint32_t SETTINGS_KEY = SDLK_F1;
    constexpr uint8_t  SETTINGS_GAMEPAD_BUTTON = SDL_GAMEPAD_BUTTON_BACK;

    // Register input handlers — GameManager owns these and forwards to games
    registerFrameKeyHandler(m_frameId, [this, settingsShortcut](FrameID, uint32_t keycode, bool pressed) {
        if(keycode == SDLK_M)
        {
            const bool repeated = pressed && m_missHeld;
            m_missHeld = pressed;
            if(repeated) return;
        }
        if(!m_currentGame) return;
        if(!pressed) { m_currentGame->onKeyUp(keycode); return; }

        if(m_settingsOpen)
        {
            handleSettingsKey(keycode);
            return;
        }

        if(settingsShortcut && keycode == SETTINGS_KEY)
        {
            openSettings();
            return;
        }

        if(m_paused)
        {
            handlePauseKey(keycode);
            return;
        }

        if(keycode == SDLK_ESCAPE && m_currentGame->isPauseable())
        {
            m_paused = true;
            m_pauseCursor = 0;
            m_pauseStatus.clear();
            return;
        }

        if(keycode == SDLK_M && markMiss()) return;

        m_currentGame->onKeyDown(keycode);
    });

    registerFrameGamepadButtonHandler(m_frameId, [this, settingsShortcut](FrameID, uint8_t button, bool pressed) {
        if(!m_currentGame) return;
        if(!pressed) { m_currentGame->onGamepadButton(button, false); return; }

        if(m_settingsOpen)
        {
            switch(button)
            {
                case SDL_GAMEPAD_BUTTON_DPAD_UP:    handleSettingsKey(SDLK_UP);     break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN:  handleSettingsKey(SDLK_DOWN);   break;
                case SDL_GAMEPAD_BUTTON_DPAD_LEFT:  handleSettingsKey(SDLK_LEFT);   break;
                case SDL_GAMEPAD_BUTTON_DPAD_RIGHT: handleSettingsKey(SDLK_RIGHT);  break;
                case SDL_GAMEPAD_BUTTON_SOUTH:      handleSettingsKey(SDLK_RETURN); break;
                case SDL_GAMEPAD_BUTTON_EAST:       handleSettingsKey(SDLK_ESCAPE); break;
                case SDL_GAMEPAD_BUTTON_BACK:       handleSettingsKey(SDLK_ESCAPE); break;
                default: break;
            }
            return;
        }

        if(settingsShortcut && button == SETTINGS_GAMEPAD_BUTTON)
        {
            openSettings();
            return;
        }

        if(m_paused)
        {
            switch(button)
            {
                case SDL_GAMEPAD_BUTTON_DPAD_UP:    handlePauseKey(SDLK_UP);     break;
                case SDL_GAMEPAD_BUTTON_DPAD_DOWN:  handlePauseKey(SDLK_DOWN);   break;
                case SDL_GAMEPAD_BUTTON_SOUTH:      handlePauseKey(SDLK_RETURN); break;
                case SDL_GAMEPAD_BUTTON_START:       handlePauseKey(SDLK_ESCAPE); break;
                default: break;
            }
            return;
        }

        if(button == SDL_GAMEPAD_BUTTON_START && m_currentGame->isPauseable())
        {
            m_paused = true;
            m_pauseCursor = 0;
            m_pauseStatus.clear();
            return;
        }

        if(button == SDL_GAMEPAD_BUTTON_WEST && markMiss()) return;

        m_currentGame->onGamepadButton(button, pressed);
    });

    registerFrameTextHandler(m_frameId, [this](FrameID, const char* text) {
        if(m_settingsOpen)
        {
            // Physical keyboard types straight into the address field, so a
            // Pi with a keyboard attached doesn't have to peck at the on-screen
            // one. The virtual keyboard stays visible for controller use.
            // The on-screen keyboard keeps its own buffer; the physical path
            // types into m_settingsBuffer.
            if(m_settingsKeyboard.isOpen()) m_settingsKeyboard.handleTextInput(text);
            else                            handleSettingsText(text);
            return;
        }
        if(m_paused || !m_currentGame) return;
        m_currentGame->onTextInput(text);
    });

    // Load input hint icons for the pause instruction
    m_inputHints.init();

    m_currentGame = nullptr;
    m_lastTickNs = SDL_GetTicksNS();

#ifdef TREBLOTRON_SHOW_FPS
    m_fpsFontId = loadFont("assets/fonts/Roboto-Regular.ttf", 24.0f);
    if(m_fpsFontId == INVALID_FONT_ID)
    {
        LOG_WARNING(GAME_MANAGER_LOG_ID, "Failed to load FPS font — FPS display disabled");
    }
#endif

    loadAudioSettings();
    interfaceSounds().load("assets/audio/interface", 4, AudioGroup::Interface);
    m_lastLink = VisionLinkState::NotApplicable;
    m_initialized = true;

    LOG_INFO(GAME_MANAGER_LOG_ID, "Game Manager initialized");
    return STATUS_OK;
}


void GameManager::shutdown()
{
    if(!m_initialized)
    {
        return;
    }

    // Unregister input handlers
    unregisterFrameTextHandler(m_frameId);
    unregisterFrameGamepadButtonHandler(m_frameId);
    unregisterFrameKeyHandler(m_frameId);

    // Unload current game
    if(m_currentGame != nullptr)
    {
        m_currentGame->shutdown();
        m_currentGame = nullptr;
    }

    interfaceSounds().close();

    // Unload input hint icons
    m_inputHints.shutdown();

    // Unload pause menu font
    if(m_pauseFontId != INVALID_FONT_ID)
    {
        unloadFont(m_pauseFontId);
        m_pauseFontId = INVALID_FONT_ID;
    }

#ifdef TREBLOTRON_SHOW_FPS
    if(m_fpsFontId != INVALID_FONT_ID)
    {
        unloadFont(m_fpsFontId);
        m_fpsFontId = INVALID_FONT_ID;
    }
#endif

    // Unload bar font
    if(m_barFontId != INVALID_FONT_ID)
    {
        unloadFont(m_barFontId);
        m_barFontId = INVALID_FONT_ID;
    }

    // Close the main window
    if(m_frameId != INVALID_FRAME_ID)
    {
        deleteFrame(m_frameId);
        m_frameId = INVALID_FRAME_ID;
    }

    m_initialized = false;

    LOG_INFO(GAME_MANAGER_LOG_ID, "Game Manager shut down");
}


Status GameManager::loadGame(GamePtr game, std::function<GamePtr()> restartFactory)
{
    if(!m_initialized)
    {
        LOG_ERROR(GAME_MANAGER_LOG_ID, "Game Manager not initialized");
        return STATUS_ERROR_NOT_INIT;
    }

    // Reject incompatible rosters while the current screen still owns
    // its resources and input callbacks. Otherwise the last frame freezes.
    if(game)
    {
        const auto playerCount = getPlayerCount();
        const auto maxPlayers = game->getMaxPlayers();
        if(maxPlayers > 0 && playerCount > maxPlayers)
        {
            LOG_ERROR(GAME_MANAGER_LOG_ID, "Too many players ({}) for game '{}' (max {})",
                playerCount, game->getName(), maxPlayers);
            return STATUS_ERROR_TOO_MANY_PLAYERS;
        }
    }

    // Unload current game if one is active
    Status stat = unloadGame();
    if(IS_STATUS_NOT_OK(stat))
    {
        return stat;
    }

    // Reset pause state
    m_paused = false;
    m_pauseCursor = 0;
    m_pauseStatus.clear();
    m_collectionReady = false;
    m_gameFactory = restartFactory;

    // Load new game
    if(game != nullptr)
    {
        LOG_INFO(GAME_MANAGER_LOG_ID, "Loading game: {}", game->getName());
        stat = game->init(m_frameId);
        if(IS_STATUS_NOT_OK(stat))
        {
            LOG_ERROR(GAME_MANAGER_LOG_ID, "Failed to init game: {}", game->getName());
            return stat;
        }
        m_currentGame = game;

        // Every playable game (including Restart) has a factory. Discard
        // the menu or last player's visit before routing any new events.
        if(m_gameFactory)
        {
            resetVisionDarts();
            interfaceSounds().playEffect("start");
        }

        // Connect vision callbacks to the new game
        setVisionCallbacks(
            [this,game]() { if(!m_paused) game->onDartLanded(); },
            [this,game](float angle, float normalizedRadius) {
                if(!m_paused) game->onDartPositionCalculated(angle, normalizedRadius);
            },
            [this,game]() {
                if(!m_paused) collectDarts(*game);
                else {
                    // Remember a completed pickup while paused, but never forfeit an active turn.
                    m_resumeCollection = game->awaitingCollection();
                }
            }
        );

        // Route mouse clicks on the game window to the game
        registerFrameClickHandler(m_frameId,
            [this,game](FrameID, float x, float y, uint8_t button)
            {
                if(m_settingsOpen) return;
                if(m_paused) { handlePauseClick(x,y,button); return; }
                if(button == SDL_BUTTON_LEFT && x >= MISS_X && x < MISS_X + MISS_W &&
                   y >= MISS_Y && y < MISS_Y + MISS_H && markMiss()) return;
                game->onMouseClick(x, y, button);
            });
    }

    // Reset delta time so first tick after load is not huge
    m_lastTickNs = SDL_GetTicksNS();

    return STATUS_OK;
}


Status GameManager::unloadGame()
{
    if(!m_initialized)
    {
        LOG_ERROR(GAME_MANAGER_LOG_ID, "Game Manager not initialized");
        return STATUS_ERROR_NOT_INIT;
    }

    if(m_currentGame != nullptr)
    {
        LOG_INFO(GAME_MANAGER_LOG_ID, "Unloading game: {}", m_currentGame->getName());

        // Disconnect vision callbacks
        setVisionCallbacks(nullptr, nullptr, nullptr);
        setVisionCollectionOnly(false);
        m_resumeCollection = false;

        // Disconnect mouse click handler
        unregisterFrameClickHandler(m_frameId);

        m_currentGame->shutdown();
        m_currentGame = nullptr;
    }

    return STATUS_OK;
}


Status GameManager::restartCurrentGame()
{
    if(!m_initialized)
    {
        return STATUS_ERROR_NOT_INIT;
    }

    if(!m_gameFactory)
    {
        LOG_WARNING(GAME_MANAGER_LOG_ID, "No restart factory available");
        return STATUS_ERROR_INVALID_STATE;
    }

    auto factory = m_gameFactory;
    GamePtr newGame = factory();
    if(!newGame)
    {
        return STATUS_ERROR_GENERIC;
    }

    return loadGame(newGame, factory);
}


void GameManager::collectDarts(Game& game)
{
    const bool waiting = game.awaitingCollection();
    const auto before = game.getBarInfo();
    game.onDartsCollected();
    // An early pickup can also end a partial visit. Ignore duplicate hand signals.
    const bool early = before.state == GameState::PlayerTurn &&
                       game.getBarInfo().throwsRemaining > before.throwsRemaining;
    if((waiting && !game.awaitingCollection()) || early)
    {
        interfaceSounds().playEffect("collected", 0.55f);
        m_collectionReady = false;
    }
}

void GameManager::tick()
{
    if(!m_initialized)
    {
        return;
    }

    // Calculate delta time
    uint64_t nowNs = SDL_GetTicksNS();
    float deltaTime = static_cast<float>(nowNs - m_lastTickNs) / 1'000'000'000.0f;
    m_lastTickNs = nowNs;

    // Clamp delta to avoid spiral of death (e.g., after breakpoint)
    if(deltaTime > 0.25f)
    {
        deltaTime = 0.25f;
    }

    // Tick vision source (processes pending throw delays, renders sim window)
    if(!m_paused && m_resumeCollection && m_currentGame)
    {
        m_resumeCollection = false;
        collectDarts(*m_currentGame);
    }
    tickVision(deltaTime);

    // Update and render current game
    if(m_currentGame != nullptr)
    {
        if(!m_paused) m_currentGame->update(deltaTime);
        // The last shot may still be animating. Its HUD can show zero darts
        // before or after pickup, so use the game's actual collection state.
        setVisionCollectionOnly(!m_resumeCollection && m_currentGame->awaitingCollection());

        renderQueueClearFrame(m_frameId, Palette::BG.r, Palette::BG.g, Palette::BG.b);
        if(!m_paused && !m_settingsOpen) m_currentGame->render();

        renderLinkIndicator();

        if(m_settingsOpen)
        {
            renderSettings();
        }
        else if(m_paused)
        {
            renderPauseMenu();
        }
        else
        {
            const auto info = m_currentGame->getBarInfo();
            const bool ready = info.state == GameState::CollectDarts;
            if(ready && !m_collectionReady) interfaceSounds().playEffect("collect", 0.45f);
            m_collectionReady = ready;
            enqueueBar(info);
        }

#ifdef TREBLOTRON_SHOW_FPS
        enqueueFps(deltaTime);
#endif
        renderQueueDrawFlush(m_frameId);
        presentFrame(m_frameId);
    }
}


// ============================================================================
// Pause menu
// ============================================================================

namespace
{

enum class PauseAction : uint8_t { Resume, ConfirmEmpty, Restart, SaveCapture, MainMenu, GameAction };

struct PauseOption { std::string label; PauseAction action; size_t gameIndex=0; };

std::vector<PauseOption> buildPauseOptions(bool hasRestart,const GamePtr& game)
{
    std::vector<PauseOption> opts;
    opts.push_back({"Resume", PauseAction::Resume});
    if(game && game->awaitingCollection())
        opts.push_back({"Board is empty", PauseAction::ConfirmEmpty});
    if(game) {
        const auto actions=game->getPauseActions();
        for(size_t i=0;i<actions.size();++i) opts.push_back({actions[i],PauseAction::GameAction,i});
    }
    if(hasRestart) opts.push_back({"Restart", PauseAction::Restart});
    opts.push_back({"Save Capture", PauseAction::SaveCapture});
    opts.push_back({"Main Menu", PauseAction::MainMenu});
    return opts;
}

}  // namespace


void GameManager::handlePauseKey(uint32_t keycode)
{
    bool hasRestart = (m_gameFactory != nullptr);
    auto options = buildPauseOptions(hasRestart,m_currentGame);
    uint8_t optionCount = static_cast<uint8_t>(options.size());
    if(m_pauseCursor>=optionCount) m_pauseCursor=0;
    if(keycode == SDLK_UP || keycode == SDLK_DOWN) interfaceSounds().playVariant("move");
    if(keycode == SDLK_ESCAPE) interfaceSounds().playEffect("back");
    if((keycode == SDLK_RETURN || keycode == SDLK_KP_ENTER) &&
       options[m_pauseCursor].action != PauseAction::ConfirmEmpty &&
       options[m_pauseCursor].action != PauseAction::Restart)
        interfaceSounds().playEffect("select");

    switch(keycode)
    {
        case SDLK_UP:
            m_pauseCursor = (m_pauseCursor == 0) ? optionCount - 1 : m_pauseCursor - 1;
            break;
        case SDLK_DOWN:
            m_pauseCursor = (m_pauseCursor >= optionCount - 1) ? 0 : m_pauseCursor + 1;
            break;
        case SDLK_RETURN:
        case SDLK_KP_ENTER:
        {
            switch(options[m_pauseCursor].action)
            {
                case PauseAction::Resume:
                    m_paused = false;
                    m_pauseStatus.clear();
                    break;
                case PauseAction::ConfirmEmpty:
                    // Use the normal deferred collection path. A pickup
                    // already received while paused must not advance twice.
                    resetVisionDarts();
                    m_resumeCollection = true;
                    m_paused = false;
                    m_pauseStatus.clear();
                    break;
                case PauseAction::GameAction:
                    m_currentGame->onPauseAction(options[m_pauseCursor].gameIndex);
                    m_paused=false;
                    m_pauseStatus.clear();
                    break;
                case PauseAction::Restart:
                    m_paused = false;
                    m_pauseStatus.clear();
                    restartCurrentGame();
                    break;
                case PauseAction::SaveCapture:
                {
                    // On a remote build this only *requests* the save; the
                    // server writes the frames it actually scored and reports
                    // back, which renderPauseMenu picks up below.
                    Status stat = saveVisionCapture(appDataPath("captures"));
                    m_pauseStatus = IS_STATUS_OK(stat)
                        ? "Saving capture..."
                        : "Failed to save capture";
                    break;
                }
                case PauseAction::MainMenu:
                    m_paused = false;
                    m_pauseStatus.clear();
                    loadGame(std::make_shared<MainMenu>());
                    break;
            }
            break;
        }
        case SDLK_ESCAPE:
            m_paused = false;
            m_pauseStatus.clear();
            break;
        default:
            break;
    }
}


void GameManager::handlePauseClick(float x,float y,uint8_t button)
{
    if(!m_paused || button!=1) return;
    const auto options=buildPauseOptions(m_gameFactory!=nullptr,m_currentGame);
    const float panelHeight=150.0f+75.0f*options.size()+(m_pauseStatus.empty() ? 0.0f:50.0f);
    const float firstRow=(1080.0f-panelHeight)*0.5f+120.0f;
    if(x<680 || x>1240 || y<firstRow) return;
    const size_t row=static_cast<size_t>((y-firstRow)/75);
    if(row>=options.size() || y-firstRow-row*75>=66) return;
    m_pauseCursor=static_cast<uint8_t>(row);
    handlePauseKey(SDLK_RETURN);
}

static constexpr uint32_t PAUSE_OVERLAY_Z = 500;

void GameManager::renderPauseMenu()
{
    // The remote capture result arrives on the client thread, not from the call
    // that asked for it, so pick it up here and replace the placeholder.
    const std::string captureResult = consumeVisionCaptureResult();
    if(!captureResult.empty()) m_pauseStatus = captureResult;

    const auto options = buildPauseOptions(m_gameFactory != nullptr, m_currentGame);
    if(m_pauseCursor >= options.size()) m_pauseCursor = 0;
    const float h = 150 + 75 * options.size() + (m_pauseStatus.empty() ? 0 : 50);
    const float y = (1080 - h) / 2;
    const UI::Canvas ui{m_frameId, m_pauseFontId, PAUSE_OVERLAY_Z};
    ui.box(620, y, 680, h, Palette::BG_PANEL);
    ui.box(620, y, 680, 6, Palette::SELECT);
    ui.text("Paused", 680, y + 63, 330, 1.22f);
    ui.text(m_currentGame->getName(), 1240, y + 63, 220, .72f, Palette::SELECT, UI::Align::Right);
    for(size_t i = 0; i < options.size(); ++i)
    {
        const float top = y + 120 + i * 75;
        const bool selected = i == m_pauseCursor;
        ui.row(680, top, 560, 66, selected);
        ui.text(options[i].label, 704, top + 33, 516, .85f, selected ? Palette::TEXT : Palette::TEXT_DIM);
    }
    ui.text(m_pauseStatus, 680, y + h - 39, 560, .68f, Palette::WARNING);
}


// ============================================================================
// Status bar rendering
// ============================================================================

// Published in GameLayout so games can keep their own content clear of the bar.
static constexpr float    BAR_Y       = GameLayout::BAR_Y;
static constexpr uint32_t BAR_Z = UINT32_MAX - 10;

bool GameManager::markMiss()
{
    if(!m_currentGame || !m_currentGame->canMarkMiss()) return false;
    m_currentGame->onMissedThrow();
    recordVisionMiss();
    return true;
}

void GameManager::enqueueBar(const GameBarInfo& info)
{
    if(!m_currentGame) return;
    const UI::Canvas ui{m_frameId, m_pauseFontId, BAR_Z};
    const UI::Canvas large{m_frameId, m_barFontId, BAR_Z};
    if(info.state != GameState::Blank)
    {
        const bool collect = info.state == GameState::CollectDarts;
        const Color accent = collect ? Palette::WARNING : Palette::SELECT;
        ui.box(0, BAR_Y, 1920, GameLayout::BAR_HEIGHT, Palette::BG_PANEL);
        ui.box(0, BAR_Y, 1920, 3, accent);
        ui.text(collect ? "VISIT COMPLETE" : "NOW PLAYING", 48, 972, 600, .6f, accent);
        large.text(info.playerName, 48, 1030, 690, .86f);
        if(!collect)
        {
            const int darts = info.throwsRemaining;
            ui.text(std::to_string(darts) + (darts == 1 ? " DART LEFT" : " DARTS LEFT"),
                    960, 972, 280, .6f, Palette::TEXT_DIM, UI::Align::Center);
            const int slots = std::max(3, darts);
            const float step = 255.f / slots;
            for(int i = 0; i < slots; ++i)
                ui.box(838 + i * step, 1015, step - 11, 24, i < darts ? accent : Palette::LINE);
        }
        large.text(info.statusText, 1872, 1005, 735, .75f, accent, UI::Align::Right);
    }
    if(m_pauseFontId == INVALID_FONT_ID) return;
    if(m_currentGame->canMarkMiss())
    {
        ui.box(MISS_X, MISS_Y, MISS_W, MISS_H, Palette::BG_RAISED);
        m_inputHints.render(m_frameId, m_pauseFontId, MISS_X + 6, MISS_Y, BAR_Z, {
            {SDLK_M, SDL_GAMEPAD_BUTTON_WEST, "mark miss"}
        });
    }
    if(m_currentGame->isPauseable())
        m_inputHints.render(m_frameId, m_pauseFontId, 1695, BAR_Y - 60, BAR_Z, {
            {SDLK_ESCAPE, SDL_GAMEPAD_BUTTON_START, "pause"}
        });
}


#ifdef TREBLOTRON_SHOW_FPS
static constexpr float    FPS_UPDATE_INTERVAL = 0.5f;
static constexpr float    FPS_X               = 1830.0f;
static constexpr float    FPS_Y               = 6.0f;
static constexpr uint32_t FPS_Z               = 200;

void GameManager::enqueueFps(float deltaTime)
{
    if(m_fpsFontId == INVALID_FONT_ID) return;

    m_fpsFrameCount++;
    m_fpsAccumulator += deltaTime;

    if(m_fpsAccumulator >= FPS_UPDATE_INTERVAL)
    {
        m_fpsDisplay = static_cast<int>(
            static_cast<float>(m_fpsFrameCount) / m_fpsAccumulator + 0.5f);
        m_fpsFrameCount  = 0;
        m_fpsAccumulator = 0.0f;
    }

    std::string fpsStr = std::to_string(m_fpsDisplay) + " fps";

    auto text = std::make_shared<RenderText>();
    text->m_text     = fpsStr;
    text->m_color    = {180, 180, 180};
    text->m_fontId   = m_fpsFontId;
    text->m_rotation = 0.0f;
    text->m_scaleX   = 1.0f;
    text->m_scaleY   = 1.0f;
    text->m_z        = FPS_Z;

    // Right-align
    TTF_Font* font = getFont(m_fpsFontId);
    int textW = 0, textH = 0;
    if(font)
    {
        TTF_GetStringSize(font, fpsStr.c_str(), 0, &textW, &textH);
    }
    text->m_x = FPS_X - static_cast<float>(textW);
    text->m_y = FPS_Y;

    renderQueueAdd(m_frameId, text);
}
#endif


// ============================================================================
// Public API (free functions delegating to static GameManager instance)
// ============================================================================

static GameManager f_gameManager;


Status initializeGameManager()
{
    return f_gameManager.initialize();
}


void shutdownGameManager()
{
    f_gameManager.shutdown();
}


Status loadGame(GamePtr game, std::function<GamePtr()> restartFactory)
{
    return f_gameManager.loadGame(game, restartFactory);
}


Status unloadGame()
{
    return f_gameManager.unloadGame();
}


Status restartCurrentGame()
{
    return f_gameManager.restartCurrentGame();
}


void openVisionSettings()
{
    f_gameManager.openSettings();
}


void tickGameManager()
{
    f_gameManager.tick();
}
