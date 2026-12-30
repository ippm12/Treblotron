#include "game_lib/sound_player.hpp"
#include "debug/app_paths.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <limits>
#include <array>
#include <fstream>

namespace
{
constexpr SDL_AudioSpec format{SDL_AUDIO_S16, 1, 48000};

using Levels = std::array<int, static_cast<size_t>(AudioGroup::Count)>;
constexpr Levels defaults{10, 8, 6, 6};
Levels levels = defaults;

std::vector<uint8_t> loadWav(const std::string& path)
{
    SDL_AudioSpec source{};
    Uint8* data = nullptr;
    Uint32 length = 0;
    if(!SDL_LoadWAV(path.c_str(), &source, &data, &length)) return {};

    Uint8* converted = nullptr;
    int size = 0;
    if(length <= std::numeric_limits<int>::max())
        SDL_ConvertAudioSamples(&source, data, static_cast<int>(length), &format, &converted, &size);
    SDL_free(data);
    if(!converted) return {};
    std::vector<uint8_t> clip(converted, converted + size);
    SDL_free(converted);
    return clip;
}
}

SoundPlayer& interfaceSounds()
{
    static SoundPlayer sounds;
    return sounds;
}

void loadAudioSettings()
{
    std::ifstream file(appDataPath("audio.cfg"));
    levels = defaults;
    Levels saved{};
    for(auto& level : saved)
        if(!(file >> level) || level < 0 || level > 10) return;
    levels = saved;
}

int audioLevel(AudioGroup group)
{
    return levels.at(static_cast<size_t>(group));
}

void setAudioLevel(AudioGroup group, int level)
{
    level = std::clamp(level, 0, 10);
    if(audioLevel(group) == level) return;
    levels.at(static_cast<size_t>(group)) = level;
    std::ofstream file(appDataPath("audio.cfg"));
    for(int value : levels) file << value << '\n';
}

