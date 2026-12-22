#pragma once

// Code Modification - Doom WAD Import: this whole file is new.
#include <string>
#include <vector>
#include "imodule.h"

namespace map
{

namespace wad
{

struct ConversionSettings
{
    std::string wadPath;    // the WAD file, e.g. C:/Doom/DOOM.WAD
    std::string mapName;    // name of the map within the WAD, e.g. E1M1

    // Doom 3 units per Doom unit. Doom's player is 56 units tall, the one of Doom 3 needs 74, so anything
    // below 1.33 makes the lowest passages too low. 1.5 also keeps Doom's 8 unit grid on whole numbers.
    double scale = 1.5;

    // Closed doors have no height in Doom, they would block the way. This opens the doorways.
    bool openDoors = true;

    // Doom's player climbs 24 units at once, that is too high in Doom 3 after scaling. This adds steps in between.
    bool addSteps = true;

    // See-through walls like grates and bars, as thin brushes
    bool addGrates = true;

    // The two entities a map needs to be walked through in the game
    bool addPlayerStart = true;
    bool addPreviewLight = true;
};

struct ConversionResult
{
    std::string mapText;            // the converted map in Doom 3 map format
    std::size_t numBrushes = 0;
    std::size_t numOpenedDoors = 0;
    std::size_t numSteps = 0;       // brushes of the steps that were added
    std::size_t numGrates = 0;
};

// Converts the geometry of 1993 Doom maps to brushes. Nothing else is taken from the WAD.
class IDoomWadConverter :
    public RegisterableModule
{
public:
    // All of these throw a std::runtime_error with a readable message on failure

    virtual std::vector<std::string> getMapNames(const std::string& wadPath) = 0;

    virtual ConversionResult convert(const ConversionSettings& settings) = 0;

    // Where the given map is saved by default: maps/doom/<name>.map in the current project
    virtual std::string getDefaultMapPath(const std::string& mapName) = 0;

    // Converts and saves to the given path (replacing the file). Also installs the plain blockout materials
    // the brushes use in the current project, unless they're there already.
    virtual ConversionResult convertToFile(const ConversionSettings& settings, const std::string& mapPath) = 0;
};

} // namespace

} // namespace

const char* const MODULE_DOOMWADCONVERTER("DoomWadConverter");

inline map::wad::IDoomWadConverter& GlobalDoomWadConverter()
{
    static module::InstanceReference<map::wad::IDoomWadConverter> _reference(MODULE_DOOMWADCONVERTER);
    return _reference;
}
// End of Code Modification - Doom WAD Import
