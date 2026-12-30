// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "Cutscene.h"

#include "imap.h"
#include "irender.h"
#include "math/AABB.h"
#include "render/RenderableGeometry.h"

#include <functional>
#include <optional>

namespace cutscene
{

// Lines of one colour in the 3D view and the 2D views
class Lines : public render::RenderableGeometry
{
public:
    explicit Lines(const Vector3& colour) : _colour(colour) {}

    void begin() { _vertices.clear(); _indices.clear(); }
    void add(const Vector3& from, const Vector3& to);
    void end(const RenderSystemPtr& renderSystem);

protected:
    void updateGeometry() override;

private:
    Vector3 _colour;
    std::vector<render::RenderVertex> _vertices;
    std::vector<unsigned int> _indices;
};

// Draws the way of the camera, the ways of the actors and the start box
class PathLines
{
public:
    void show(const Cutscene& scene, const WatchPoints& watch, const Selection& selection, bool withCamera,
        const std::optional<AABB>& startBox);
    void clear();

private:
    Lines _camera { Vector3(1, 0.8, 0.2) };
    Lines _actors { Vector3(0.3, 0.8, 1) };
    Lines _picked { Vector3(1, 1, 1) };
    Lines _startBox { Vector3(0.4, 1, 0.4) };
};

}