bool SoundPlayer::load(const std::string& assetDirectory, std::size_t voices, AudioGroup group)
{
    close();
    m_group = group;
    if(!voices) return false;
    const auto root = appAssetPath(assetDirectory);
    char** files = SDL_GlobDirectory(root.c_str(), "*.wav", 0, nullptr);
    if(!files) return false;
    for(char** file = files; *file; ++file)
    {
        const std::string name(*file);
        auto clip = loadWav(root + "/" + name);
        if(clip.empty()) continue;
        const auto stem = name.substr(0, name.size() - 4);
        m_clips.emplace(stem, std::move(clip));
        if(stem.size() > 2 && stem[stem.size()-2] == '-' && stem.back() >= 'a' && stem.back() <= 'z')
            m_variants[stem.substr(0, stem.size()-2)].names.push_back(stem);
    }
    SDL_free(files);
    for(auto& [base, group] : m_variants) std::sort(group.names.begin(), group.names.end());
    if(m_clips.empty() || !SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
    m_device = SDL_OpenAudioDevice(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &format);
    if(!m_device)
    {
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
        return false;
    }
    for(std::size_t i = 0; i < voices; ++i)
    {
        auto* stream = SDL_CreateAudioStream(&format, &format);
        if(!stream || !SDL_BindAudioStream(m_device, stream))
        {
            if(stream) SDL_DestroyAudioStream(stream);
            close();
            return false;
        }
        m_streams.push_back(stream);
    }
    return true;
}

void SoundPlayer::close()
{
    for(auto* stream : m_streams) SDL_DestroyAudioStream(stream);
    m_streams.clear();
    if(m_device)
    {
        SDL_CloseAudioDevice(m_device);
        m_device = 0;
        SDL_QuitSubSystem(SDL_INIT_AUDIO);
    }
    m_clips.clear();
    m_variants.clear();
    m_loopName.clear();
    m_loopOffset = 0;
}

void SoundPlayer::updateLoop(const std::string& name, float gain)
{
    if(!ready()) return;
    auto* stream = m_streams.front();
    gain = std::clamp(gain,0.f,1.f) * audioLevel(m_group) / 10.f;
    if(!m_loopName.empty() && (gain == 0 || name != m_loopName))
    {
        SDL_ClearAudioStream(stream);
        m_loopName.clear();
        m_loopOffset = 0;
    }
    if(gain == 0) return;
    const auto it = m_clips.find(name);
    if(it == m_clips.end()) return;
    m_loopName = name;
    SDL_SetAudioStreamGain(stream,gain);
    // Keep a short buffer so playback naturally winds down on pause.
    constexpr int chunk = format.freq / 20 * sizeof(int16_t);
    const auto& clip = it->second;
    int queued = SDL_GetAudioStreamQueued(stream);
    while(queued >= 0 && queued < 2*chunk)
    {
        const int n = static_cast<int>(std::min<size_t>(chunk,clip.size()-m_loopOffset));
        if(!SDL_PutAudioStreamData(stream,clip.data()+m_loopOffset,n)) break;
        m_loopOffset = (m_loopOffset+n)%clip.size();
        queued += n;
    }
}

bool SoundPlayer::has(const std::string& name) const
{
    return m_clips.find(name) != m_clips.end();
}

bool SoundPlayer::play(const std::string& name)
{
    return playSequence({name});
}

bool SoundPlayer::playSequence(const std::vector<std::string>& names)
{
    if(!ready() || !audioLevel(m_group) || names.empty()) return false;
    // Never announce half a score if a file is missing.
    for(const auto& name : names)
        if(!has(name)) return false;
    auto* stream = m_streams.front();
    if(!SDL_SetAudioStreamGain(stream, audioLevel(m_group) / 10.0f)) return false;
    for(const auto& name : names)
    {
        const auto& clip = m_clips.at(name);
        if(!SDL_PutAudioStreamData(stream, clip.data(), static_cast<int>(clip.size()))) return false;
    }
    return SDL_FlushAudioStream(stream);
}

float SoundPlayer::queuedSeconds() const
{
    if(!ready()) return 0.0f;
    return std::max(0, SDL_GetAudioStreamQueued(m_streams.front())) /
           static_cast<float>(format.freq * sizeof(int16_t));
}

void SoundPlayer::shuffleVariants(const std::string& base, std::mt19937& rng)
{
    auto it = m_variants.find(base);
    if(it == m_variants.end()) return;
    auto& variants = it->second;
    std::shuffle(variants.names.begin(), variants.names.end(), rng);
    variants.next = 0;
}

bool SoundPlayer::playVariant(const std::string& base, float gain, float delaySeconds)
{
    auto it = m_variants.find(base);
    if(it == m_variants.end()) return false;
    auto& variants = it->second;
    if(!playEffect(variants.names[variants.next], gain, delaySeconds)) return false;
    variants.next = (variants.next + 1) % variants.names.size();
    return true;
}

bool SoundPlayer::playEffect(const std::string& name, float gain, float delaySeconds)
{
    if(!ready() || !audioLevel(m_group)) return false;
    const auto clip = m_clips.find(name);
    if(clip == m_clips.end()) return false;

    // If all voices are busy, replace the shortest tail.
    SDL_AudioStream* next = nullptr;
    int shortest = std::numeric_limits<int>::max();
    for(auto* stream : m_streams)
    {
        const int queued = SDL_GetAudioStreamQueued(stream);
        if(queued < 0 || queued >= shortest) continue;
        next = stream;
        shortest = queued;
        if(!queued) break;
    }
    if(!next || (shortest && !SDL_ClearAudioStream(next))) return false;
    const auto& data = clip->second;
    gain = std::clamp(gain, 0.0f, 1.0f) * audioLevel(m_group) / 10.0f;
    if(!SDL_SetAudioStreamGain(next, gain)) return false;
    // Schedule on the audio clock, even when the game stops updating at victory.
    static constexpr int16_t silence[4096]{};
    int frames = static_cast<int>(std::clamp(delaySeconds, 0.0f, 30.0f) * format.freq);
    while(frames > 0)
    {
        const int count = std::min(frames, static_cast<int>(std::size(silence)));
        if(!SDL_PutAudioStreamData(next, silence, count * sizeof(int16_t))) return false;
        frames -= count;
    }
    return SDL_PutAudioStreamData(next, data.data(), static_cast<int>(data.size())) &&
           SDL_FlushAudioStream(next);
}
