#pragma once
#include "map.hpp"
#include "game_lib/game_helpers.hpp"
#include "game_lib/input_hints.hpp"
#include "game_lib/sound_player.hpp"

namespace UI { struct Canvas; }
namespace Territory
{
void preview(const UI::Canvas&,const std::vector<size_t>&,float,float,float,float);
class Match final : public Game
{
public:
    explicit Match(Rules rules = {}, GameAudioOptions audio = {});
    Status init(FrameID frame) override;
    void shutdown() override;
    void update(float dt) override;
    void render() override;
    GameBarInfo getBarInfo() const override;
    uint8_t getMaxPlayers() const override { return maxSides; }
    bool isPauseable() const override { return !finished && error.empty(); }
    bool awaitingCollection() const override { return isPauseable() && darts == rules.darts; }
    void onDartsCollected() override;
    void onMissedThrow() override;
    void onKeyDown(uint32_t key) override;
    void onGamepadButton(uint8_t button, bool down) override;

private:
    using Points = std::array<int,maxSides>;
    struct Side
    {
        std::string name;
        std::vector<uint8_t> players;
        size_t next = 0;
    };
    struct Stats
    {
        int planted=0, enemies=0, friendly=0, largest=0, gain=0, peak=0, bonuses=0;
    };
    struct Throw
    {
        int side, round, dart;
        double angle, radius;
    };
    struct Replay
    {
        Map map;
        Points total{};
        size_t cursor=0;
        float wait=.55f;
        int speed=1;
        bool playing=false, paused=false;
    } replay;
    Rules rules;
    GameAudioOptions audio;
    Map map, opening;
    std::array<Stats,maxSides> stats{};
    std::vector<Throw> log;
    bool showStats=false;
    Points delta{}, flagChange{};
    std::array<Side,maxSides> sides;
    int count = 0, round = 1, active = 0, visit = 0, darts = 0;
    bool finished = false;
    uint8_t menu = 0;
    std::string error;
    Points total{}, prior{};
    std::vector<Points> history;
    Impact hit;
    std::string message, lastCall;
    float hitAge = 10, awardAge = 10, callAge = 0;
    FontID font = INVALID_FONT_ID, large = INVALID_FONT_ID;
    InputHints hints;
    SoundPlayer radio, effects;
    std::shared_ptr<SDL_Texture> layer, oldLayer;
    bool changed = true;

    void consume();
    void play(double angle, double radius);
    void resolve(Map& board,const Throw& shot);
    void scoreRound();
    void toggleReplay();
    void advanceReplay(float dt);
    bool reviewKey(uint32_t key);
    const Map& board() const { return replay.playing ? replay.map : map; }
    int viewingSide() const { return replay.playing ? (replay.cursor ? hit.side : 0) : active; }
    int viewingRound() const { return replay.playing ? (replay.cursor ? log[replay.cursor-1].round : 1) : round; }
    void renderStats();
    void renderReplay();
    void action(GameOverAction selection);
    void renderMap();
    void renderRoster();
    void renderReport();
    void renderResults();
    static int points(double value);
};
}
