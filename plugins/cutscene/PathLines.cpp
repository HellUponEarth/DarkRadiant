// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "PathLines.h"

#include "math/FloatTools.h"

#include <cmath>

namespace cutscene
{

namespace
{

constexpr int Pieces = 24;      // straight lines per curve

template<class Points>
void addWay(Lines& lines, const Points& points, const std::function<Curve(std::size_t)>& curveAfter)
{
    for (std::size_t i = 0; i + 1 < points.size(); ++i)
    {
        if (points[i + 1].move == Way::Cut) continue;

        const auto curve = curveAfter(i);
        if ((curve.to - curve.from).getLength() < 0.01) continue;

        for (int n = 0; n < Pieces; ++n) lines.add(curve.at(n / double(Pieces)), curve.at((n + 1) / double(Pieces)));
    }
}

// Forward, left and up of the game's angles
void axes(const Vector3& angles, Vector3& forward, Vector3& left, Vector3& up)
{
    const double pitch = degrees_to_radians(angles[0]);
    const double yaw = degrees_to_radians(angles[1]);

    forward = Vector3(std::cos(pitch) * std::cos(yaw), std::cos(pitch) * std::sin(yaw), -std::sin(pitch));
    left = Vector3(-std::sin(yaw), std::cos(yaw), 0);
    up = forward.cross(left);
}

// A camera as a small pyramid that opens the way it looks
void addCamera(Lines& lines, const View& view)
{
    constexpr double Length = 20;

    Vector3 forward, left, up;
    axes(view.angles, forward, left, up);

    const double width = Length * std::tan(degrees_to_radians(view.fov) / 2);
    const auto middle = view.position + forward * Length;
    const Vector3 corners[]
    {
        middle + left * width + up * (width * 0.75), middle - left * width + up * (width * 0.75),
        middle - left * width - up * (width * 0.75), middle + left * width - up * (width * 0.75)
    };

    for (int i = 0; i < 4; ++i)
    {
        lines.add(view.position, corners[i]);
        lines.add(corners[i], corners[(i + 1) % 4]);
    }
}

// Where an actor stands: a cross on the floor and an arrow to where it looks
void addPlace(Lines& lines, const Pose& pose)
{
    constexpr double Size = 8;

    Vector3 forward, left, up;
    axes(Vector3(0, pose.yaw, 0), forward, left, up);

    const auto at = pose.position + Vector3(0, 0, 1);
    const auto tip = at + forward * Size * 2.5;

    lines.add(at - left * Size, at + left * Size);
    lines.add(at - forward * Size, tip);
    lines.add(tip, tip - forward * Size + left * Size / 2);
    lines.add(tip, tip - forward * Size - left * Size / 2);
}

}

void Lines::add(const Vector3& from, const Vector3& to)
{
    for (const auto& point : { from, to })
    {
        _indices.push_back(static_cast<unsigned int>(_vertices.size()));
        _vertices.push_back(render::RenderVertex(point, { 0, 0, 0 }, { 0, 0 }, Vector4(_colour, 1)));
    }
}

void Lines::end(const RenderSystemPtr& renderSystem)
{
    if (_vertices.empty() || !renderSystem) clear();
    else update(renderSystem->capture(ColourShaderType::CameraAndOrthoview, Vector4(_colour, 1)));
}

void Lines::updateGeometry()
{
    updateGeometryWithData(render::GeometryType::Lines, _vertices, _indices);
}

void PathLines::show(const Cutscene& scene, const WatchPoints& watch, const Selection& selection, bool withCamera,
    const std::optional<AABB>& startBox)
{
    auto renderSystem = GlobalMapModule().getRoot() ? GlobalMapModule().getRoot()->getRenderSystem() : RenderSystemPtr();

    for (auto* lines : { &_camera, &_actors, &_picked, &_startBox }) lines->begin();

    if (withCamera)
    {
        addWay(_camera, scene.camera, [&](std::size_t i) { return curveAfter(scene.camera, i); });

        for (std::size_t i = 0; i < scene.camera.size(); ++i)
        {
            const bool picked = selection.kind == Selection::Kind::Camera && selection.index == static_cast<int>(i);
            addCamera(picked ? _picked : _camera, scene.viewAt(scene.camera[i].time, watch));
        }
    }

    for (std::size_t n = 0; n < scene.actors.size(); ++n)
    {
        const auto& actor = scene.actors[n];
        addWay(_actors, actor.points, [&](std::size_t i) { return curveAfter(actor, i); });

        for (std::size_t i = 0; i < actor.points.size(); ++i)
        {
            const bool picked = selection.kind == Selection::Kind::Point && selection.actor == static_cast<int>(n) &&
                selection.index == static_cast<int>(i);
            addPlace(picked ? _picked : _actors, poseAt(actor, actor.points[i].time));
        }
    }

    if (startBox)
    {
        Vector3 corners[8];
        startBox->getCorners(corners);

        // Two corners are joined by an edge if they differ along one axis only
        for (int a = 0; a < 8; ++a)
        {
            for (int b = a + 1; b < 8; ++b)
            {
                int different = 0;
                for (int axis = 0; axis < 3; ++axis) different += std::abs(corners[a][axis] - corners[b][axis]) > 0.01;
                if (different == 1) _startBox.add(corners[a], corners[b]);
            }
        }
    }

    for (auto* lines : { &_camera, &_actors, &_picked, &_startBox }) lines->end(renderSystem);
}

void PathLines::clear()
{
    for (auto* lines : { &_camera, &_actors, &_picked, &_startBox }) lines->clear();
}

}
