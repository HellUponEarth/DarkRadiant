// Code Modification - Doom WAD Import: this whole file is new.
#include "WadFile.h"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iterator>

#include "os/fs.h"

namespace map
{

namespace wad
{

// WADs from the net are often damaged on purpose or by old tools, so every read checks its bounds
class WadFile::LumpReader
{
private:
    const uint8_t* _data;
    std::size_t _size;

public:
    LumpReader(const uint8_t* data, std::size_t size) :
        _data(data), _size(size)
    {}

    std::size_t size() const { return _size; }

    uint8_t u8(std::size_t pos) const
    {
        if (pos >= _size) throw WadError("Unexpected end of WAD data");
        return _data[pos];
    }

    int u16(std::size_t pos) const
    {
        return u8(pos) | (u8(pos + 1) << 8);
    }

    int s16(std::size_t pos) const
    {
        return static_cast<int16_t>(u16(pos));
    }

    uint32_t u32(std::size_t pos) const
    {
        return static_cast<uint32_t>(u16(pos)) | (static_cast<uint32_t>(u16(pos + 2)) << 16);
    }

    // Names have 8 characters and are not necessarily terminated. Doom ignores their case.
    std::string name(std::size_t pos) const
    {
        std::string result;

        for (std::size_t i = 0; i < 8; ++i)
        {
            auto c = u8(pos + i);
            if (c == 0) break;
            result += static_cast<char>(std::toupper(c));
        }

        return result;
    }
};

WadFile::WadFile(const std::string& path)
{
    std::ifstream stream(fs::path(path), std::ios::binary);

    if (!stream)
    {
        throw WadError("Cannot open the WAD file " + path);
    }

    _data.assign(std::istreambuf_iterator<char>(stream), std::istreambuf_iterator<char>());

    if (_data.size() < 12 || (_data[0] != 'I' && _data[0] != 'P') || _data[1] != 'W' || _data[2] != 'A' || _data[3] != 'D')
    {
        throw WadError(path + " is not a Doom WAD file");
    }

    LumpReader reader(_data.data(), _data.size());
    std::size_t numLumps = reader.u32(4);
    std::size_t directory = reader.u32(8);

    if (directory > _data.size() || numLumps > (_data.size() - directory) / 16)
    {
        throw WadError(path + " has a damaged directory");
    }

    for (std::size_t i = 0; i < numLumps; ++i)
    {
        auto entry = directory + i * 16;

        Lump lump;
        lump.offset = reader.u32(entry);
        lump.size = reader.u32(entry + 4);
        lump.name = reader.name(entry + 8);

        if (lump.size > _data.size() || lump.offset > _data.size() - lump.size)
        {
            lump.offset = lump.size = 0; // damaged entry: treat it like an empty lump
        }

        _lumps.push_back(lump);
    }
}

WadFile::LumpReader WadFile::openLump(std::size_t index) const
{
    const auto& lump = _lumps.at(index);
    return LumpReader(_data.data() + lump.offset, lump.size);
}

bool WadFile::isMapLump(std::size_t index) const
{
    return index + 4 < _lumps.size() && _lumps[index + 1].name == "THINGS" && _lumps[index + 2].name == "LINEDEFS" &&
        _lumps[index + 3].name == "SIDEDEFS" && _lumps[index + 4].name == "VERTEXES";
}

std::vector<std::string> WadFile::getMapNames() const
{
    std::vector<std::string> names;

    for (std::size_t i = 0; i < _lumps.size(); ++i)
    {
        if (isMapLump(i) && std::find(names.begin(), names.end(), _lumps[i].name) == names.end())
        {
            names.push_back(_lumps[i].name);
        }
    }

    return names;
}

std::map<std::string, int> WadFile::loadTextureHeights() const
{
    std::map<std::string, int> heights;

    for (std::size_t i = 0; i < _lumps.size(); ++i)
    {
        if (_lumps[i].name != "TEXTURE1" && _lumps[i].name != "TEXTURE2") continue;

        auto lump = openLump(i);
        if (lump.size() < 4) continue;

        std::size_t count = lump.u32(0);

        for (std::size_t t = 0; t < count && 4 + t * 4 + 4 <= lump.size(); ++t)
        {
            std::size_t offset = lump.u32(4 + t * 4);

            // Not essential, so don't give up on the map if there's something wrong with a texture
            if (offset > lump.size() || lump.size() - offset < 16) continue;

            heights[lump.name(offset)] = lump.s16(offset + 14);
        }
    }

    return heights;
}

MapData WadFile::loadMap(const std::string& name) const
{
    // The last map of that name wins, like in Doom
    std::size_t base = _lumps.size();

    for (std::size_t i = _lumps.size(); i-- > 0;)
    {
        if (_lumps[i].name == name && isMapLump(i))
        {
            base = i;
            break;
        }
    }

    if (base == _lumps.size())
    {
        throw WadError("There is no map " + name + " in this WAD");
    }

    static const char* const PartNames[] = { "THINGS", "LINEDEFS", "SIDEDEFS", "VERTEXES", "SEGS", "SSECTORS",
        "NODES", "SECTORS", "REJECT", "BLOCKMAP", "BEHAVIOR" };

    std::map<std::string, std::size_t> parts;

    for (std::size_t i = base + 1; i < _lumps.size(); ++i)
    {
        auto known = std::find(std::begin(PartNames), std::end(PartNames), _lumps[i].name);
        if (known == std::end(PartNames) || !parts.emplace(_lumps[i].name, i).second) break;
    }

    if (parts.count("BEHAVIOR") > 0)
    {
        throw WadError("Map " + name + " uses the Hexen format, only maps in the original Doom format can be converted");
    }

    if (parts.count("SECTORS") == 0)
    {
        throw WadError("Map " + name + " has no sectors");
    }

    MapData map;
    map.name = name;

    auto things = openLump(parts["THINGS"]);
    for (std::size_t pos = 0; pos + 10 <= things.size(); pos += 10)
    {
        constexpr int PlayerOneStart = 1;

        if (things.s16(pos + 6) == PlayerOneStart)
        {
            // With several starts the last one is the real one, the others are "voodoo dolls"
            map.hasPlayerStart = true;
            map.playerStart = { things.s16(pos), things.s16(pos + 2) };
            map.playerAngle = things.s16(pos + 4);
        }
    }

    auto vertices = openLump(parts["VERTEXES"]);
    for (std::size_t pos = 0; pos + 4 <= vertices.size(); pos += 4)
    {
        map.vertices.push_back({ vertices.s16(pos), vertices.s16(pos + 2) });
    }

    auto sectors = openLump(parts["SECTORS"]);
    for (std::size_t pos = 0; pos + 26 <= sectors.size(); pos += 26)
    {
        Sector sector;
        sector.floor = sectors.s16(pos);
        sector.ceiling = sectors.s16(pos + 2);
        sector.sky = sectors.name(pos + 12) == "F_SKY1";
        sector.tag = sectors.s16(pos + 24);
        map.sectors.push_back(sector);
    }

    struct Side
    {
        int sector;
        int offset;
        std::string middle; // empty = no texture
    };

    std::vector<Side> sideDefs;
    auto sides = openLump(parts["SIDEDEFS"]);
    for (std::size_t pos = 0; pos + 30 <= sides.size(); pos += 30)
    {
        auto sector = sides.u16(pos + 28);
        auto middle = sides.name(pos + 20);

        sideDefs.push_back({ static_cast<std::size_t>(sector) < map.sectors.size() ? sector : -1,
            sides.s16(pos + 2), middle == "-" ? std::string() : middle });
    }

    auto textureHeights = loadTextureHeights();

    auto lines = openLump(parts["LINEDEFS"]);
    for (std::size_t pos = 0; pos + 14 <= lines.size(); pos += 14)
    {
        LineDef line;
        line.v1 = lines.u16(pos);
        line.v2 = lines.u16(pos + 2);
        constexpr int FlagBlocking = 1, FlagLowerUnpegged = 16;
        auto flags = lines.u16(pos + 4);
        line.blocking = (flags & FlagBlocking) != 0;
        line.grateOnFloor = (flags & FlagLowerUnpegged) != 0;
        line.special = lines.s16(pos + 6);
        line.tag = lines.s16(pos + 8);

        for (std::size_t s = 0; s < 2; ++s)
        {
            std::size_t side = lines.u16(pos + 10 + s * 2);
            if (side >= sideDefs.size()) continue;

            line.sector[s] = sideDefs[side].sector;

            // Both sides have their own texture, usually the same one
            if (!line.hasGrate && !sideDefs[side].middle.empty())
            {
                line.hasGrate = true;
                line.grateOffset = sideDefs[side].offset;

                auto height = textureHeights.find(sideDefs[side].middle);
                line.grateHeight = height != textureHeights.end() ? std::max(0, height->second) : 0;
            }
        }

        if (line.sector[0] < 0 || line.sector[1] < 0)
        {
            line.hasGrate = false; // the texture of a regular wall
        }

        if (static_cast<std::size_t>(line.v1) >= map.vertices.size() ||
            static_cast<std::size_t>(line.v2) >= map.vertices.size())
        {
            continue;
        }

        const auto& a = map.vertices[line.v1];
        const auto& b = map.vertices[line.v2];

        if (a.x == b.x && a.y == b.y) continue; // no length

        map.lines.push_back(line);
    }

    if (map.lines.empty())
    {
        throw WadError("Map " + name + " has no lines");
    }

    return map;
}

} // namespace

} // namespace
// End of Code Modification - Doom WAD Import
