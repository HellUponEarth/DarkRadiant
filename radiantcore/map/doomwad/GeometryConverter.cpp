// Code Modification - Doom WAD Import: this whole file is new.
#include "GeometryConverter.h"

#include <algorithm>
#include <cmath>
#include <deque>
#include <limits>
#include <locale>
#include <map>
#include <set>
#include <sstream>
#include <tuple>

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

    // What Doom's player can step up and fit into
    constexpr int DoomStepHeight = 24;
    constexpr int DoomPlayerHeight = 56;
    constexpr double MaxTreadDepth = 12; // of a step that is added

    constexpr double GrateThickness = 2;

    constexpr double Doom3StepHeight = 16; // pm_stepsize, in Doom 3 units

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
        std::size_t _numSteps = 0;
        std::vector<std::pair<Piece, double>> _stepTops; // areas of the added steps and their height
        std::size_t _numGrates = 0;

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
            if (_settings.addSteps) writeSteps();
            if (_settings.addGrates) writeGrates();

            _out << "}\n";

            writeEntities();

            ConversionResult result;
            result.mapText = _out.str();
            result.numBrushes = _numBrushes;
            result.numSteps = _numSteps;
            result.numGrates = _numGrates;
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

        // A place where the player steps up from one floor to another. It's on one of the cut lines.
        struct Rise
        {
            int line;
            int side; // the normal of the line multiplied by this points to the lower floor
            int low;
            int high;

            bool operator<(const Rise& other) const
            {
                return std::tie(line, side, low, high) < std::tie(other.line, other.side, other.low, other.high);
            }
        };

        struct Section
        {
            double begin;   // along the line
            double end;
            std::set<std::size_t> lower; // open pieces with the lower floor
        };

        // Adds steps where the player of Doom could climb a floor that is too high for the one of Doom 3
        void writeSteps()
        {
            std::map<Rise, std::vector<Section>> rises;

            for (const auto& piece : _open)
            {
                const auto& high = sectorOf(piece);

                for (std::size_t e = 0; e < piece.edges.size(); ++e)
                {
                    const auto& edge = piece.edges[e];
                    const auto& line = _lines[edge.line];
                    const auto& next = piece.edges[(e + 1) % piece.edges.size()].start;
                    auto position = [&](const Point& p) { return -line.ny * p.x + line.nx * p.y; };

                    foreachOpenBehindEdge(piece, e, [&](const Piece& other)
                    {
                        const auto& low = sectorOf(other);
                        auto height = high.floor - low.floor;

                        if (height > DoomStepHeight || height * _settings.scale <= Doom3StepHeight) return;
                        if (std::min(high.ceiling, low.ceiling) - high.floor < DoomPlayerHeight) return; // a window

                        auto begin = std::min(position(edge.start), position(next));
                        auto end = std::max(position(edge.start), position(next));
                        auto otherBegin = std::numeric_limits<double>::max();
                        auto otherEnd = std::numeric_limits<double>::lowest();

                        for (std::size_t o = 0; o < other.edges.size(); ++o)
                        {
                            if (other.edges[o].line != edge.line) continue;

                            for (const auto& p : { other.edges[o].start, other.edges[(o + 1) % other.edges.size()].start })
                            {
                                otherBegin = std::min(otherBegin, position(p));
                                otherEnd = std::max(otherEnd, position(p));
                            }
                        }

                        rises[{ edge.line, edge.side, low.floor, high.floor }].push_back({ std::max(begin, otherBegin),
                            std::min(end, otherEnd), { static_cast<std::size_t>(&other - _open.data()) } });
                    });
                }
            }

            for (auto& pair : rises)
            {
                auto& sections = pair.second;

                std::sort(sections.begin(), sections.end(),
                    [](const Section& a, const Section& b) { return a.begin < b.begin; });

                // The cuts of the partition have nothing to do with the look of the stairs
                std::vector<Section> joined;

                for (const auto& section : sections)
                {
                    if (!joined.empty() && section.begin <= joined.back().end + TouchEpsilon)
                    {
                        joined.back().end = std::max(joined.back().end, section.end);
                        joined.back().lower.insert(section.lower.begin(), section.lower.end());
                    }
                    else
                    {
                        joined.push_back(section);
                    }
                }

                for (const auto& section : joined)
                {
                    writeSteps(pair.first, section);
                }
            }
        }

        void writeSteps(const Rise& rise, const Section& section)
        {
            const auto line = _lines[rise.line]; // copy, the list grows

            // The position on the map, measured along the line and from the line to the lower side
            auto point = [&](double along, double away)
            {
                auto across = line.dist + away * rise.side;
                return Point{ line.nx * across - line.ny * along, line.ny * across + line.nx * along };
            };

            if (isBlocked(point((section.begin + section.end) / 2, 0))) return;

            auto numSteps = static_cast<int>(std::ceil((rise.high - rise.low) * _settings.scale / Doom3StepHeight - 0.001)) - 1;

            // Don't take more than the share of these steps of the lower floor, it can be a part of the stairs itself
            double tread = MaxTreadDepth * (numSteps + 1);

            // Everything the steps could reach, searching the whole map for each of the points is slow
            Piece reach;
            reach.edges = { { point(section.begin, 0) }, { point(section.end, 0) },
                { point(section.end, tread) }, { point(section.begin, tread) } };
            Bounds reachBounds(reach);
            std::vector<const Piece*> nearby;

            for (std::size_t i = 0; i < _open.size(); ++i)
            {
                if (reachBounds.touches(_openBounds[i])) nearby.push_back(&_open[i]);
            }

            for (auto share : { 0.25, 0.5, 0.75 })
            {
                auto along = section.begin + (section.end - section.begin) * share;

                for (double away = 0.5; away < tread; away += 0.5)
                {
                    auto position = point(along, away);

                    if (std::none_of(nearby.begin(), nearby.end(), [&](const Piece* piece)
                        { return sectorOf(*piece).floor == rise.low && contains(*piece, position); }))
                    {
                        tread = away;
                        break;
                    }
                }
            }

            auto depth = tread / (numSteps + 1);
            if (depth < MinWidth) return;

            auto firstLine = static_cast<int>(_lines.size());
            _lines.push_back({ -line.ny, line.nx, section.begin });
            _lines.push_back({ -line.ny, line.nx, section.end });

            for (int step = 1; step <= numSteps; ++step)
            {
                // The highest one is next to the upper floor
                auto near = line.dist + rise.side * depth * (numSteps - step);
                auto far = line.dist + rise.side * depth * (numSteps - step + 1);

                auto nearLine = step == numSteps ? rise.line : static_cast<int>(_lines.size());
                if (nearLine != rise.line) _lines.push_back({ line.nx, line.ny, near });

                auto farLine = static_cast<int>(_lines.size());
                _lines.push_back({ line.nx, line.ny, far });

                // Cutting the step out of the lower floor keeps it inside of the room. Only connected parts
                // count, there may be another room behind a thin wall.
                std::vector<Piece> parts;
                std::set<std::size_t> visited = section.lower;
                std::deque<std::size_t> pending(visited.begin(), visited.end());

                while (!pending.empty())
                {
                    auto index = pending.front();
                    pending.pop_front();

                    auto area = _open[index];
                    cut(area, firstLine, 1);
                    cut(area, firstLine + 1, -1);
                    cut(area, rise.line, rise.side);
                    cut(area, farLine, -rise.side);

                    if (area.edges.size() < 3) continue;

                    for (std::size_t e = 0; e < _open[index].edges.size(); ++e)
                    {
                        foreachOpenBehindEdge(_open[index], e, [&](const Piece& other)
                        {
                            auto otherIndex = static_cast<std::size_t>(&other - _open.data());

                            if (sectorOf(other).floor == rise.low && visited.insert(otherIndex).second)
                            {
                                pending.push_back(otherIndex);
                            }
                        });
                    }

                    if (nearLine != rise.line) cut(area, nearLine, rise.side);
                    if (area.edges.size() >= 3) parts.push_back(area);
                }

                std::vector<int> groups(parts.size(), 0);
                SectorPartition::mergePieces(parts, groups);

                for (const auto& part : parts)
                {
                    if (getWidth(part) < MinWidth) continue; // dmap would drop it

                    auto top = rise.low + (rise.high - rise.low) * step / (numSteps + 1.0);
                    _stepTops.emplace_back(part, top);

                    writeBrush(part, rise.low, top,
                        std::vector<std::string>(part.edges.size(), blockout::Wall), blockout::Hidden, blockout::Floor);
                    ++_numSteps;
                }
            }
        }

        bool contains(const Piece& piece, const Point& point) const
        {
            return std::all_of(piece.edges.begin(), piece.edges.end(), [&](const PieceEdge& edge)
            {
                const auto& line = _lines[edge.line];
                return (line.nx * point.x + line.ny * point.y - line.dist) * edge.side <= TouchEpsilon;
            });
        }

        // Keeps the part of the piece where side * (distance to the line) >= 0
        void cut(Piece& piece, int lineIndex, int side) const
        {
            if (piece.edges.size() < 3) return;

            const auto& line = _lines[lineIndex];
            std::vector<double> distances;

            for (const auto& edge : piece.edges)
            {
                auto distance = line.nx * edge.start.x + line.ny * edge.start.y - line.dist;
                distances.push_back(std::abs(distance) < TouchEpsilon ? 0 : distance);
            }

            if (std::none_of(distances.begin(), distances.end(), [&](double d) { return d * side > 0; }))
            {
                piece.edges.clear();
            }
            else if (std::any_of(distances.begin(), distances.end(), [&](double d) { return d * side < 0; }))
            {
                piece.edges = clipPolygon(piece.edges, distances, side, lineIndex);
            }
        }

        double getWidth(const Piece& piece) const
        {
            double width = std::numeric_limits<double>::max();

            for (const auto& edge : piece.edges)
            {
                const auto& line = _lines[edge.line];
                double depth = 0;

                for (const auto& other : piece.edges)
                {
                    depth = std::max(depth, std::abs(line.nx * other.start.x + line.ny * other.start.y - line.dist));
                }

                width = std::min(width, depth);
            }

            return width;
        }

        // True if there is a line nobody can walk through
        bool isBlocked(const Point& point) const
        {
            return std::any_of(_map.lines.begin(), _map.lines.end(), [&](const LineDef& line)
            {
                if (!line.blocking) return false;

                const auto& a = _map.vertices[line.v1];
                const auto& b = _map.vertices[line.v2];
                double dx = b.x - a.x, dy = b.y - a.y;
                auto length = std::hypot(dx, dy);
                auto along = ((point.x - a.x) * dx + (point.y - a.y) * dy) / length;
                auto away = ((point.x - a.x) * dy - (point.y - a.y) * dx) / length;

                return along >= 0 && along <= length && std::abs(away) < TouchEpsilon;
            });
        }

        void writeGrates()
        {
            for (const auto& line : _map.lines)
            {
                if (!line.hasGrate) continue;

                const auto& front = _map.sectors[line.sector[0]];
                const auto& back = _map.sectors[line.sector[1]];

                double bottom = std::max(front.floor, back.floor);
                double top = std::min(front.ceiling, back.ceiling);

                // These textures are drawn only once, they don't fill the opening
                if (line.grateHeight > 0)
                {
                    auto textureTop = (line.grateOnFloor ? bottom + line.grateHeight : top) + line.grateOffset;
                    top = std::min(top, textureTop);
                    bottom = std::max(bottom, textureTop - line.grateHeight);
                }

                if (top - bottom < MinWidth) continue;

                const auto& a = _map.vertices[line.v1];
                const auto& b = _map.vertices[line.v2];
                double dx = b.x - a.x, dy = b.y - a.y;
                auto length = std::hypot(dx, dy);
                dx /= length;
                dy /= length;

                auto first = static_cast<int>(_lines.size());
                auto across = dy * a.x - dx * a.y;
                auto along = dx * a.x + dy * a.y;

                _lines.push_back({ dy, -dx, across - GrateThickness / 2 });
                _lines.push_back({ dy, -dx, across + GrateThickness / 2 });
                _lines.push_back({ dx, dy, along });
                _lines.push_back({ dx, dy, along + length });

                // Only the planes matter for the brush
                Piece box;
                box.edges = { { {}, first, -1 }, { {}, first + 2, -1 }, { {}, first + 1, 1 }, { {}, first + 3, 1 } };

                // One material on all sides, an opaque one would make dmap treat the brush as a wall
                std::string material = line.blocking ? blockout::Grate : blockout::PassableGrate;
                writeBrush(box, bottom, top, std::vector<std::string>(4, material), material, material);
                ++_numGrates;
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
        double getFloorHeight(const Point& point)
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

            if (height == std::numeric_limits<double>::lowest()) height = sectorOf(_open.front()).floor;

            // The start can be right in front of a higher floor. The player would be stuck in the added steps
            // and dmap would report a leak, because nothing is left in the rooms to start from.
            Piece player;
            auto line = static_cast<int>(_lines.size());
            _lines.push_back({ 1, 0, point.x + reach });
            _lines.push_back({ 0, 1, point.y + reach });
            _lines.push_back({ 1, 0, point.x - reach });
            _lines.push_back({ 0, 1, point.y - reach });
            player.edges = { { { point.x + reach, point.y - reach }, line, 1 }, { { point.x + reach, point.y + reach }, line + 1, 1 },
                { { point.x - reach, point.y + reach }, line + 2, -1 }, { { point.x - reach, point.y - reach }, line + 3, -1 } };

            for (const auto& step : _stepTops)
            {
                if (step.second > height && touches(player, step.first)) height = step.second;
            }

            return height;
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
