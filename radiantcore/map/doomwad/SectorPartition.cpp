// Code Modification - Doom WAD Import: this whole file is new.
#include "SectorPartition.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <limits>
#include <map>
#include <numeric>
#include <set>
#include <tuple>

namespace map
{

namespace wad
{

namespace
{
    // Doom's vertices are integers, so a point closer than this to a line is meant to be on it
    constexpr double OnLineEpsilon = 0.02;

    double cross(const Point& a, const Point& b, const Point& c)
    {
        return (b.x - a.x) * (c.y - a.y) - (b.y - a.y) * (c.x - a.x);
    }

    double length(const Point& a, const Point& b)
    {
        return std::hypot(b.x - a.x, b.y - a.y);
    }

    bool samePoint(const Point& a, const Point& b)
    {
        return std::abs(a.x - b.x) < OnLineEpsilon && std::abs(a.y - b.y) < OnLineEpsilon;
    }

    Point intersect(const Point& a, const Point& b, double distA, double distB)
    {
        auto f = distA / (distA - distB);
        return { a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f };
    }

    Point centroid(const std::vector<PieceEdge>& polygon)
    {
        // Area weighted, the average of the corners can be on the border of thin pieces
        double area = 0;
        Point sum;
        const auto& origin = polygon[0].start;

        for (std::size_t i = 1; i + 1 < polygon.size(); ++i)
        {
            const auto& b = polygon[i].start;
            const auto& c = polygon[i + 1].start;
            auto part = cross(origin, b, c);

            area += part;
            sum.x += part * (origin.x + b.x + c.x) / 3;
            sum.y += part * (origin.y + b.y + c.y) / 3;
        }

        return std::abs(area) < 1e-12 ? origin : Point{ sum.x / area, sum.y / area };
    }

