// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "ActorHead.h"

#include "iarchive.h"
#include "ieclass.h"
#include "ifilesystem.h"
#include "imd5model.h"
#include "imodel.h"
#include "imodelcache.h"
#include "modelskin.h"
#include "scenelib.h"

#include <algorithm>
#include <cmath>
#include <istream>
#include <optional>

namespace cutscene
{

namespace
{

using Pose = md5::IMD5Anim::Key;

// A pose that is given relative to another one
Pose compose(const Pose& parent, const Pose& child)
{
    return { parent.orientation.transformPoint(child.origin) + parent.origin, parent.orientation.getMultipliedBy(child.orientation) };
}

Pose inverse(const Pose& pose)
{
    const auto orientation = pose.orientation.getInverse();
    return { -orientation.transformPoint(pose.origin), orientation };
}

// The files leave out the fourth number of a rotation
Quaternion rotation(const Vector3& xyz)
{
    return Quaternion(xyz, -std::sqrt(std::max(0.0, 1 - xyz.getLengthSquared())));
}

// Relative to the parent
Pose localPose(const md5::IMD5Anim& anim, const md5::Joint& joint, double time)
{
    auto pose = anim.getBaseFrameKey(joint.id);
    if (anim.getNumFrames() == 0) return pose;

    const double frame = std::fmod(std::max(0.0, time) * anim.getFrameRate() / 1000, static_cast<double>(anim.getNumFrames()));
    const auto first = static_cast<std::size_t>(frame);
    const auto next = std::min(first + 1, anim.getNumFrames() - 1);

    double values[2][6];
    for (int i = 0; i < 2; ++i)
    {
        const auto& keys = anim.getFrameKeys(i == 0 ? first : next);
        auto key = joint.firstKey;

        for (int c = 0; c < 6; ++c)
        {
            values[i][c] = joint.animComponents & (std::size_t(1) << c) ? keys.at(key++) :
                c < 3 ? pose.origin[c] : pose.orientation[c - 3];
        }
    }

    const double part = frame - first;
    pose.origin = Vector3(values[0]) * (1 - part) + Vector3(values[1]) * part;

    if (joint.animComponents & (md5::Joint::YAW | md5::Joint::PITCH | md5::Joint::ROLL))
    {
        const auto a = rotation(Vector3(values[0] + 3));
        auto b = rotation(Vector3(values[1] + 3));
        if (a.dot(b) < 0) b = Quaternion(b * -1.0);
        pose.orientation = Quaternion(a * (1 - part) + b * part).getNormalised();
    }
    return pose;
}

std::optional<Pose> jointPose(const md5::IMD5Anim& anim, const std::string& name, double time)
{
    for (std::size_t i = 0; i < anim.getNumJoints(); ++i)
    {
        if (anim.getJoint(i).name != name) continue;

        auto pose = localPose(anim, anim.getJoint(i), time);
        for (int parent = anim.getJoint(i).parentId; parent >= 0; parent = anim.getJoint(parent).parentId)
        {
            pose = compose(localPose(anim, anim.getJoint(parent), time), pose);
        }
        return pose;
    }
    return {};
}

// The pose that a model has without an animation: lines like  "Shoulders" 12 ( 0 0 60 ) ( 0.5 0.5 0.5 )
std::optional<Pose> jointOfMesh(const std::string& path, const std::string& name)
{
    auto file = GlobalFileSystem().openTextFile(path);
    if (!file) return {};

    std::istream stream(&file->getInputStream());
    std::string word;
    while (stream >> word)
    {
        if (word != "\"" + name + "\"") continue;

        int parent;
        std::string bracket;
        Vector3 origin, xyz;
        stream >> parent >> bracket >> origin.x() >> origin.y() >> origin.z() >> bracket >> bracket >> xyz.x() >> xyz.y() >> xyz.z();
        if (!stream) return {};
        return Pose{ origin, rotation(xyz) };
    }
    return {};
}

// A model node has no place of its own, it is where its entity is. So it gets an animation of one frame,
// in which the first joints are already moved to the place.
class PlacedPose : public md5::IMD5Anim
{
public:
    PlacedPose(const md5::IMD5Anim& pose, double time, const Pose& place)
    {
        for (std::size_t i = 0; i < pose.getNumJoints(); ++i)
        {
            auto joint = pose.getJoint(i);
            const auto local = localPose(pose, joint, time);
            _keys.push_back(joint.parentId < 0 ? compose(place, local) : local);

            joint.animComponents = 0;
            joint.firstKey = 0;
            _joints.push_back(joint);
        }
    }

