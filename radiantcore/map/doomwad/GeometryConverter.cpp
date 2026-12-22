// Code Modification - Doom WAD Import: this whole file is new.
#include "GeometryConverter.h"

#include <algorithm>
#include <cmath>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>

#include "SectorPartition.h"

namespace map
{

namespace wad
{

namespace
{
    // Doom units
    constexpr double BrushThickness = 16;
    constexpr int DoorGap = 4; // Doom's doors stop this far below the ceiling
    constexpr double TouchEpsilon = 0.05;

    // dmap throws away brushes that are too thin, which leaves a hole in the map
    constexpr double MinWidth = 0.75;
    constexpr double ThinBrushPadding = 1;

    // Doom 3 units per repetition of the blockout textures
    constexpr double TextureSize = 128;

    struct Bounds
    {
        double minX = std::numeric_limits<double>::max(), minY = minX;
        double maxX = std::numeric_limits<double>::lowest(), maxY = maxX;

        Bounds(const Piece& piece)
        {
            for (const auto& edge : piece.edges)
            {
                minX = std::min(minX, edge.start.x);
                minY = std::min(minY, edge.start.y);
                maxX = std::max(maxX, edge.start.x);
                maxY = std::max(maxY, edge.start.y);
            }
        }

        bool touches(const Bounds& other) const
        {
            return minX <= other.maxX + TouchEpsilon && other.minX <= maxX + TouchEpsilon &&
                minY <= other.maxY + TouchEpsilon && other.minY <= maxY + TouchEpsilon;
        }
    };

    // The special numbers of lines that work a door
    bool isDoorSpecial(int special)
    {
        static const std::set<int> DoorSpecials
        {
            1, 2, 3, 4, 16, 26, 27, 28, 29, 31, 32, 33, 34, 42, 46, 50, 61, 63, 75, 76, 86, 90, 99, 103,
            105, 106, 107, 108, 109, 110, 111, 112, 113, 114, 115, 116, 117, 118, 133, 134, 135, 136, 137
        };

        return DoorSpecials.count(special) > 0;
    }

    // Raises the ceiling of closed doors to where they would stop. Returns the number of doors.
    std::size_t openDoorSectors(MapData& map)
    {
        std::set<int> doorTags;
        std::set<int> doors;

        for (const auto& line : map.lines)
        {
            if (!isDoorSpecial(line.special)) continue;

            if (line.tag != 0)
            {
                doorTags.insert(line.tag);
            }
            else if (line.sector[1] >= 0)
            {
                doors.insert(line.sector[1]); // doors opened by hand are behind the line
            }
        }

        for (std::size_t s = 0; s < map.sectors.size(); ++s)
        {
            if (doorTags.count(map.sectors[s].tag) > 0) doors.insert(static_cast<int>(s));
        }

        const auto original = map.sectors;
        std::size_t numOpened = 0;

        for (auto door : doors)
        {
            auto& sector = map.sectors[door];
            if (sector.ceiling > sector.floor) continue; // is open already

            auto lowest = std::numeric_limits<int>::max();

            for (const auto& line : map.lines)
            {
                for (int side = 0; side < 2; ++side)
                {
                    auto other = line.sector[1 - side];
                    if (line.sector[side] != door || other < 0 || other == door) continue;

                    // Another closed door next to this one says nothing about the height
                    if (original[other].ceiling > original[other].floor)
                    {
                        lowest = std::min(lowest, original[other].ceiling);
                    }
                }
            }

            if (lowest != std::numeric_limits<int>::max() && lowest - DoorGap > sector.floor)
            {
                sector.ceiling = lowest - DoorGap;
                ++numOpened;
            }
        }

        return numOpened;
    }

    class GeometryConverter
    {
    private:
        const MapData& _map;
        const ConversionSettings& _settings;
        SectorPartition _partition;

        std::vector<CutLine> _lines; // of the partition, plus the ones of padded brushes
        std::vector<Piece> _open;   // the unmerged pieces with some room in them
        std::vector<Bounds> _openBounds;
        std::map<int, std::vector<std::size_t>> _openByLine; // pieces with an edge on that line

