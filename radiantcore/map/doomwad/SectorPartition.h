#pragma once

// Code Modification - Doom WAD Import: this whole file is new.
// Cuts the floor plan of a Doom map into convex pieces, the shape idTech4 brushes need to have.

#include <vector>
#include "WadFile.h"

namespace map
{

namespace wad
{

struct Point
{
    double x = 0;
    double y = 0;
};

// Line equation normal * p = dist, in Doom units. Pieces refer to these by index: neighbours are cut by the
// very same line, so their brushes get identical planes and no gap can open between them (dmap would leak).
struct CutLine
{
    double nx = 0;
    double ny = 0;
    double dist = 0;
};

struct PieceEdge
{
    Point start;  // the edge runs counter-clockwise to the start of the next one
    int line = 0; // index of the cut line
    int side = 1; // the outward normal is the normal of the line multiplied by this (1 or -1)
};

struct Piece
{
    std::vector<PieceEdge> edges;
    int sector = -1; // -1 = solid
};

// The part of a convex polygon where side * (distance to the line) >= 0. The distances are the ones of the
// polygon's corners.
std::vector<PieceEdge> clipPolygon(const std::vector<PieceEdge>& polygon, const std::vector<double>& distances, int side, int line);

class SectorPartition
{
private:
    struct Segment
    {
        Point a;
        Point b;
        int line;
    };

    const MapData& _map;
    std::vector<CutLine> _lines;
    std::vector<Piece> _pieces;

public:
    // Size of the solid border around the map
    static constexpr double Margin = 64;

    SectorPartition(const MapData& map);

    const std::vector<CutLine>& getLines() const { return _lines; }

    // All pieces together fill the bounds of the map (plus margin) completely
    const std::vector<Piece>& getPieces() const { return _pieces; }

    // The sector at this position, -1 if it is outside the map
    int findSector(const Point& point) const;

    // Joins neighbours with the same group number as long as the result is convex. The groups array has one
    // number per piece and shrinks along with the pieces.
    static void mergePieces(std::vector<Piece>& pieces, std::vector<int>& groups);

private:
    void split(const std::vector<PieceEdge>& polygon, std::vector<Segment>& segments);
    std::size_t chooseSplitter(const std::vector<Segment>& segments) const;
    double distance(int line, const Point& point) const;
};

} // namespace

} // namespace
// End of Code Modification - Doom WAD Import
