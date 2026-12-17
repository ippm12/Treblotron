#pragma once

#include "game_lib/game.hpp"
#include "vision/training_capture.hpp"

struct SDL_Texture;

class TrainingScreen final : public Game
{
public:
    TrainingScreen() : Game("Training Capture") {}
    Status init(FrameID id) override;
    void update(float deltaTime) override;
    void render() override;
    void shutdown() override;
    uint8_t getMaxPlayers() const override { return 0; }
    bool isPauseable() const override { return false; }
    void onDartsCollected() override;
    void onDartPositionCalculated(float,float) override {}
    void onDartLanded() override {}
    void onKeyDown(uint32_t key) override;
    void onGamepadButton(uint8_t button, bool pressed) override;
    void onMouseClick(float x, float y, uint8_t button) override;
private:
    std::shared_ptr<training::Buffer> buffer;
    std::unique_ptr<training::Capture> capture;
    FontID title = INVALID_FONT_ID, body = INVALID_FONT_ID;
    std::array<SDL_Texture*,3> previews{};
    std::array<std::string,3> labels;
    std::string root;
    float refresh = 0;
    bool ready = false, clockMissing = false;
};
