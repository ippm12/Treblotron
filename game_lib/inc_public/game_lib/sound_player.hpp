#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

struct SDL_AudioStream;

// Clips are preloaded by filename stem. Use one player per independent mix
// (e.g. ordered announcements or overlapping sound effects).
class SoundPlayer
{
public:
    SoundPlayer() = default;
    ~SoundPlayer() { close(); }
    SoundPlayer(const SoundPlayer&) = delete;
    SoundPlayer& operator=(const SoundPlayer&) = delete;

    bool load(const std::string& assetDirectory, std::size_t voices = 1);
    void close();
    bool ready() const { return m_device != 0; }
    bool has(const std::string& name) const;
    bool play(const std::string& name);
    bool playSequence(const std::vector<std::string>& names);
    bool playEffect(const std::string& name, float gain = 1.0f);

private:
    uint32_t m_device = 0;
    std::vector<SDL_AudioStream*> m_streams;
    std::unordered_map<std::string, std::vector<uint8_t>> m_clips;
};