        std::ostringstream _out;
        std::size_t _numBrushes = 0;

    public:
        GeometryConverter(const MapData& map, const ConversionSettings& settings) :
            _map(map),
            _settings(settings),
            _partition(map),
            _lines(_partition.getLines())
        {
            _out.imbue(std::locale::classic()); // never write a decimal comma
            _out.precision(17);
        }

        ConversionResult run()
        {
            std::vector<Piece> solid;
            std::vector<int> solidGroups;

            for (const auto& piece : _partition.getPieces())
            {
                if (piece.sector >= 0 && _map.sectors[piece.sector].ceiling > _map.sectors[piece.sector].floor)
                {
                    _open.push_back(piece);
                    _openBounds.emplace_back(piece);

                    for (const auto& edge : piece.edges)
                    {
                        auto& list = _openByLine[edge.line];
                        if (list.empty() || list.back() != _open.size() - 1) list.push_back(_open.size() - 1);
                    }
                }
                else
                {
                    solid.push_back(piece);
                    // Sectors without room keep their own brushes, they're often meant to open
                    solidGroups.push_back(piece.sector);
                }
            }

            if (_open.empty())
            {
                throw WadError("Map " + _map.name + " has no open space");
            }

            _out << "Version 2\n// entity 0\n{\n\"classname\" \"worldspawn\"\n";

            writeSolids(solid, solidGroups);
            writeFloors();
            writeCeilings();

            _out << "}\n";

            writeEntities();

            ConversionResult result;
            result.mapText = _out.str();
            result.numBrushes = _numBrushes;
            return result;
        }

    private:
        const Sector& sectorOf(const Piece& piece) const
        {
            return _map.sectors[piece.sector];
        }

        // Separating axis test, true if the pieces overlap or have a common border or corner
        bool touches(const Piece& a, const Piece& b) const
        {
            for (const auto* pair : { &a, &b })
            {
                const auto& other = pair == &a ? b : a;

                for (const auto& edge : pair->edges)
                {
                    const auto& line = _lines[edge.line];

                    bool separates = std::all_of(other.edges.begin(), other.edges.end(), [&](const PieceEdge& e)
                    {
                        return (line.nx * e.start.x + line.ny * e.start.y - line.dist) * edge.side > TouchEpsilon;
                    });

                    if (separates) return false;
                }
            }

            return true;
        }

        template<typename Functor>
        void foreachOpenTouching(const Piece& piece, const Functor& functor) const
        {
            Bounds bounds(piece);

            for (std::size_t i = 0; i < _open.size(); ++i)
            {
                if (bounds.touches(_openBounds[i]) && touches(piece, _open[i]))
                {
                    functor(_open[i]);
                }
            }
        }

        // Visits the open pieces on the other side of the given edge
        template<typename Functor>
        void foreachOpenBehindEdge(const Piece& piece, std::size_t edgeIndex, const Functor& functor) const
        {
            const auto& edge = piece.edges[edgeIndex];
            const auto& end = piece.edges[(edgeIndex + 1) % piece.edges.size()].start;

            auto found = _openByLine.find(edge.line);
            if (found == _openByLine.end()) return;

            auto dx = end.x - edge.start.x, dy = end.y - edge.start.y;
            auto len = std::hypot(dx, dy);
            if (len <= 0) return;

            for (auto index : found->second)
            {
                const auto& other = _open[index];

                for (std::size_t e = 0; e < other.edges.size(); ++e)
                {
                    if (other.edges[e].line != edge.line || other.edges[e].side == edge.side) continue;

                    const auto& p = other.edges[e].start;
                    const auto& q = other.edges[(e + 1) % other.edges.size()].start;

                    auto t0 = ((p.x - edge.start.x) * dx + (p.y - edge.start.y) * dy) / len;
                    auto t1 = ((q.x - edge.start.x) * dx + (q.y - edge.start.y) * dy) / len;

                    if (std::min(std::max(t0, t1), len) - std::max(std::min(t0, t1), 0.0) > TouchEpsilon)
                    {
                        functor(other);
                    }
                }
            }
        }

