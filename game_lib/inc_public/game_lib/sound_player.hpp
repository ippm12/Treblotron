#pragma once

#include <cstdint>
#include <random>
#include <string>
#include <unordered_map>
#include <vector>

struct SDL_AudioStream;

struct GameAudioOptions
{
    bool announcer = true;
    bool effects = true;
    bool crowd = true;
};

enum class AudioGroup { Announcers, Effects, Crowd, Interface, Count };
// Levels are in tenths, from muted (0) to full volume (10).
void loadAudioSettings();
int audioLevel(AudioGroup group);
void setAudioLevel(AudioGroup group, int level);

// Clips are preloaded by filename stem. Use one player per independent mix
// (e.g. ordered announcements or overlapping sound effects).
class SoundPlayer
{
public:
    SoundPlayer() = default;
    ~SoundPlayer() { close(); }
    SoundPlayer(const SoundPlayer&) = delete;
    SoundPlayer& operator=(const SoundPlayer&) = delete;

    bool load(const std::string& assetDirectory, std::size_t voices = 1,
              AudioGroup group = AudioGroup::Announcers);
    void close();
    bool ready() const { return m_device != 0; }
    bool has(const std::string& name) const;
    bool play(const std::string& name);
    bool playSequence(const std::vector<std::string>& names);
    bool playEffect(const std::string& name, float gain = 1.0f, float delaySeconds = 0.0f);
    // Call once per update on a dedicated player. Zero gain stops the loop.
    void updateLoop(const std::string& name, float gain);
    // Cycle through available lettered clips (base-a, base-b, ...) in order unless shuffled.
    void shuffleVariants(const std::string& base, std::mt19937& rng);
    bool playVariant(const std::string& base, float gain = 1.0f, float delaySeconds = 0.0f);
    float queuedSeconds() const;

private:
    AudioGroup m_group = AudioGroup::Announcers;
    struct Variants
    {
        std::vector<std::string> names;
        std::size_t next = 0;
    };
    std::unordered_map<std::string, Variants> m_variants;
    uint32_t m_device = 0;
    std::vector<SDL_AudioStream*> m_streams;
    std::unordered_map<std::string, std::vector<uint8_t>> m_clips;
    std::string m_loopName;
    size_t m_loopOffset = 0;
};

SoundPlayer& interfaceSounds();
