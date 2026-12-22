// Code Modification - Doom WAD Import: this whole file is new.
#include "RadiantTest.h"

#include <cstdint>
#include <fstream>

#include "ibrush.h"
#include "idoomwad.h"
#include "ientity.h"
#include "ishaders.h"
#include "os/file.h"
#include "os/fs.h"

#include "algorithm/Scene.h"

namespace test
{

using DoomWadConverterTest = RadiantTest;

namespace
{

// Builds WAD files, so the tests don't need any game data
class WadBuilder
{
private:
    std::string _vertices, _lines, _sides, _sectors, _things;
    int _numVertices = 0, _numSides = 0, _numSectors = 0;

    static void add16(std::string& data, int value)
    {
        data += static_cast<char>(value & 0xff);
        data += static_cast<char>((value >> 8) & 0xff);
    }

    static void add32(std::string& data, std::size_t value)
    {
        add16(data, static_cast<int>(value & 0xffff));
        add16(data, static_cast<int>(value >> 16));
    }

    static void addName(std::string& data, std::string name)
    {
        name.resize(8, '\0');
        data += name;
    }

public:
    static constexpr int NoSide = 0xffff;

    int sector(int floor, int ceiling, const std::string& ceilingFlat = "CEIL1_1", int tag = 0)
    {
        add16(_sectors, floor);
        add16(_sectors, ceiling);
        addName(_sectors, "FLOOR0_1");
        addName(_sectors, ceilingFlat);
        add16(_sectors, 160);
        add16(_sectors, 0);
        add16(_sectors, tag);
        return _numSectors++;
    }

    // Line with the given sectors on its right and left hand side, -1 = none
    void line(int x1, int y1, int x2, int y2, int right, int left = -1, int special = 0)
    {
        for (auto value : { x1, y1, x2, y2 }) add16(_vertices, value);

        add16(_lines, _numVertices);
        add16(_lines, _numVertices + 1);
        add16(_lines, left >= 0 ? 4 : 1);
        add16(_lines, special);
        add16(_lines, 0);
        _numVertices += 2;

        for (auto sector : { right, left })
        {
            if (sector < 0)
            {
                add16(_lines, NoSide);
                continue;
            }

            add16(_lines, _numSides++);
            add16(_sides, 0);
            add16(_sides, 0);
            for (int i = 0; i < 3; ++i) addName(_sides, "-");
            add16(_sides, sector);
        }
    }

    void playerStart(int x, int y, int angle)
    {
        for (auto value : { x, y, angle, 1, 7 }) add16(_things, value);
    }