        // Nearly parallel lines leave long slivers between them. Replaces those with a box around them that is
        // thick enough for dmap. The box grows to one side only, where no open neighbour is in the way if
        // possible: inTheWay tells if the bigger brush would be visible in that neighbour.
        template<typename Functor>
        void padThinPiece(Piece& piece, std::vector<std::string>& materials, const Functor& inTheWay)
        {
            double width = std::numeric_limits<double>::max();
            CutLine across;

            for (const auto& edge : piece.edges)
            {
                const auto& line = _lines[edge.line];
                double depth = 0;

                for (const auto& other : piece.edges)
                {
                    depth = std::max(depth, std::abs(line.nx * other.start.x + line.ny * other.start.y - line.dist));
                }

                if (depth < width)
                {
                    width = depth;
                    across = line;
                }
            }

            if (width >= MinWidth) return;

            // The extents of the sliver across and along its longest side
            double nx = across.nx, ny = across.ny;
            double min = std::numeric_limits<double>::max(), max = std::numeric_limits<double>::lowest();
            double begin = min, end = max;

            for (const auto& edge : piece.edges)
            {
                min = std::min(min, nx * edge.start.x + ny * edge.start.y);
                max = std::max(max, nx * edge.start.x + ny * edge.start.y);
                begin = std::min(begin, -ny * edge.start.x + nx * edge.start.y);
                end = std::max(end, -ny * edge.start.x + nx * edge.start.y);
            }

            bool frontBlocked = false, backBlocked = false;

            foreachOpenTouching(piece, [&](const Piece& open)
            {
                if (!inTheWay(open)) return;

                for (const auto& edge : open.edges)
                {
                    auto distance = nx * edge.start.x + ny * edge.start.y;
                    frontBlocked |= distance > max + TouchEpsilon;
                    backBlocked |= distance < min - TouchEpsilon;
                }
            });

            if (frontBlocked && !backBlocked)
            {
                min -= ThinBrushPadding;
            }
            else
            {
                max += ThinBrushPadding;
            }

            auto corner = [&](double a, double b) { return Point{ nx * a - ny * b, ny * a + nx * b }; };
            auto first = static_cast<int>(_lines.size());

            _lines.push_back({ -ny, nx, begin });
            _lines.push_back({ nx, ny, max });
            _lines.push_back({ -ny, nx, end });
            _lines.push_back({ nx, ny, min });

            piece.edges = {
                { corner(min, begin), first, -1 },
                { corner(max, begin), first + 1, 1 },
                { corner(max, end), first + 2, 1 },
                { corner(min, end), first + 3, -1 },
            };

            auto visible = std::find_if(materials.begin(), materials.end(),
                [](const std::string& material) { return material != blockout::Hidden; });
            materials.assign(4, visible != materials.end() ? std::string(*visible) : std::string(blockout::Hidden));
        }

        void writeSolids(std::vector<Piece>& pieces, std::vector<int>& groups)
        {
            SectorPartition::mergePieces(pieces, groups);

            for (auto& piece : pieces)
            {
                double bottom = std::numeric_limits<double>::max();
                double top = std::numeric_limits<double>::lowest();

                foreachOpenTouching(piece, [&](const Piece& open)
                {
                    bottom = std::min<double>(bottom, sectorOf(open).floor);
                    top = std::max<double>(top, sectorOf(open).ceiling);
                });

                if (bottom > top) continue; // doesn't border on any room, not needed

                std::vector<std::string> materials;

                for (std::size_t e = 0; e < piece.edges.size(); ++e)
                {
                    bool visible = false;
                    foreachOpenBehindEdge(piece, e, [&](const Piece&) { visible = true; });
                    materials.push_back(visible ? blockout::Wall : blockout::Hidden);
                }

                padThinPiece(piece, materials, [](const Piece&) { return true; });
                writeBrush(piece, bottom - BrushThickness, top + BrushThickness, materials, blockout::Hidden, blockout::Hidden);
            }
        }

