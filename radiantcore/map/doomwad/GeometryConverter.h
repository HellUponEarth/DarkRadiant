#pragma once

// Code Modification - Doom WAD Import: this whole file is new.
#include "idoomwad.h"
#include "WadFile.h"

namespace map
{

namespace wad
{

// Names of the materials on converted brushes
namespace blockout
{
    constexpr const char* const Wall = "textures/blockout/wall";
    constexpr const char* const Floor = "textures/blockout/floor";
    constexpr const char* const Ceiling = "textures/blockout/ceiling";
    constexpr const char* const Sky = "textures/blockout/sky";
    constexpr const char* const Grate = "textures/blockout/grate";
    constexpr const char* const PassableGrate = "textures/blockout/grate_passable";
    constexpr const char* const Light = "lights/blockout_preview";
    constexpr const char* const Hidden = "textures/common/caulk"; // part of Doom 3
}

// Builds the brushes. Every spot of the map's bounds is either solid (one brush over the full height) or
// open (a floor and a ceiling brush). These share their planes, so the result is sealed by design.
ConversionResult convertGeometry(MapData map, const ConversionSettings& settings);

} // namespace

} // namespace
// End of Code Modification - Doom WAD Import