    std::size_t getNumJoints() const override { return _joints.size(); }
    const md5::Joint& getJoint(std::size_t index) const override { return _joints.at(index); }
    const Key& getBaseFrameKey(std::size_t joint) const override { return _keys.at(joint); }
    int getFrameRate() const override { return 24; }
    std::size_t getNumFrames() const override { return 1; }
    const FrameKeys& getFrameKeys(std::size_t) const override { return _none; }

private:
    std::vector<md5::Joint> _joints;
    std::vector<Key> _keys;
    FrameKeys _none;
};

std::string keysOf(Entity& entity)
{
    return entity.getKeyValue("model") + "|" + entity.getKeyValue("def_head") + "|" + entity.getKeyValue("head_joint");
}

} // namespace

md5::IMD5AnimPtr placedPose(const md5::IMD5Anim& anim, double time, const Vector3& offset)
{
    return std::make_shared<PlacedPose>(anim, time, Pose{ offset, Quaternion::Identity() });
}

std::unique_ptr<ActorHead> ActorHead::create(const EntityNodePtr& body)
{
    auto& entity = body->getEntity();
    if (entity.getKeyValue("def_head").empty()) return {};

    auto headDef = GlobalEntityClassManager().findModel(entity.getKeyValue("def_head"));
    auto bodyDef = GlobalEntityClassManager().findModel(entity.getKeyValue("model"));
    if (!headDef || !bodyDef) return {};

    auto idle = headDef->getAnim("idle");
    if (idle.empty() && !headDef->getAnims().empty()) idle = headDef->getAnims().begin()->second;

    auto result = std::make_unique<ActorHead>();
    result->_joint = entity.getKeyValue("head_joint");
    result->_idle = idle.empty() ? md5::IMD5AnimPtr() : GlobalAnimationCache().getAnim(idle);

    const auto neck = jointOfMesh(bodyDef->getMesh(), result->_joint);
    if (!neck || !result->_idle) return {};

    // The game puts the head at the joint, upright, while the body has no animation yet
    result->_seat = compose(inverse(*neck), { neck->origin, Quaternion::Identity() });

    result->_node = GlobalModelCache().getModelNode(headDef->getMesh());
    if (!result->_node) return {};

    result->_body = body;
    result->_keys = keysOf(entity);

    body->addChildNode(result->_node);
    result->_node->assignToLayers(body->getLayers());
    scene::assignVisibilityFlagsFromNode(*result->_node, *body);

    if (auto skinned = std::dynamic_pointer_cast<SkinnedModel>(result->_node); skinned && !headDef->getSkin().empty())
    {
        skinned->setDefaultSkin(headDef->getSkin());
        skinned->skinChanged("");
    }
    return result;
}

ActorHead::~ActorHead()
{
    auto body = _body.lock();
    if (body && _node && _node->getParent() == body) body->removeChildNode(_node);
}

bool ActorHead::isPartOf(const EntityNodePtr& body) const
{
    // Undo puts the former children back, which may not have included the head
    return _body.lock() == body && _node->getParent() == body && _keys == keysOf(body->getEntity());
}

void ActorHead::update(const md5::IMD5Anim& bodyAnim, double time)
{
    auto model = Node_getModel(_node);
    auto* mesh = model ? dynamic_cast<md5::IMD5Model*>(&model->getIModel()) : nullptr;
    const auto joint = jointPose(bodyAnim, _joint, time);
    if (!mesh || !joint) return;

    mesh->setAnim(std::make_shared<PlacedPose>(*_idle, time, compose(*joint, _seat)));
    mesh->updateAnim(0);
}

} // namespace cutscene
