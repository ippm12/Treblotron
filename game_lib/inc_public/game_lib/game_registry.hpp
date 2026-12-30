/**
 * game_registry.hpp
 *
 * Registry for game descriptors. Games register their settings and factory
 * functions here so the menu can display them without instantiating games.
 */

#ifndef GAME_REGISTRY_HPP
#define GAME_REGISTRY_HPP

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

class Game;
namespace UI { struct Canvas; }
typedef std::shared_ptr<Game> GamePtr;

/** A single option within a game setting (e.g. "301", "501"). */
struct GameSettingOption
{
    std::string label;
};

/** A configurable setting for a game (e.g. "Starting Score"). */
struct GameSetting
{
    std::string name;
    std::vector<GameSettingOption> options;
    size_t defaultIndex = 0;
};

/** Describes a game type: its name, settings, and how to create an instance. */
struct GameDescriptor
{
    std::string name;
    std::string description;
    uint8_t     maxPlayers = 1;
    std::vector<GameSetting> settings;

    // Optional dependent settings; may clamp selections after another row changes.
    std::function<void(std::vector<GameSetting>&,std::vector<size_t>&)> updateSettings;

    /** Factory: given the chosen index for each setting, create a Game instance. */
    std::function<GamePtr(const std::vector<size_t>&)> createGame;

    // Optional menu art and short caption. Setup retains the full description.
    std::string coverPath;
    std::string caption;

    // Games with special player requirements can replace the default roster checks.
    std::function<std::string(const std::vector<size_t>&)> rosterError;
    // Optional illustration beside the setup choices, in logical screen coordinates.
    std::function<void(const UI::Canvas&,const std::vector<size_t>&,float,float,float,float)> preview;
};

/** Register a game descriptor. Call at startup before the menu is loaded. */
void registerGame(const GameDescriptor& descriptor);

/** Get all registered game descriptors. */
const std::vector<GameDescriptor>& getRegisteredGames();

#endif // GAME_REGISTRY_HPP
