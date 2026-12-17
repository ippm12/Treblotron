#pragma once
#include "game_lib/game.hpp"
#include "vision/board_alignment.hpp"
#include <future>

struct SDL_Texture;
void openManualWireCalibration();

class AlignmentScreen final : public Game
{
public:
    AlignmentScreen() : Game("Board Alignment") {}
    Status init(FrameID id) override;
    void update(float dt) override;
    void render() override;
    void shutdown() override;
    bool isPauseable() const override { return false; }
    uint8_t getMaxPlayers() const override { return 0; }
    void onKeyDown(uint32_t key) override;
    void onMouseClick(float x,float y,uint8_t button) override;
    void onGamepadButton(uint8_t button,bool pressed) override;

private:
    enum class Phase { Waiting, Fitting, Identify, Orienting, Review, Saving, Failed };
    Phase phase=Phase::Waiting;
    FontID title=INVALID_FONT_ID, body=INVALID_FONT_ID;
    SDL_Texture* texture=nullptr;
    std::array<uint64_t,3> baseline{};
    float elapsed=0;
    std::string status;
    bool grid=true,leave=false,cameraLease=false,fromScratch=false;
    unsigned view=0;
    // Only the worker accesses the image set and candidate during a job.
    std::atomic<int> progress{0};
    alignment::Images raw;
    alignment::Candidate candidate;
    std::future<void> worker;
    void retry(bool scratch=false);
    void display();
    void accept();
};
