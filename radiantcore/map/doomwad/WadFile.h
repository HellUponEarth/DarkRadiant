#pragma once

// Code Modification - Doom WAD Import: this whole file is new.
// Reads the map lumps of the 1993 Doom data format. Only the layout of a map is read (lines, sectors and
// the player's start): converted maps are a base for a remake, so textures, sounds and things stay out.
// Of the textures only the height is read, it tells how high grates and bars are.

#include <cstdint>
#include <map>
#include <stdexcept>
#include <string>
#include <vector>

namespace map
{

namespace wad
{

class WadError :
    public std::runtime_error
{
public:
    WadError(const std::string& what) : std::runtime_error(what) {}
};

struct Vertex
{
    int x = 0;
    int y = 0;
};

struct LineDef
{
    int v1 = 0;
    int v2 = 0;
    int special = 0;
    int tag = 0;
    int sector[2] = { -1, -1 }; // sectors in front (right of v1->v2) and behind the line, -1 = solid
    bool blocking = false;      // nobody can walk through, also if there are sectors on both sides

    // A see-through wall between the two sectors, like a grate or bars
    bool hasGrate = false;
    int grateHeight = 0;        // 0 = unknown, the texture is not in this WAD
    int grateOffset = 0;        // moves it up
    bool grateOnFloor = false;  // starts at the floor instead of the ceiling
};

struct Sector
{
    int floor = 0;
    int ceiling = 0;
    bool sky = false;
    int tag = 0;
};

struct MapData
{
    std::string name;
    std::vector<Vertex> vertices;
    std::vector<LineDef> lines;
    std::vector<Sector> sectors;

    bool hasPlayerStart = false;
    Vertex playerStart;
    int playerAngle = 0;
};

class WadFile
{
private:
    struct Lump
    {
        std::string name;
        std::size_t offset;
        std::size_t size;
    };

    std::vector<uint8_t> _data;
    std::vector<Lump> _lumps;

    // Read access to a lump that never leaves its bounds
    class LumpReader;

public:
    // Throws WadError if the file cannot be read or is no WAD
    WadFile(const std::string& path);

    std::vector<std::string> getMapNames() const;

    // Throws WadError if the map doesn't exist or is not in the original Doom format
    MapData loadMap(const std::string& name) const;

private:
    LumpReader openLump(std::size_t index) const;
    bool isMapLump(std::size_t index) const;
    std::map<std::string, int> loadTextureHeights() const;
};

} // namespace

} // namespace
// End of Code Modification - Doom WAD Import
