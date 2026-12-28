// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "math/Matrix4.h"
#include "math/Vector3.h"

#include <string>
#include <vector>

namespace claude
{

// Draws the open map from any place into memory, without moving the user's own camera.
// Remembers the depth of the last picture, to tell where in the map a pixel is.
class CameraPicture
{
public:
    enum class Mode { Lit, Textured };

    // angles: pitch (up is positive), yaw, roll in degrees, as DarkRadiant's camera has them.
    // Returns the picture as PNG. Throws std::runtime_error if it cannot be drawn.
    std::string take(const Vector3& origin, const Vector3& angles, int width, int height, Mode mode);

    int width() const { return _width; }
    int height() const { return _height; }

    // The point in the map behind a pixel of the last picture (0, 0 is top left).
    // False if the pixel is outside or shows nothing.
    bool locate(int x, int y, Vector3& position) const;

    // The pixel of a point in the map. False if the point is not in the last picture.
    // hidden is set when something stands in front of it.
    bool project(const Vector3& position, int& x, int& y, bool& hidden) const;

private:
    void draw(const Vector3& origin, const Vector3& angles, Mode mode);

    int _width = 0;
    int _height = 0;
    Vector3 _origin;
    Matrix4 _viewProjection = Matrix4::getIdentity();
    std::vector<float> _depth; // bottom row first, as OpenGL has it
};

}
