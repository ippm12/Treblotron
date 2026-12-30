#pragma once

#include "ice.hpp"
#include "game_lib/game.hpp"
#include "game_lib/input_hints.hpp"
#include "game_lib/game_helpers.hpp"
#include "game_lib/sound_player.hpp"

namespace UI { struct Canvas; }
namespace Curling
{
enum class Mode { Singles, Teams, Practice };
enum class Hammer { Second, First, Random, Draw };
struct Rules
{
    Hammer hammer = Hammer::Second;
    bool protect = true;
    IceSpeed speed = IceSpeed::Normal;
};

void previewLayout(const UI::Canvas& ui, Layout layout, Hammer hammer, bool practice,
                   float x, float y, float w, float h);

class Match final : public Game
{
public:
    Match(Mode mode, int ends, int stones, Layout layout, GameAudioOptions audio = {}, Rules rules = {});
    Status init(FrameID frame) override;
    void shutdown() override;
    void update(float dt) override;
    void render() override;
    GameBarInfo getBarInfo() const override;
    uint8_t getMaxPlayers() const override { return mode == Mode::Practice ? 0 : 6; }
    bool isPauseable() const override;
    void onDartsCollected() override;
    bool awaitingCollection() const override;
    void onMissedThrow() override;
    void onKeyDown(uint32_t key) override;
    void onKeyUp(uint32_t key) override;
    void onGamepadButton(uint8_t button, bool pressed) override;

private:
    enum class Phase { SetupError, Line, Handle, Release, Moving, Result, Finished };
    struct Side
    {
        std::string name;
        std::vector<uint8_t> players;
        size_t next = 0;
        int used = 0, score = 0;
        std::vector<int> ends;
    };
    Mode mode;
    Layout layout;
    Rules rules;
    bool contest = false, redraw = false;
    std::array<float,2> draws{INFINITY,INFINITY};
    GameAudioOptions audio;
    int scheduled, perSide;
    Side sides[2];
    int sideCount = 2, active = 0, hammer = 1, end = 1;
    Phase phase = Phase::Line;
    Ice ice;
    // One initial position and one sweep bit per physics step suffice for
    // deterministic playback. No score, pickup or sound events are replayed.
    struct Delivery
    {
        Ice start;
        std::vector<bool> sweeps;
        std::vector<Vec> path;
        int side = 0;
        bool showPath = false, foul = false, draw = false;
    } last;
    Ice playback;
    bool replaying = false, replayHeld = false;
    size_t replayStep = 0;
    float replayTime = 0, replaySweep = 0;
    SoundPlayer effects, slide, broom, commentator, crowd;
    float sweepTime = 0;
    bool calledSweep = false;
    Shot shot;
    Vec first, second;
    Count count;
    enum class Outcome { Miss, Out, Contact, House, Guard, Foul };
    Outcome outcome = Outcome::Miss;
    const char* resultText() const;
    bool collected = false, space = false, pad = false, endComplete = false;
    float clock = 0, age = 0, accumulator = 0;
    float lineSetAt = 0;
    uint8_t menu = 0;
    FontID font = INVALID_FONT_ID, large = INVALID_FONT_ID;
    InputHints hints;
    std::shared_ptr<SDL_Texture> sheet;
    std::array<std::shared_ptr<SDL_Texture>, 2> dialImages, stoneImages;

    void set(Phase next);
    void startEnd();
    bool protectedShot() const;
    bool canReplay() const;
    void toggleReplay();
    void updateReplay(float dt);
    void finishShot();
    void nextDraw();
    void soundMotion(float dt);
    void soundResult();
    void aim(DartPosition dart);
    void settle(Outcome result);
    void consumeShots();
    void nextDelivery();
    void action(GameOverAction selection);
    void renderScores();
    void renderControls();
    void renderIce(const Ice& surface);
    void renderReplay();
    void renderFinish();
};
}