        void writeFloors()
        {
            auto pieces = _open;
            std::vector<int> groups;
            for (const auto& piece : pieces) groups.push_back(sectorOf(piece).floor);

            SectorPartition::mergePieces(pieces, groups);

            for (std::size_t p = 0; p < pieces.size(); ++p)
            {
                auto top = groups[p];
                double lowest = top;

                foreachOpenTouching(pieces[p], [&](const Piece& open)
                {
                    lowest = std::min<double>(lowest, sectorOf(open).floor);
                });

                std::vector<std::string> materials;

                for (std::size_t e = 0; e < pieces[p].edges.size(); ++e)
                {
                    bool visible = false;
                    foreachOpenBehindEdge(pieces[p], e, [&](const Piece& open)
                    {
                        visible |= sectorOf(open).floor < top;
                    });
                    materials.push_back(visible ? blockout::Wall : blockout::Hidden);
                }

                padThinPiece(pieces[p], materials, [&](const Piece& open) { return sectorOf(open).floor < top; });
                writeBrush(pieces[p], lowest - BrushThickness, top, materials, blockout::Hidden, blockout::Floor);
            }
        }

        void writeCeilings()
        {
            auto pieces = _open;
            std::vector<int> groups;

            for (const auto& piece : pieces)
            {
                groups.push_back(sectorOf(piece).ceiling * 2 + (sectorOf(piece).sky ? 1 : 0));
            }

            SectorPartition::mergePieces(pieces, groups);

            for (auto& piece : pieces)
            {
                auto bottom = sectorOf(piece).ceiling;
                auto sky = sectorOf(piece).sky;
                double highest = bottom;

                foreachOpenTouching(piece, [&](const Piece& open)
                {
                    highest = std::max<double>(highest, sectorOf(open).ceiling);
                });

                std::vector<std::string> materials;

                for (std::size_t e = 0; e < piece.edges.size(); ++e)
                {
                    std::string material = blockout::Hidden;

                    foreachOpenBehindEdge(piece, e, [&](const Piece& open)
                    {
                        if (sectorOf(open).ceiling <= bottom) return;

                        // Doom doesn't draw the step between two skies of different height
                        if (!sky || !sectorOf(open).sky)
                        {
                            material = blockout::Wall;
                        }
                        else if (material == blockout::Hidden)
                        {
                            material = blockout::Sky;
                        }
                    });

                    materials.push_back(material);
                }

                padThinPiece(piece, materials, [&](const Piece& open) { return sectorOf(open).ceiling > bottom; });
                writeBrush(piece, bottom, highest + BrushThickness, materials,
                    sky ? blockout::Sky : blockout::Ceiling, blockout::Hidden);
            }
        }

        void writeFace(double nx, double ny, double nz, double dist, const std::string& material)
        {
            // All projections start at the world origin, so the grid lines run on across brushes.
            // Map files store the negative distance.
            _out << "( " << nx + 0.0 << " " << ny + 0.0 << " " << nz << " " << -dist + 0.0 << " ) "
                "( ( " << 1 / TextureSize << " 0 0 ) ( 0 " << 1 / TextureSize << " 0 ) ) "
                "\"" << material << "\" 0 0 0\n";
        }

        // Heights are in Doom units. The materials are the ones of the vertical faces.
        void writeBrush(const Piece& piece, double bottom, double top, const std::vector<std::string>& materials,
            const std::string& bottomMaterial, const std::string& topMaterial)
        {
            _out << "// primitive " << _numBrushes++ << "\n{\nbrushDef3\n{\n";

            for (std::size_t e = 0; e < piece.edges.size(); ++e)
            {
                const auto& edge = piece.edges[e];
                const auto& line = _lines[edge.line];

                writeFace(line.nx * edge.side, line.ny * edge.side, 0,
                    line.dist * edge.side * _settings.scale, materials[e]);
            }

            writeFace(0, 0, 1, top * _settings.scale, topMaterial);
            writeFace(0, 0, -1, -bottom * _settings.scale, bottomMaterial);

            _out << "}\n}\n";
        }