    // The part of a convex polygon where side * (distance to the line) >= 0
    std::vector<PieceEdge> clip(const std::vector<PieceEdge>& polygon, const std::vector<double>& distances, int side, int line)
    {
        std::vector<PieceEdge> result;

        for (std::size_t i = 0; i < polygon.size(); ++i)
        {
            auto next = (i + 1) % polygon.size();
            auto da = distances[i] * side;
            auto db = distances[next] * side;
            const auto& edge = polygon[i];

            // The outward normal of the new edge points to the other side
            if (da >= 0)
            {
                // An edge that starts on the line and leaves is replaced by the new edge
                result.push_back(da == 0 && db < 0 ? PieceEdge{ edge.start, line, -side } : edge);
            }

            if (da > 0 && db < 0)
            {
                result.push_back({ intersect(edge.start, polygon[next].start, distances[i], distances[next]), line, -side });
            }
            else if (da < 0 && db > 0)
            {
                result.push_back({ intersect(edge.start, polygon[next].start, distances[i], distances[next]), edge.line, edge.side });
            }
        }

        return result;
    }
}

SectorPartition::SectorPartition(const MapData& map) :
    _map(map)
{
    Point mins{ std::numeric_limits<double>::max(), std::numeric_limits<double>::max() };
    Point maxs{ std::numeric_limits<double>::lowest(), std::numeric_limits<double>::lowest() };

    // Lines in line with each other share one entry. All coordinates are integers, so this is exact.
    std::map<std::tuple<int64_t, int64_t, int64_t>, int> lineIndex;
    std::vector<Segment> segments;

    for (const auto& line : map.lines)
    {
        const auto& v1 = map.vertices[line.v1];
        const auto& v2 = map.vertices[line.v2];

        Point a{ static_cast<double>(v1.x), static_cast<double>(v1.y) };
        Point b{ static_cast<double>(v2.x), static_cast<double>(v2.y) };

        for (const auto& p : { a, b })
        {
            mins = { std::min(mins.x, p.x), std::min(mins.y, p.y) };
            maxs = { std::max(maxs.x, p.x), std::max(maxs.y, p.y) };
        }

        // Lines with the same sector on both sides don't separate anything
        if (line.sector[0] == line.sector[1]) continue;

        int64_t dx = v2.x - v1.x;
        int64_t dy = v2.y - v1.y;
        auto divisor = std::gcd(dx, dy);
        dx /= divisor;
        dy /= divisor;

        if (dx < 0 || (dx == 0 && dy < 0))
        {
            dx = -dx;
            dy = -dy;
        }

        auto offset = dy * v1.x - dx * v1.y;
        auto inserted = lineIndex.emplace(std::make_tuple(dx, dy, offset), static_cast<int>(_lines.size()));

        if (inserted.second)
        {
            auto len = std::hypot(static_cast<double>(dx), static_cast<double>(dy));
            _lines.push_back({ dy / len, -dx / len, offset / len });
        }

        segments.push_back({ a, b, inserted.first->second });
    }

    auto border = static_cast<int>(_lines.size());
    _lines.push_back({ 0, 1, mins.y - Margin });
    _lines.push_back({ 1, 0, maxs.x + Margin });
    _lines.push_back({ 0, 1, maxs.y + Margin });
    _lines.push_back({ 1, 0, mins.x - Margin });

    split({
        { { mins.x - Margin, mins.y - Margin }, border, -1 },
        { { maxs.x + Margin, mins.y - Margin }, border + 1, 1 },
        { { maxs.x + Margin, maxs.y + Margin }, border + 2, 1 },
        { { mins.x - Margin, maxs.y + Margin }, border + 3, -1 },
    }, segments);
}

double SectorPartition::distance(int line, const Point& point) const
{
    const auto& cut = _lines[line];
    auto dist = cut.nx * point.x + cut.ny * point.y - cut.dist;
    return std::abs(dist) < OnLineEpsilon ? 0 : dist;
}

std::size_t SectorPartition::chooseSplitter(const std::vector<Segment>& segments) const
{
    // The best line cuts few others and leaves about the same number on both sides. Looking at
    // some candidates is enough, large maps would take long otherwise.
    constexpr std::size_t MaxCandidates = 48;
    auto step = std::max<std::size_t>(1, segments.size() / MaxCandidates);

    std::size_t best = 0;
    auto bestScore = std::numeric_limits<double>::max();
    std::set<int> tested;

    for (std::size_t c = 0; c < segments.size(); c += step)
    {
        auto line = segments[c].line;
        if (!tested.insert(line).second) continue;

        int front = 0, back = 0, cuts = 0;

        for (const auto& segment : segments)
        {
            auto da = distance(line, segment.a);
            auto db = distance(line, segment.b);

            if (da > 0 || db > 0) ++front;
            if (da < 0 || db < 0) ++back;
            if (da * db < 0) ++cuts;
        }

        auto score = cuts * 8.0 + std::abs(front - back);

        // Diagonal cuts through the whole map make shapes that are hard to edit
        if (_lines[line].nx != 0 && _lines[line].ny != 0) score += 4;

        if (score < bestScore)
        {
            bestScore = score;
            best = c;
        }
    }

    return best;
}

void SectorPartition::split(const std::vector<PieceEdge>& polygon, std::vector<Segment>& segments)
{
    if (polygon.size() < 3) return;

    if (segments.empty())
    {
        Piece piece;
        piece.edges = polygon;
        piece.sector = findSector(centroid(polygon));
        _pieces.push_back(piece);
        return;
    }

    auto line = segments[chooseSplitter(segments)].line;

    std::vector<double> distances;
    for (const auto& edge : polygon)
    {
        distances.push_back(distance(line, edge.start));
    }

    bool hasFront = std::any_of(distances.begin(), distances.end(), [](double d) { return d > 0; });
    bool hasBack = std::any_of(distances.begin(), distances.end(), [](double d) { return d < 0; });

    std::vector<Segment> front, back;

    for (const auto& segment : segments)
    {
        auto da = distance(line, segment.a);
        auto db = distance(line, segment.b);

        if (segment.line == line || (da == 0 && db == 0)) continue; // this one is dealt with

        if (da >= 0 && db >= 0)
        {
            front.push_back(segment);
        }
        else if (da <= 0 && db <= 0)
        {
            back.push_back(segment);
        }
        else
        {
            auto middle = intersect(segment.a, segment.b, da, db);
            (da > 0 ? front : back).push_back({ segment.a, middle, segment.line });
            (da > 0 ? back : front).push_back({ middle, segment.b, segment.line });
        }
    }

    segments.clear();
    segments.shrink_to_fit(); // the recursion can be deep

    if (hasFront && hasBack)
    {
        split(clip(polygon, distances, 1, line), front);
        split(clip(polygon, distances, -1, line), back);
    }
    else
    {
        // The line only touches the border of this polygon. Rounding may have left some segments on the
        // outside, they cannot cut anything here.
        split(polygon, hasFront ? front : back);
    }
}

int SectorPartition::findSector(const Point& point) const
{
    // The nearest line in any direction tells which sector we're in. Several directions vote, since the
    // sidedefs of some maps are wrong on purpose (for special effects) or by accident.
    static const Point Directions[] = {
        { 0.9238, 0.3829 }, { -0.4067, 0.9135 }, { -0.8829, -0.4695 }, { 0.3420, -0.9397 },
        { 0.6018, 0.7986 }, { -0.7547, 0.6561 }, { -0.5736, -0.8192 }, { 0.8090, -0.5878 }, { 0.9945, -0.1045 }
    };

    std::map<int, int> votes;

    for (const auto& dir : Directions)
    {
        auto nearest = std::numeric_limits<double>::max();
        int sector = -1;

        for (const auto& line : _map.lines)
        {
            if (line.sector[0] == line.sector[1]) continue;

            const auto& a = _map.vertices[line.v1];
            const auto& b = _map.vertices[line.v2];

            double ex = b.x - a.x, ey = b.y - a.y;
            auto det = dir.x * ey - dir.y * ex;
            if (std::abs(det) < 1e-9) continue;

            double ax = a.x - point.x, ay = a.y - point.y;
            auto t = (ax * ey - ay * ex) / det;     // distance along the ray
            auto u = (ax * dir.y - ay * dir.x) / det; // position on the line

            if (t <= 0 || u < 0 || u > 1 || t >= nearest) continue;

            nearest = t;

            // The front side is on the right hand of v1->v2
            auto left = ex * (point.y - a.y) - ey * (point.x - a.x);
            sector = line.sector[left > 0 ? 1 : 0];
        }

        ++votes[sector];
    }

    return std::max_element(votes.begin(), votes.end(), [](const auto& a, const auto& b)
    {
        return a.second < b.second;
    })->first;
}

void SectorPartition::mergePieces(std::vector<Piece>& pieces, std::vector<int>& groups)
{
    // Tries to join a and b, which share edge i of a and edge j of b (in opposite directions)
    auto join = [](const Piece& a, std::size_t i, const Piece& b, std::size_t j, Piece& result)
    {
        auto na = a.edges.size();
        auto nb = b.edges.size();

        result.edges.clear();
        for (std::size_t k = 1; k < na; ++k) result.edges.push_back(a.edges[(i + k) % na]);
        for (std::size_t k = 1; k < nb; ++k) result.edges.push_back(b.edges[(j + k) % nb]);

        // The corners where both meet are the only ones that can turn the wrong way: the start of b's
        // first edge and the start of a's first edge
        std::vector<std::size_t> redundant;

        for (auto corner : { std::size_t(0), na - 1 })
        {
            auto count = result.edges.size();
            const auto& previous = result.edges[(corner + count - 1) % count];
            const auto& edge = result.edges[corner];
            const auto& next = result.edges[(corner + 1) % count];

            if (previous.line == edge.line && previous.side == edge.side)
            {
                redundant.push_back(corner); // both edges are on the same line, they become one
            }
            else if (cross(previous.start, edge.start, next.start) <=
                OnLineEpsilon * length(previous.start, edge.start) + 1e-9)
            {
                return false; // concave, or a corner too flat for a reliable brush
            }
        }

        for (auto it = redundant.rbegin(); it != redundant.rend(); ++it)
        {
            result.edges.erase(result.edges.begin() + *it);
        }

        result.sector = a.sector;
        return result.edges.size() >= 3;
    };

    bool changed = true;

    while (changed)
    {
        changed = false;

        // Edges by cut line, only those can be shared
        std::map<int, std::vector<std::pair<std::size_t, std::size_t>>> edgesByLine;

        for (std::size_t p = 0; p < pieces.size(); ++p)
        {
            for (std::size_t e = 0; e < pieces[p].edges.size(); ++e)
            {
                edgesByLine[pieces[p].edges[e].line].emplace_back(p, e);
            }
        }

        // Longest shared edges first, that gives the most compact shapes
        struct Candidate { double size; std::size_t a, i, b, j; };
        std::vector<Candidate> candidates;

        for (const auto& pair : edgesByLine)
        {
            const auto& list = pair.second;

            for (std::size_t m = 0; m < list.size(); ++m)
            {
                const auto& a = pieces[list[m].first];
                const auto& edgeA = a.edges[list[m].second];
                const auto& endA = a.edges[(list[m].second + 1) % a.edges.size()].start;

                for (std::size_t n = m + 1; n < list.size(); ++n)
                {
                    if (groups[list[m].first] != groups[list[n].first]) continue;

                    const auto& b = pieces[list[n].first];
                    const auto& edgeB = b.edges[list[n].second];
                    const auto& endB = b.edges[(list[n].second + 1) % b.edges.size()].start;

                    if (edgeA.side != edgeB.side && samePoint(edgeA.start, endB) && samePoint(endA, edgeB.start))
                    {
                        candidates.push_back({ length(edgeA.start, endA),
                            list[m].first, list[m].second, list[n].first, list[n].second });
                    }
                }
            }
        }

        std::stable_sort(candidates.begin(), candidates.end(), [](const Candidate& a, const Candidate& b)
        {
            return a.size > b.size;
        });

        std::vector<bool> used(pieces.size(), false);

        for (const auto& candidate : candidates)
        {
            if (used[candidate.a] || used[candidate.b]) continue;

            Piece joined;
            if (!join(pieces[candidate.a], candidate.i, pieces[candidate.b], candidate.j, joined)) continue;

            pieces[candidate.a] = joined;
            pieces[candidate.b].edges.clear();
            used[candidate.a] = used[candidate.b] = true; // the edge numbers are no longer valid
            changed = true;
        }

        std::size_t kept = 0;
        for (std::size_t p = 0; p < pieces.size(); ++p)
        {
            if (pieces[p].edges.empty()) continue;
            if (kept != p)
            {
                pieces[kept] = std::move(pieces[p]);
                groups[kept] = groups[p];
            }
            ++kept;
        }
        pieces.resize(kept);
        groups.resize(kept);
    }
}

} // namespace

} // namespace
// End of Code Modification - Doom WAD Import