    std::string build(const std::string& mapName) const
    {
        std::vector<std::pair<std::string, std::string>> lumps
        {
            { mapName, "" }, { "THINGS", _things }, { "LINEDEFS", _lines }, { "SIDEDEFS", _sides },
            { "VERTEXES", _vertices }, { "SECTORS", _sectors }
        };

        std::string body, directory;

        for (const auto& lump : lumps)
        {
            add32(directory, 12 + body.size());
            add32(directory, lump.second.size());
            addName(directory, lump.first);
            body += lump.second;
        }

        std::string wad = "PWAD";
        add32(wad, lumps.size());
        add32(wad, 12 + body.size());
        return wad + body + directory;
    }
};

// Two rooms (floor 0 and 24, the second one with open sky) with a closed door in between
WadBuilder createTwoRooms()
{
    WadBuilder wad;

    auto left = wad.sector(0, 128);
    auto door = wad.sector(0, 0);
    auto right = wad.sector(24, 160, "F_SKY1");

    wad.line(0, 0, 0, 256, left);
    wad.line(0, 256, 256, 256, left);
    wad.line(256, 256, 256, 160, left);
    wad.line(256, 160, 256, 96, left, door, 1);
    wad.line(256, 96, 256, 0, left);
    wad.line(256, 0, 0, 0, left);

    wad.line(256, 160, 272, 160, door);
    wad.line(272, 96, 256, 96, door);

    wad.line(272, 96, 272, 160, right, door, 1);
    wad.line(272, 160, 272, 256, right);
    wad.line(272, 256, 528, 256, right);
    wad.line(528, 256, 528, 0, right);
    wad.line(528, 0, 272, 0, right);
    wad.line(272, 0, 272, 96, right);

    wad.playerStart(64, 128, 90);
    return wad;
}

std::string writeWad(const std::string& folder, const std::string& data)
{
    auto path = folder + "doomwad_test.wad";
    std::ofstream(path, std::ios::binary) << data;
    return path;
}

// Number of brushes in the map around this position (in Doom 3 units)
std::size_t countBrushesAt(const Vector3& point)
{
    std::size_t count = 0;

    algorithm::findFirstBrush(algorithm::findWorldspawn(GlobalMapModule().getRoot()), [&](const IBrushNodePtr& node)
    {
        auto& brush = node->getIBrush();
        bool inside = true;

        for (std::size_t i = 0; i < brush.getNumFaces(); ++i)
        {
            const auto& plane = brush.getFace(i).getPlane3();
            inside &= plane.normal().dot(point) <= plane.dist();
        }

        count += inside ? 1 : 0;
        return false;
    });

    return count;
}

std::string getMaterialAt(const Vector3& pointOnFace, const Vector3& normal)
{
    std::string material;

    algorithm::findFirstBrush(algorithm::findWorldspawn(GlobalMapModule().getRoot()), [&](const IBrushNodePtr& node)
    {
        auto& brush = node->getIBrush();

        for (std::size_t i = 0; i < brush.getNumFaces(); ++i)
        {
            const auto& plane = brush.getFace(i).getPlane3();
            bool matches = plane.normal().dot(normal) > 0.999 && std::abs(plane.normal().dot(pointOnFace) - plane.dist()) < 0.01;

            for (std::size_t k = 0; matches && k < brush.getNumFaces(); ++k)
            {
                const auto& other = brush.getFace(k).getPlane3();
                matches = k == i || other.normal().dot(pointOnFace) < other.dist();
            }

            if (matches)
            {
                material = brush.getFace(i).getShader();
                return true;
            }
        }

        return false;
    });

    return material;
}

}

TEST_F(DoomWadConverterTest, ListsMaps)
{
    auto wad = writeWad(_context.getTemporaryDataPath(), createTwoRooms().build("E1M1"));

    EXPECT_EQ(GlobalDoomWadConverter().getMapNames(wad), std::vector<std::string>{ "E1M1" });
}

TEST_F(DoomWadConverterTest, ConvertedMapLoads)
{
    map::wad::ConversionSettings settings;
    settings.wadPath = writeWad(_context.getTemporaryDataPath(), createTwoRooms().build("E1M1"));
    settings.mapName = "e1m1";

    std::string mapPath = _context.getTemporaryDataPath() + "doomwad_test.map";
    auto result = GlobalDoomWadConverter().convertToFile(settings, mapPath);

    EXPECT_EQ(result.numOpenedDoors, 1);
    EXPECT_GT(result.numBrushes, 0);

    GlobalCommandSystem().executeCommand("OpenMap", mapPath);

    // All positions are scaled by 1.5
    EXPECT_EQ(countBrushesAt({ 150, 150, 30 }), 0) << "First room should be open";
    EXPECT_EQ(countBrushesAt({ 150, 150, 1 }), 0);
    EXPECT_EQ(countBrushesAt({ 150, 150, -1 }), 1) << "Floor of the first room is missing";
    EXPECT_EQ(countBrushesAt({ 150, 150, 191 }), 0);
    EXPECT_EQ(countBrushesAt({ 150, 150, 193 }), 1) << "Ceiling of the first room is missing";

    EXPECT_EQ(countBrushesAt({ 600, 150, 35 }), 1) << "The floor of the second room is higher";
    EXPECT_EQ(countBrushesAt({ 600, 150, 37 }), 0);
    EXPECT_EQ(countBrushesAt({ 600, 150, 239 }), 0);
    EXPECT_EQ(countBrushesAt({ 600, 150, 241 }), 1);

    // The door stops 4 Doom units below the lower one of the neighbouring ceilings: (128 - 4) * 1.5
    EXPECT_EQ(countBrushesAt({ 396, 192, 185 }), 0);
    EXPECT_EQ(countBrushesAt({ 396, 192, 187 }), 1);
    EXPECT_EQ(countBrushesAt({ 396, 100, 50 }), 1) << "The wall next to the door is missing";

    for (const auto& outside : { Vector3(-1, 150, 50), Vector3(793, 150, 50), Vector3(150, -1, 50), Vector3(150, 385, 50) })
    {
        EXPECT_EQ(countBrushesAt(outside), 1) << "No wall at " << outside;
    }

    EXPECT_EQ(getMaterialAt({ 150, 150, 0 }, { 0, 0, 1 }), "textures/blockout/floor");
    EXPECT_EQ(getMaterialAt({ 150, 150, 192 }, { 0, 0, -1 }), "textures/blockout/ceiling");
    EXPECT_EQ(getMaterialAt({ 600, 150, 240 }, { 0, 0, -1 }), "textures/blockout/sky");
    EXPECT_EQ(getMaterialAt({ 0, 150, 50 }, { 1, 0, 0 }), "textures/blockout/wall");

    auto start = algorithm::getEntityByName(GlobalMapModule().getRoot(), "info_player_start_1");
    ASSERT_TRUE(start);
    EXPECT_EQ(start->tryGetEntity()->getKeyValue("origin"), "96 192 1");
    EXPECT_EQ(start->tryGetEntity()->getKeyValue("angle"), "90");

    // These are usable right away
    GlobalCommandSystem().executeCommand("ReloadDecls");
    EXPECT_TRUE(GlobalMaterialManager().materialExists("textures/blockout/wall"));

    auto modPath = fs::path(GlobalGameManager().getMapPath()).parent_path().parent_path();
    fs::remove(modPath / "materials/blockout.mtr");
    fs::remove_all(modPath / "textures/blockout");
    fs::remove(mapPath);
    fs::remove(settings.wadPath);
}

TEST_F(DoomWadConverterTest, OptionsAreRespected)
{
    map::wad::ConversionSettings settings;
    settings.wadPath = writeWad(_context.getTemporaryDataPath(), createTwoRooms().build("MAP01"));
    settings.mapName = "MAP01";
    settings.scale = 1;
    settings.openDoors = false;
    settings.addPlayerStart = false;
    settings.addPreviewLight = false;

    auto result = GlobalDoomWadConverter().convert(settings);

    EXPECT_EQ(result.numOpenedDoors, 0);
    EXPECT_EQ(result.mapText.find("info_player_start"), std::string::npos);
    EXPECT_EQ(result.mapText.find("\"light\""), std::string::npos);
    EXPECT_NE(result.mapText.find("( 0 0 1 -24 )"), std::string::npos) << "Floor at 24 expected";
}

TEST_F(DoomWadConverterTest, DamagedFilesAreRejected)
{
    auto data = createTwoRooms().build("E1M1");
    map::wad::ConversionSettings settings;
    settings.mapName = "E1M1";

    settings.wadPath = writeWad(_context.getTemporaryDataPath(), "This is not a WAD");
    EXPECT_THROW(GlobalDoomWadConverter().getMapNames(settings.wadPath), std::runtime_error);

    // None of the truncated files may crash
    for (std::size_t size = 0; size < data.size(); size += 7)
    {
        settings.wadPath = writeWad(_context.getTemporaryDataPath(), data.substr(0, size));
        EXPECT_THROW(GlobalDoomWadConverter().convert(settings), std::runtime_error);
    }

    settings.wadPath = writeWad(_context.getTemporaryDataPath(), data);
    settings.mapName = "E9M9";
    EXPECT_THROW(GlobalDoomWadConverter().convert(settings), std::runtime_error);

    fs::remove(settings.wadPath);
}

}
// End of Code Modification - Doom WAD Import
