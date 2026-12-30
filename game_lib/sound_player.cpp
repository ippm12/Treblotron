#include "game_lib/sound_player.hpp"
#include "debug/app_paths.hpp"
#include <SDL3/SDL.h>
#include <algorithm>
#include <limits>

namespace
{
constexpr SDL_AudioSpec format{SDL_AUDIO_S16, 1, 48000};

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

bool SoundPlayer::load(const std::string& assetDirectory, std::size_t voices)
{
    close();
    if(!voices) return false;
    const auto root = appAssetPath(assetDirectory);
    char** files = SDL_GlobDirectory(root.c_str(), "*.wav", 0, nullptr);
    if(!files) return false;
    for(char** file = files; *file; ++file)
    {
        const std::string name(*file);
        auto clip = loadWav(root + "/" + name);
        if(!clip.empty()) m_clips.emplace(name.substr(0, name.size() - 4), std::move(clip));
    }
    SDL_free(files);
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
    if(!ready() || names.empty()) return false;
    // Never announce half a score if a file is missing.
    for(const auto& name : names)
        if(!has(name)) return false;
    auto* stream = m_streams.front();
    for(const auto& name : names)
    {
        const auto& clip = m_clips.at(name);
        if(!SDL_PutAudioStreamData(stream, clip.data(), static_cast<int>(clip.size()))) return false;
    }
    return SDL_FlushAudioStream(stream);
}

bool SoundPlayer::playEffect(const std::string& name, float gain)
{
    if(!ready()) return false;
    const auto clip = m_clips.find(name);
    if(clip == m_clips.end()) return false;

    // Start immediately. If all voices are busy, replace the shortest tail.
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
    return SDL_SetAudioStreamGain(next, std::clamp(gain, 0.0f, 1.0f)) &&
           SDL_PutAudioStreamData(next, data.data(), static_cast<int>(data.size())) &&
           SDL_FlushAudioStream(next);
}