        void writeEntities()
        {
            int entity = 1;

            if (_settings.addPlayerStart)
            {
                auto start = findPlayerStart();

                _out << "// entity " << entity++ << "\n{\n\"classname\" \"info_player_start\"\n"
                    "\"name\" \"info_player_start_1\"\n"
                    "\"origin\" \"" << start.x * _settings.scale << " " << start.y * _settings.scale << " "
                    << getFloorHeight(start) * _settings.scale + 1 << "\"\n"
                    "\"angle\" \"" << _map.playerAngle << "\"\n}\n";
            }

            if (_settings.addPreviewLight)
            {
                double mins[3], maxs[3];

                for (int i = 0; i < 3; ++i)
                {
                    mins[i] = std::numeric_limits<double>::max();
                    maxs[i] = std::numeric_limits<double>::lowest();
                }

                for (std::size_t i = 0; i < _open.size(); ++i)
                {
                    mins[0] = std::min(mins[0], _openBounds[i].minX);
                    mins[1] = std::min(mins[1], _openBounds[i].minY);
                    mins[2] = std::min<double>(mins[2], sectorOf(_open[i]).floor);
                    maxs[0] = std::max(maxs[0], _openBounds[i].maxX);
                    maxs[1] = std::max(maxs[1], _openBounds[i].maxY);
                    maxs[2] = std::max<double>(maxs[2], sectorOf(_open[i]).ceiling);
                }

                _out << "// entity " << entity++ << "\n{\n\"classname\" \"light\"\n\"name\" \"blockout_preview_light\"\n"
                    "\"texture\" \"" << blockout::Light << "\"\n\"noshadows\" \"1\"\n\"_color\" \"0.5 0.5 0.5\"\n";

                // The center of the map can be outside of its rooms, dmap would report a leak there.
                // The player always starts in a room, half of its lowest possible height is above the floor.
                auto position = findPlayerStart();
                double origin[3] = { position.x, position.y, getFloorHeight(position) + 0.5 };

                _out << "\"origin\" \"";
                for (int i = 0; i < 3; ++i)
                {
                    _out << (i > 0 ? " " : "") << origin[i] * _settings.scale;
                }

                _out << "\"\n\"light_radius\" \"";
                for (int i = 0; i < 3; ++i)
                {
                    _out << (i > 0 ? " " : "") << (std::max(maxs[i] - origin[i], origin[i] - mins[i]) + BrushThickness) * _settings.scale;
                }

                _out << "\"\n}\n";
            }
        }

        bool isOpen(const Point& point) const
        {
            auto sector = _partition.findSector(point);
            return sector >= 0 && _map.sectors[sector].ceiling > _map.sectors[sector].floor;
        }

        Point findPlayerStart() const
        {
            Point start{ static_cast<double>(_map.playerStart.x), static_cast<double>(_map.playerStart.y) };

            if (_map.hasPlayerStart && isOpen(start)) return start;

            // Without a usable start take the middle of the first room
            Point sum;
            for (const auto& edge : _open.front().edges)
            {
                sum.x += edge.start.x / _open.front().edges.size();
                sum.y += edge.start.y / _open.front().edges.size();
            }
            return sum;
        }

        // The player is 32 units wide and stands on the highest floor below
        double getFloorHeight(const Point& point) const
        {
            auto reach = 16 / _settings.scale;
            double height = std::numeric_limits<double>::lowest();

            for (int dy = -1; dy <= 1; ++dy)
            {
                for (int dx = -1; dx <= 1; ++dx)
                {
                    Point corner{ point.x + dx * reach, point.y + dy * reach };
                    if (isOpen(corner))
                    {
                        height = std::max<double>(height, _map.sectors[_partition.findSector(corner)].floor);
                    }
                }
            }

            return height == std::numeric_limits<double>::lowest() ? sectorOf(_open.front()).floor : height;
        }
    };
}

ConversionResult convertGeometry(MapData map, const ConversionSettings& settings)
{
    if (!(settings.scale >= 0.1 && settings.scale <= 10))
    {
        throw WadError("The scale must be between 0.1 and 10");
    }

    auto numOpenedDoors = settings.openDoors ? openDoorSectors(map) : 0;

    auto result = GeometryConverter(map, settings).run();
    result.numOpenedDoors = numOpenedDoors;

    return result;
}

} // namespace

} // namespace
// End of Code Modification - Doom WAD Import
