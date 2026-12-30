// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "imd5anim.h"
#include "scene/EntityNode.h"

#include <memory>
#include <string>

namespace cutscene
{

/// An animation of one frame: how anim stands at a time in milliseconds, moved by offset
md5::IMD5AnimPtr placedPose(const md5::IMD5Anim& anim, double time, const Vector3& offset);

/**
 * Shows the head of an actor. The people of the game have it in a model of its own, which the keys "def_head"
 * and "head_joint" of the actor name. The game binds it to that joint when the level starts, see
 * idAnimated::SetupHead in the engine. The head only exists while the cutscene editor is open.
 */
class ActorHead
{
public:
    /// Null if this actor needs none, or its files are missing
    static std::unique_ptr<ActorHead> create(const EntityNodePtr& body);
    ~ActorHead();

    /// Moves the head to where the joint is in this animation of the body
    void update(const md5::IMD5Anim& bodyAnim, double time);

    bool isPartOf(const EntityNodePtr& body) const;

private:
    std::weak_ptr<EntityNode> _body;
    std::string _keys;
    scene::INodePtr _node;
    std::string _joint;
    md5::IMD5Anim::Key _seat;   // the head as seen from the joint
    md5::IMD5AnimPtr _idle;
};

} // namespace cutscene
