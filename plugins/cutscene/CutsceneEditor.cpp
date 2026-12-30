// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "CutsceneEditor.h"
#include "GameFiles.h"

#include "icameraview.h"
#include "icommandsystem.h"
#include "ieclass.h"
#include "ientity.h"
#include "ifilesystem.h"
#include "iarchive.h"
#include "iscenegraph.h"
#include "iselection.h"
#include "isound.h"
#include "itextstream.h"
#include "iundo.h"
#include "ui/ianimationchooser.h"
#include "ui/idialogmanager.h"
#include "ui/imainframe.h"
#include "ui/iresourcechooser.h"

#include "entitylib.h"
#include "i18n.h"
#include "math/FloatTools.h"
#include "os/fs.h"
#include "os/path.h"
#include "scenelib.h"
#include "string/convert.h"

#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <fstream>
#include <sstream>
#include <tuple>

namespace cutscene
{

namespace
{

// The game knows func_cameraview, but none of id's definitions is for a camera with an animation in general.
// A spawnclass in the map wins over the one of the definition.
constexpr const char* const CameraClass = "func_cameraview";
constexpr const char* const CameraSpawnClass = "idCameraAnim";
constexpr const char* const CameraAnim = "cutscene";
constexpr const char* const ActorClass = "func_animate";

// A trigger that has no brush, so that the geometry of the level stays as it was compiled
constexpr const char* const StartBoxClass = "trigger_relay";

// Sets off the start box when the level begins. The game can start a cutscene without a change to the level's own script.
constexpr const char* const TimerClass = "trigger_timer";

constexpr double EyeHeight = 68;        // of the player
constexpr double WatchHeight = 60;      // of an actor that the camera looks at
constexpr double StartBoxHeight = 96;
constexpr double StartBoxWidth = 128;

// Two points closer than this are the same one, changed
constexpr Time SamePoint = 25;

constexpr int IdleInterval = 100;
constexpr int PlayInterval = 15;

using Entities = std::vector<EntityNodePtr>;

Entities findEntities(const std::function<bool(Entity&)>& wanted)
{
    Entities found;
    auto root = GlobalMapModule().getRoot();
    if (!root) return found;

    root->foreachNode([&](const scene::INodePtr& node)
    {
        auto entity = std::dynamic_pointer_cast<EntityNode>(node);
        if (entity && wanted(entity->getEntity())) found.push_back(entity);
        return true;
    });
    return found;
}

EntityNodePtr findEntity(const std::string& name)
{
    if (name.empty()) return {};
    auto found = findEntities([&](Entity& entity) { return entity.getKeyValue("name") == name; });
    return found.empty() ? EntityNodePtr() : found.front();
}

// The body of id's people has no head, the definition of each character names the one that belongs to it
void setHead(Entity& actor, const std::string& model)
{
    bool found = false;
    GlobalEntityClassManager().forEachEntityClass([&](const scene::EntityClass::Ptr& eclass)
    {
        if (found || eclass->getAttributeValue("model") != model || eclass->getAttributeValue("def_head").empty()) return;

        found = true;
        for (const auto* key : { "def_head", "head_joint", "skin" })
        {
            if (const auto value = eclass->getAttributeValue(key); !value.empty()) actor.setKeyValue(key, value);
        }
    });
}

Entities findCameras()
{
    return findEntities([](Entity& entity) { return !entity.getKeyValue(LengthKey).empty(); });
}

Keys keysOf(Entity& entity)
{
    Keys keys;
    for (const auto& [key, value] : entity.getKeyValuePairs(KeyPrefix)) keys[key] = value;
    return keys;
}

// Only what differs, so that nothing is put into the undo steps in vain. An empty value removes the key.
void setKey(Entity& entity, const std::string& key, const std::string& value)
{
    if (entity.getKeyValue(key) != value) entity.setKeyValue(key, value);
}

std::string freeName(std::string base)
{
    for (auto& c : base) if (!std::isalnum(static_cast<unsigned char>(c))) c = '_';

    for (int i = 1; ; ++i)
    {
        auto name = base + "_" + std::to_string(i);
        if (!findEntity(name)) return name;
    }
}

EntityNodePtr createEntity(const std::string& className, const std::string& name, const Vector3& origin)
{
    auto node = GlobalEntityModule().createEntity(GlobalEntityClassManager().findOrInsert(className, false));
    scene::addNodeToContainer(node, GlobalMapModule().getRoot());

    node->getEntity().setKeyValue("name", name);
    node->getEntity().setKeyValue("origin", numbers(origin));
    return node;
}

Vector3 originOf(Entity& entity) { return string::convert<Vector3>(entity.getKeyValue("origin")); }
double angleOf(Entity& entity) { return string::convert<double>(entity.getKeyValue("angle"), 0); }

// On the floor below eye
EntityNodePtr createOnFloor(const std::string& className, const std::string& name, const Vector3& eye)
{
    auto node = createEntity(className, name, eye);
    auto& entity = node->getEntity();

    GlobalSelectionSystem().setSelectedAll(false);
    Node_setSelected(node, true);
    GlobalCommandSystem().executeCommand("FloorSelection");
    Node_setSelected(node, false);

    auto place = originOf(entity);
    if (place.z() >= eye.z()) place.z() = eye.z() - EyeHeight; // there is no floor
    entity.setKeyValue("origin", numbers(Vector3(std::round(place.x()), std::round(place.y()), std::round(place.z() * 8) / 8)));
    return node;
}

EntityNodePtr startTimer(const std::string& startBox)
{
    if (startBox.empty()) return {};

    auto timers = findEntities([&](Entity& entity)
    {
        return entity.getKeyValue("classname") == TimerClass && entity.getKeyValue("target0") == startBox;
    });
    return timers.empty() ? EntityNodePtr() : timers.front();
}

camera::ICameraView* cameraView()
{
    try
    {
        return &GlobalCameraManager().getActiveView();
    }
    catch (const std::runtime_error&)
    {
        return nullptr; // there is no 3D view
    }
}

// The editor has a positive pitch for looking up, the game for looking down
Vector3 flipPitch(const Vector3& angles) { return Vector3(-angles[0], angles[1], angles[2]); }

// The game's field of view is that of a 4:3 screen, a wider one sees more at the sides
double fieldOfViewFor(double fov, const camera::ICameraView& view)
{
    const double aspect = view.getDeviceHeight() > 0 ? view.getDeviceWidth() / double(view.getDeviceHeight()) : 4.0 / 3;
    return 2 * radians_to_degrees(std::atan(std::tan(degrees_to_radians(fov) / 2) * 0.75 * aspect));
}

md5::IMD5AnimPtr findAnim(const std::string& path)
{
    return path.empty() ? md5::IMD5AnimPtr() : GlobalAnimationCache().getAnim(path);
}

std::string animPath(Entity& entity, const std::string& anim)
{
    auto model = GlobalEntityClassManager().findModel(entity.getKeyValue("model"));
    return model ? model->getAnim(anim) : std::string();
}

// As idMD5Anim has it: the last frame is there for a moment, not for the time of a frame
Time lengthOf(const md5::IMD5Anim& anim)
{
    const auto frames = static_cast<int>(anim.getNumFrames());
    const int rate = std::max(1, anim.getFrameRate());
    return std::max(1, ((frames - 1) * 1000 + rate - 1) / rate);
}

// Where the first joint is, which moves the whole figure in animations that walk
Vector3 rootAt(const md5::IMD5Anim& anim, double time)
{
    const auto& joint = anim.getJoint(0);
    auto place = anim.getBaseFrameKey(0).origin;

    const double frame = std::clamp(time * anim.getFrameRate() / 1000, 0.0, anim.getNumFrames() - 1.0);
    const auto first = static_cast<std::size_t>(frame);
    const auto next = std::min(first + 1, anim.getNumFrames() - 1);

    auto key = joint.firstKey;
    for (int axis = 0; axis < 3; ++axis)
    {
        if (!(joint.animComponents & (md5::Joint::X << axis))) continue;

        const double a = anim.getFrameKeys(first).at(key);
        const double b = anim.getFrameKeys(next).at(key);
        place[axis] = a + (b - a) * (frame - first);
        ++key;
    }
    return place;
}

// The last frame stays when the animation is over. Returns the full repetitions and the time within the current one.
std::pair<double, double> placeInClip(const AnimClip& clip, const md5::IMD5Anim& anim, double time)
{
    const double length = lengthOf(anim);
    const double since = time - clip.time;
    double cycles = std::floor(since / length);
    if (clip.repeats != AnimClip::UntilNext) cycles = std::min(cycles, clip.repeats - 1.0);
    return { cycles, std::min(since - cycles * length, length) };
}

// How far an animation has carried the figure away from its actor
Vector3 carried(const md5::IMD5Anim& anim, double cycles, double inside)
{
    const auto base = anim.getBaseFrameKey(0).origin;
    return (rootAt(anim, lengthOf(anim) + 1000) - base) * cycles + rootAt(anim, inside) - base;
}

Vector3 turnedBy(const Vector3& offset, double degrees)
{
    const double yaw = degrees_to_radians(degrees);
    return { offset.x() * std::cos(yaw) - offset.y() * std::sin(yaw),
        offset.x() * std::sin(yaw) + offset.y() * std::cos(yaw), offset.z() };
}

md5::IMD5Model* modelOf(EntityNode& entity)
{
    auto model = Node_getModel(entity.getModelKey().getNode());
    return model ? dynamic_cast<md5::IMD5Model*>(&model->getIModel()) : nullptr;
}

// Where the game looks for a file that is next to the map: "maps/game/level" for ".../base/maps/game/level.map"
std::string gamePath(const std::string& mapFile)
{
    const auto path = os::removeExtension(os::standardPath(mapFile));
    const auto maps = path.rfind("/maps/");
    return maps == std::string::npos ? "maps/" + os::getFilename(path) : path.substr(maps + 1);
}

bool isBesideGame(const std::string& mapFile)
{
    return os::standardPath(mapFile).rfind("/maps/") != std::string::npos;
}

std::string cameraFileFor(const std::string& mapPath, const std::string& scene)
{
    std::string name = mapPath + "_" + scene;
    std::replace(name.begin(), name.end(), ' ', '_');
    return name + ".md5camera";
}

std::string readFile(const std::string& path)
{
    std::ifstream file(path, std::ios::binary);
    std::stringstream content;
    content << file.rdbuf();
    return content.str();
}

bool writeFile(const std::string& path, const std::string& content)
{
    if (fs::exists(path) && readFile(path) == content) return true;

    std::ofstream file(path, std::ios::binary);
    file << content;
    file.close();
    return !file.fail();
}

}

CutsceneEditor::CutsceneEditor()
{
    _timer.Bind(wxEVT_TIMER, [this](wxTimerEvent&) { onTimer(); });

    _mapEvents = GlobalMapModule().signal_mapEvent().connect(sigc::mem_fun(this, &CutsceneEditor::onMapEvent));
    _undoEvents = GlobalMapModule().signal_postUndo().connect([this]() { _undone = true; });
    _redoEvents = GlobalMapModule().signal_postRedo().connect([this]() { _undone = true; });
}

CutsceneEditor::~CutsceneEditor()
{
    _timer.Stop();
    _mapEvents.disconnect();
    _undoEvents.disconnect();
    _redoEvents.disconnect();
}

void CutsceneEditor::open()
{
    if (_open) return;

    _open = true;
    _timer.Start(IdleInterval);

    if (!hasScene())
    {
        auto cameras = findCameras();
        if (!cameras.empty()) readScene(cameras.front());
    }

    // Looking through the camera begins with a click on the timeline. Opening the window leaves the view alone.
    showActors();
    showLines();
    _changed.emit();
}

void CutsceneEditor::close()
{
    if (!_open) return;

    _open = false;
    _playing = false;
    _timer.Stop();
    restoreActors();
    resetFieldOfView();
    _lines.clear();
    redraw();
}

void CutsceneEditor::onMapEvent(IMap::MapEvent event)
{
    switch (event)
    {
    case IMap::MapUnloading:
        clearScene();
        _message.clear();
        _changed.emit();
        break;

    case IMap::MapLoaded:
        if (_open)
        {
            _open = false;
            open();
        }
        break;

    case IMap::MapSaving:
        prepareForSave();
        break;

    case IMap::MapSaved:
        writeGameFiles();
        break;

    default:
        break;
    }
}

void CutsceneEditor::clearScene()
{
    _playing = false;
    if (_open) _timer.Start(IdleInterval);
    restoreActors();
    resetFieldOfView();
    _lines.clear();

    _scene = Cutscene();
    _keys.clear();
    _camera.reset();
    _selection = Selection();
    _time = 0;
}

void CutsceneEditor::readScene(const EntityNodePtr& camera)
{
    _camera = camera;
    _keys = keysOf(camera->getEntity());
    _scene = fromKeys(camera->getEntity().getKeyValue("name"), _keys);
    _time = std::min(_time, static_cast<double>(_scene.length));

    if (!_scene.has(_selection)) _selection = Selection();

    // Those that are no longer in the cutscene go back to their places
    for (auto it = _actorNodes.begin(); it != _actorNodes.end(); )
    {
        const bool stays = std::any_of(_scene.actors.begin(), _scene.actors.end(),
            [&](const Actor& actor) { return actor.entity == it->first; });

        if (stays) ++it;
        else
        {
            restoreActor(it->second);
            it = _actorNodes.erase(it);
        }
    }

    for (const auto& actor : _scene.actors) actorNode(actor.entity);
}

EntityNodePtr CutsceneEditor::actorNode(const std::string& name)
{
    auto& actor = _actorNodes[name];
    auto node = actor.node.lock();

    if (node && node->inScene() && node->getEntity().getKeyValue("name") == name) return node;

    node = findEntity(name);
    actor = ActorNode();

    if (node)
    {
        actor.node = node;
        actor.origin = node->getEntity().getKeyValue("origin");
        actor.angle = node->getEntity().getKeyValue("angle");
    }
    return node;
}

std::vector<std::string> CutsceneEditor::sceneNames() const
{
    std::vector<std::string> names;
    for (const auto& camera : findCameras()) names.push_back(camera->getEntity().getKeyValue("name"));
    std::sort(names.begin(), names.end());
    return names;
}

void CutsceneEditor::chooseScene(const std::string& name)
{
    auto camera = findEntity(name);
    if (!camera || name == _scene.name) return;

    clearScene();
    readScene(camera);
    showActors();
    showLines();
    redraw();
    _changed.emit();
}

void CutsceneEditor::createScene()
{
    auto* view = cameraView();
    if (!view || !GlobalMapModule().getRoot()) return;

    clearScene();
    UndoableCommand command("createCutscene");

    Cutscene scene;
    scene.name = freeName("cutscene");

    // Begins with what the user sees right now
    CameraPoint first;
    first.position = view->getCameraOrigin();
    first.angles = flipPitch(view->getCameraAngles());
    scene.camera.push_back(first);

    auto node = createEntity(CameraClass, scene.name, first.position);
    auto& entity = node->getEntity();
    entity.setKeyValue("spawnclass", CameraSpawnClass);
    entity.setKeyValue("anim", CameraAnim);

    createStartBox(scene);
    writeKeys(entity, scene);
    syncStartBox(scene);

    readScene(node);
    showLines();
    redraw();
    _changed.emit();
}

void CutsceneEditor::deleteScene()
{
    auto camera = _camera.lock();
    if (!camera) return;

    const auto scene = _scene;
    clearScene();

    {
        UndoableCommand command("deleteCutscene");

        for (const auto& actor : scene.actors)
        {
            if (auto node = findEntity(actor.entity)) scene::removeNodeFromParent(node);
        }
        if (auto timer = startTimer(scene.startBox)) scene::removeNodeFromParent(timer);
        if (auto box = findEntity(scene.startBox)) scene::removeNodeFromParent(box);
        scene::removeNodeFromParent(camera);
    }

    auto left = findCameras();
    if (!left.empty()) readScene(left.front());

    showActors();
    showLines();
    redraw();
    _changed.emit();
}

void CutsceneEditor::change(const std::string& command, const Change& change)
{
    auto camera = _camera.lock();
    if (!camera || !camera->inScene()) return;

    // From the map and not from _scene, which may be in the middle of a drag
    const auto before = fromKeys(_scene.name, _keys);
    auto scene = before;
    auto picked = _selection;

    change(scene, picked);
    scene.sort(picked);

    {
        UndoableCommand undoable(command);
        writeKeys(camera->getEntity(), scene);
        syncActors(before, scene);
        syncStartBox(scene);
    }

    _selection = picked;
    readScene(camera);

    // What the window shows is what was picked, also at another time
    if (!_playing) showCamera();
    showActors();
    showLines();
    standForEditing();
    redraw();
    _changed.emit();
}

void CutsceneEditor::preview(const Cutscene& draft)
{
    _scene = draft;
    showActors();
    if (!_playing) showCamera();
    showLines();
    redraw();
    _changed.emit();
}

void CutsceneEditor::writeKeys(Entity& entity, const Cutscene& scene)
{
    const auto wanted = toKeys(scene);

    for (const auto& [key, value] : keysOf(entity))
    {
        if (!wanted.count(key)) entity.setKeyValue(key, "");
    }
    for (const auto& [key, value] : wanted) setKey(entity, key, value);

    setKey(entity, "ignore_enemies", scene.removeMonsters ? "" : "1");
}

// The game's func_animate has its list of animations in keys. The script starts one after the other.
void CutsceneEditor::syncActors(const Cutscene& before, const Cutscene& scene)
{
    for (const auto& actor : scene.actors)
    {
        auto node = findEntity(actor.entity);
        if (!node) continue;

        auto& entity = node->getEntity();

        // Everything else stands still while a cutscene plays
        setKey(entity, "cinematic", "1");
        setKey(entity, "hide", actor.onlyInCutscene ? "1" : "0");
        setKey(entity, "anim_in_place", actor.walks() ? "1" : "");
        setKey(entity, "blend_in", actor.walks() ? "5" : "0");

        if (actor.clips.empty()) continue;

        setKey(entity, "num_anims", std::to_string(actor.clips.size()));
        for (std::size_t i = 0; i < actor.clips.size(); ++i) setKey(entity, "anim" + std::to_string(i + 1), actor.clips[i].anim);

        // Those that were there before
        for (auto i = actor.clips.size() + 1; !entity.getKeyValue("anim" + std::to_string(i)).empty(); ++i)
        {
            entity.setKeyValue("anim" + std::to_string(i), "");
        }
    }

    // An actor belongs to its cutscene
    for (const auto& actor : before.actors)
    {
        const bool stays = std::any_of(scene.actors.begin(), scene.actors.end(),
            [&](const Actor& other) { return other.entity == actor.entity; });

        if (auto node = stays ? EntityNodePtr() : findEntity(actor.entity)) scene::removeNodeFromParent(node);
    }

    // A door that is opened by the cutscene has to move while it plays
    for (const auto& event : scene.events)
    {
        if (auto node = findEntity(event.entity)) setKey(node->getEntity(), "cinematic", "1");
    }
}

void CutsceneEditor::createStartBox(Cutscene& scene)
{
    auto* view = cameraView();
    if (!view) return;

    scene.startBox = freeName(scene.name + "_start");

    auto node = createOnFloor(StartBoxClass, scene.startBox, view->getCameraOrigin());
    auto& entity = node->getEntity();
    entity.setKeyValue("notouch", "0");
    entity.setKeyValue("mins", numbers(Vector3(-StartBoxWidth / 2, -StartBoxWidth / 2, 0)));
    entity.setKeyValue("maxs", numbers(Vector3(StartBoxWidth / 2, StartBoxWidth / 2, StartBoxHeight)));
}

void CutsceneEditor::syncStartBox(const Cutscene& scene)
{
    auto box = findEntity(scene.startBox);
    if (!box) return;

    // The box stays when the cutscene starts in another way, but nobody walks into it
    auto& entity = box->getEntity();
    setKey(entity, "call", scene.start == Start::Nothing ? "" : scriptFunction(scene.name));
    setKey(entity, "notouch", scene.start == Start::Area ? "0" : "1");
    setKey(entity, "wait", scene.once ? "-1" : "1");

    auto timer = startTimer(scene.startBox);

    if (scene.start != Start::Level)
    {
        if (timer) scene::removeNodeFromParent(timer);
    }
    else if (!timer)
    {
        timer = createEntity(TimerClass, freeName(scene.startBox + "_timer"), originOf(entity) + Vector3(0, 0, StartBoxHeight));
        timer->getEntity().setKeyValue("target0", scene.startBox);
        timer->getEntity().setKeyValue("start_on", "1");
        timer->getEntity().setKeyValue("delay", "0.05"); // the player has to be there
        timer->getEntity().setKeyValue("wait", "-1");
    }
}

void CutsceneEditor::setStart(Start start)
{
    change("setCutsceneStart", [&](Cutscene& scene, Selection&)
    {
        scene.start = start;
        if (start != Start::Nothing && !findEntity(scene.startBox)) createStartBox(scene);
    });
}

double CutsceneEditor::startBoxSize() const
{
    auto box = findEntity(_scene.startBox);
    return box ? string::convert<Vector3>(box->getEntity().getKeyValue("maxs")).x() * 2 : StartBoxWidth;
}

void CutsceneEditor::setStartBoxSize(double size)
{
    auto box = findEntity(_scene.startBox);
    if (!box) return;

    {
        UndoableCommand command("resizeCutsceneStart");
        setKey(box->getEntity(), "mins", numbers(Vector3(-size / 2, -size / 2, 0)));
        setKey(box->getEntity(), "maxs", numbers(Vector3(size / 2, size / 2, StartBoxHeight)));
    }
    showLines();
    redraw();
}

void CutsceneEditor::selectStartBox()
{
    if (auto box = findEntity(_scene.startBox))
    {
        GlobalSelectionSystem().setSelectedAll(false);
        Node_setSelected(box, true);
    }
}

std::string CutsceneEditor::selectedEntity() const
{
    const auto& selection = GlobalSelectionSystem();
    if (selection.countSelected() == 0) return {};

    auto node = std::dynamic_pointer_cast<EntityNode>(GlobalSelectionSystem().ultimateSelected());
    return node && !node->getEntity().isWorldspawn() ? node->getEntity().getKeyValue("name") : std::string();
}

void CutsceneEditor::selectActor(int index)
{
    auto node = actorNode(_scene.actors.at(index).entity);
    if (!node || (node->isSelected() && GlobalSelectionSystem().countSelected() == 1)) return;

    GlobalSelectionSystem().setSelectedAll(false);
    Node_setSelected(node, true);
    standForEditing();
}

void CutsceneEditor::select(const Selection& selection)
{
    if (!_scene.has(selection)) return;

    // The figure too, or dragging it in the views would draw a brush
    if (selection.kind == Selection::Kind::Point || selection.kind == Selection::Kind::Clip) selectActor(selection.actor);

    if (selection == _selection) return;

    _selection = selection;
    showLines();
    redraw();
    _changed.emit();
}

void CutsceneEditor::deleteSelected()
{
    if (_selection.kind == Selection::Kind::Nothing) return;

    change("deleteFromCutscene", [](Cutscene& scene, Selection& picked)
    {
        if (!scene.has(picked)) return;

        const auto erase = [&](auto& list) { list.erase(list.begin() + picked.index); };

        switch (picked.kind)
        {
        case Selection::Kind::Camera: erase(scene.camera); break;
        case Selection::Kind::Event: erase(scene.events); break;
        case Selection::Kind::Point: erase(scene.actors[picked.actor].points); break;
        case Selection::Kind::Clip: erase(scene.actors[picked.actor].clips); break;
        case Selection::Kind::Nothing: break;
        }
        picked = Selection();
    });
}

void CutsceneEditor::setCameraPointFromView()
{
    auto* view = cameraView();
    if (!view) return;

    const auto position = view->getCameraOrigin();
    const auto angles = flipPitch(view->getCameraAngles());

    change("setCutsceneCamera", [&](Cutscene& scene, Selection& picked)
    {
        const auto now = static_cast<Time>(std::lround(_time));

        for (std::size_t i = 0; i < scene.camera.size(); ++i)
        {
            if (std::abs(scene.camera[i].time - now) > SamePoint) continue;

            scene.camera[i].position = position;
            scene.camera[i].angles = angles;
            picked = { Selection::Kind::Camera, -1, static_cast<int>(i) };
            return;
        }

        CameraPoint point;
        point.time = now;
        point.position = position;
        point.angles = angles;
        point.fov = scene.camera.empty() ? 90 : scene.viewAt(_time, {}).fov;
        scene.camera.push_back(point);
        picked = { Selection::Kind::Camera, -1, static_cast<int>(scene.camera.size()) - 1 };
    });
}

void CutsceneEditor::addActorFromChooser(wxWindow* parent)
{
    auto* view = cameraView();
    if (!hasScene() || !view) return;

    auto* chooser = GlobalDialogManager().createAnimationChooser(parent);
    const auto choice = chooser->runDialog();
    chooser->destroyDialog();

    if (choice.model.empty() || choice.anim.empty()) return;

    // In front of the view
    const double yaw = view->getCameraAngles()[1];
    const auto ahead = Vector3(std::cos(degrees_to_radians(yaw)), std::sin(degrees_to_radians(yaw)), 0);

    UndoableCommand command("addCutsceneActor");

    auto name = choice.model;
    for (const auto* prefix : { "monster_", "char_", "env_", "model_" })
    {
        if (string::istarts_with(name, prefix)) name = name.substr(std::string(prefix).size());
    }
    name = freeName(name);

    auto node = createOnFloor(ActorClass, name, view->getCameraOrigin() + ahead * 120);
    const auto place = originOf(node->getEntity());
    node->getEntity().setKeyValue("model", choice.model);
    setHead(node->getEntity(), choice.model);

    // Looks at the user
    node->getEntity().setKeyValue("angle", number(std::round(std::fmod(yaw + 180, 360))));

    change("addCutsceneActor", [&](Cutscene& scene, Selection& picked)
    {
        Actor actor;
        actor.entity = name;

        ActorPoint point;
        point.position = place;
        point.yaw = angleOf(node->getEntity());
        actor.points.push_back(point);

        AnimClip clip;
        clip.anim = choice.anim;
        clip.repeats = AnimClip::UntilNext;
        actor.clips.push_back(clip);

        scene.actors.push_back(actor);
        picked = { Selection::Kind::Point, static_cast<int>(scene.actors.size()) - 1, 0 };
    });

    GlobalSelectionSystem().setSelectedAll(false);
    Node_setSelected(node, true);
}

void CutsceneEditor::removeActor(int actor)
{
    change("removeCutsceneActor", [&](Cutscene& scene, Selection& picked)
    {
        if (actor >= 0 && actor < static_cast<int>(scene.actors.size())) scene.actors.erase(scene.actors.begin() + actor);
        picked = Selection();
    });
}

void CutsceneEditor::addClip(int actor, Time time, wxWindow* parent)
{
    if (actor < 0 || actor >= static_cast<int>(_scene.actors.size())) return;

    auto node = actorNode(_scene.actors[actor].entity);
    if (!node) return;

    auto* chooser = GlobalDialogManager().createAnimationChooser(parent);
    const auto choice = chooser->runDialog(node->getEntity().getKeyValue("model"));
    chooser->destroyDialog();
    if (choice.anim.empty()) return;

    // The chooser also shows the animations of other models
    if (animPath(node->getEntity(), choice.anim).empty())
    {
        _message = _("This animation belongs to another model.");
        _changed.emit();
        return;
    }

    change("addCutsceneAnimation", [&](Cutscene& scene, Selection& picked)
    {
        AnimClip clip;
        clip.time = time;
        clip.anim = choice.anim;
        clip.repeats = AnimClip::UntilNext;

        auto& clips = scene.actors[actor].clips;
        clips.push_back(clip);
        picked = { Selection::Kind::Clip, actor, static_cast<int>(clips.size()) - 1 };
    });
}

void CutsceneEditor::chooseClip(int actor, int index, wxWindow* parent)
{
    if (!_scene.has({ Selection::Kind::Clip, actor, index })) return;

    auto node = actorNode(_scene.actors[actor].entity);
    if (!node) return;

    auto* chooser = GlobalDialogManager().createAnimationChooser(parent);
    const auto choice = chooser->runDialog(node->getEntity().getKeyValue("model"), _scene.actors[actor].clips[index].anim);
    chooser->destroyDialog();
    if (choice.anim.empty() || animPath(node->getEntity(), choice.anim).empty()) return;

    change("setCutsceneAnimation", [&](Cutscene& scene, Selection&) { scene.actors[actor].clips[index].anim = choice.anim; });
}

std::string CutsceneEditor::chooseSound(const std::string& current, wxWindow* parent)
{
    auto* chooser = GlobalDialogManager().createSoundShaderChooser(parent);
    const auto choice = chooser->chooseResource(current);
    chooser->destroyDialog();
    return choice;
}

void CutsceneEditor::addEvent(Event::Type type, Time time, wxWindow* parent)
{
    Event event;
    event.type = type;
    event.time = time;

    if (type == Event::Type::Sound || type == Event::Type::Music)
    {
        event.sound = chooseSound("", parent);
        if (event.sound.empty()) return;
    }

    // Whoever is selected in the map is the one that is meant
    if (type != Event::Type::Music && type != Event::Type::FadeIn && type != Event::Type::FadeOut) event.entity = selectedEntity();

    change("addCutsceneEvent", [&](Cutscene& scene, Selection& picked)
    {
        scene.events.push_back(event);
        picked = { Selection::Kind::Event, -1, static_cast<int>(scene.events.size()) - 1 };
    });
}

// ---- time ----

void CutsceneEditor::setTime(double time)
{
    _time = std::clamp(time, 0.0, static_cast<double>(_scene.length));

    if (_playing)
    {
        _playedFrom = _time;
        _watch.Start();
    }

    showCamera();
    showActors();
    if (!_playing) standForEditing();
    redraw();
    _timeChanged.emit();
}

void CutsceneEditor::setScrubbing(bool scrubbing)
{
    _scrubbing = scrubbing;
    if (!scrubbing && !_playing) standForEditing();
}

void CutsceneEditor::play()
{
    if (!hasScene() || _playing) return;

    if (_time >= _scene.length) _time = 0;

    _playing = true;
    _playedFrom = _time;
    _watch.Start();
    _timer.Start(PlayInterval);

    showLines();    // without the camera's own, it would fly through them
    playEvents(_time - 1, _time);
    _changed.emit();
}

void CutsceneEditor::pause()
{
    if (!_playing) return;

    _playing = false;
    _timer.Start(IdleInterval);
    GlobalSoundManager().stopSound();

    showLines();
    standForEditing();
    redraw();
    _changed.emit();
}

void CutsceneEditor::setLookThroughCamera(bool look)
{
    _lookThroughCamera = look;
    if (look) showCamera();
    else resetFieldOfView();
    showLines();
    redraw();
}

void CutsceneEditor::onTimer()
{
    if (_playing) tick();
    else checkMap();
}

void CutsceneEditor::tick()
{
    // The map may be gone or changed by another window
    auto camera = _camera.lock();
    if (!camera || !camera->inScene())
    {
        pause();
        checkMap();
        return;
    }

    const double before = _time;
    _time = std::min(_playedFrom + _watch.Time(), static_cast<double>(_scene.length));

    showCamera();
    showActors();
    playEvents(before, _time);
    if (auto* view = cameraView()) view->queueDraw();
    _timeChanged.emit();

    if (_time >= _scene.length) pause();
}

void CutsceneEditor::playEvents(double from, double to)
{
    for (const auto& event : _scene.events)
    {
        if (event.time <= from || event.time > to || event.sound.empty()) continue;
        if (event.type != Event::Type::Sound && event.type != Event::Type::Music) continue;

        auto shader = GlobalSoundManager().getSoundShader(event.sound);
        if (shader && !shader->getSoundFileList().empty()) GlobalSoundManager().playSound(shader->getSoundFileList().front());
    }
}

// ---- the map ----

void CutsceneEditor::checkMap()
{
    // Not in the middle of a drag or of a change by somebody else
    if (_scrubbing || !GlobalMapModule().getRoot() || GlobalUndoSystem().operationStarted()) return;

    const bool undone = _undone;
    _undone = false;

    auto camera = _camera.lock();

    if (!camera || !camera->inScene() || camera->getEntity().getKeyValue(LengthKey).empty())
    {
        auto cameras = findCameras();
        if (!hasScene() && cameras.empty()) return;

        clearScene();
        if (!cameras.empty()) readScene(cameras.front());
        showActors();
        showLines();
        redraw();
        _changed.emit();
        return;
    }

    if (keysOf(camera->getEntity()) != _keys || camera->getEntity().getKeyValue("name") != _scene.name)
    {
        readScene(camera);
        rememberPlaces();
        showActors();
        showLines();
        redraw();
        _changed.emit();
        return;
    }

    if (undone)
    {
        rememberPlaces();
        showActors();
        showLines();
        redraw();
        _changed.emit();
        return;
    }

    if (!recordMoves()) standForEditing();
}

void CutsceneEditor::rememberPlaces()
{
    for (auto& [name, actor] : _actorNodes)
    {
        if (auto node = actor.node.lock())
        {
            actor.origin = node->getEntity().getKeyValue("origin");
            actor.angle = node->getEntity().getKeyValue("angle");
        }
    }
}

// An animation that walks has carried the figure away from the only place of its actor. The user has put down
// the figure, and with a second place it stays on the path from then on.
Vector3 CutsceneEditor::strayed(const Actor& actor)
{
    const int index = clipAt(actor, static_cast<Time>(_time));
    auto node = actorNode(actor.entity);
    if (actor.points.size() != 1 || std::abs(actor.points[0].time - _time) <= SamePoint || index < 0 || !node) return Vector3(0, 0, 0);

    auto anim = findAnim(animPath(node->getEntity(), actor.clips[index].anim));
    if (!anim) return Vector3(0, 0, 0);

    const auto [cycles, inside] = placeInClip(actor.clips[index], *anim, _time);
    auto offset = turnedBy(carried(*anim, cycles, inside), poseAt(actor, _time).yaw);
    offset.z() = 0;
    return offset;
}

bool CutsceneEditor::recordMoves()
{
    struct Moved { std::size_t actor; Vector3 origin; double angle; bool turned; };
    std::vector<Moved> moved;

    for (std::size_t i = 0; i < _scene.actors.size(); ++i)
    {
        auto node = actorNode(_scene.actors[i].entity);
        if (!node) continue;

        auto& seen = _actorNodes[_scene.actors[i].entity];
        const auto origin = node->getEntity().getKeyValue("origin");
        const auto angle = node->getEntity().getKeyValue("angle");
        if (origin == seen.origin && angle == seen.angle) continue;

        const bool turned = angle != seen.angle;
        seen.origin = origin;
        seen.angle = angle;

        const auto pose = poseAt(_scene.actors[i], _time);
        const auto place = originOf(node->getEntity());
        const double yaw = angleOf(node->getEntity());

        // Moving something else writes down where the actors are shown at the moment, that is no change
        if ((place - pose.position).getLength() < 0.1 && std::abs(angleDifference(yaw, pose.yaw)) < 0.6) continue;

        if (node->isSelected()) moved.push_back({ i, place + strayed(_scene.actors[i]), yaw, turned });
    }

    if (moved.empty()) return false;

    change("moveCutsceneActor", [&](Cutscene& scene, Selection& picked)
    {
        const auto now = static_cast<Time>(std::lround(_time));

        for (const auto& move : moved)
        {
            auto& points = scene.actors[move.actor].points;
            const auto pose = poseAt(scene.actors[move.actor], _time);

            auto point = std::find_if(points.begin(), points.end(),
                [&](const ActorPoint& each) { return std::abs(each.time - now) <= SamePoint; });

            if (point == points.end())
            {
                ActorPoint added;
                added.time = now;
                added.yaw = pose.yaw;
                points.push_back(added);
                point = points.end() - 1;
            }

            point->position = move.origin;
            if (move.turned && std::abs(angleDifference(move.angle, pose.yaw)) > 0.6)
            {
                point->yaw = move.angle;
                point->faceAhead = false;
            }

            picked = { Selection::Kind::Point, static_cast<int>(move.actor), static_cast<int>(point - points.begin()) };
        }
    });

    return true;
}

void CutsceneEditor::standForEditing()
{
    if (!_open || _scrubbing || _playing || GlobalUndoSystem().operationStarted()) return;

    std::vector<std::pair<EntityNodePtr, Pose>> away;

    for (const auto& actor : _scene.actors)
    {
        auto node = actorNode(actor.entity);
        if (!node || actor.points.empty() || !node->isSelected()) continue;

        const auto pose = poseAt(actor, _time);
        if ((originOf(node->getEntity()) - pose.position).getLength() < 0.01 &&
            std::abs(angleDifference(angleOf(node->getEntity()), pose.yaw)) < 0.01) continue;

        away.push_back({ node, pose });
    }

    if (away.empty()) return;

    // Not a step of its own to undo: it would be made again at once, and undo would never get past it
    for (const auto& [node, pose] : away)
    {
        node->revertTransform();
        setKey(node->getEntity(), "origin", numbers(pose.position));
        setKey(node->getEntity(), "angle", number(std::fmod(pose.yaw + 720, 360)));
    }

    rememberPlaces();
    showActors();
    redraw();
}

// ---- the views ----

WatchPoints CutsceneEditor::watchPoints(const Cutscene& scene) const
{
    WatchPoints points;

    for (const auto& point : scene.camera)
    {
        if (point.watch.empty() || points.count(point.watch)) continue;

        const auto actor = std::find_if(scene.actors.begin(), scene.actors.end(),
            [&](const Actor& each) { return each.entity == point.watch; });

        if (actor != scene.actors.end() && !actor->points.empty()) points[point.watch] = Vector3(0, 0, WatchHeight);
        else if (auto node = findEntity(point.watch)) points[point.watch] = node->worldAABB().getOrigin();
    }
    return points;
}

void CutsceneEditor::showCamera()
{
    auto* view = cameraView();
    if (!_open || !view || !_lookThroughCamera || _scene.camera.empty()) return;

    const auto shown = _scene.viewAt(_time, watchPoints(_scene));
    view->setFieldOfView(static_cast<float>(fieldOfViewFor(shown.fov, *view)));
    view->setOriginAndAngles(shown.position, flipPitch(shown.angles));
}

void CutsceneEditor::resetFieldOfView()
{
    if (auto* view = cameraView()) view->setFieldOfView(camera::DEFAULT_FIELD_OF_VIEW);
}

void CutsceneEditor::showActors()
{
    if (!_open) return;
    for (const auto& actor : _scene.actors) showActor(actor);
}

void CutsceneEditor::showActor(const Actor& actor)
{
    auto node = actorNode(actor.entity);
    if (!node) return;

    auto& entity = node->getEntity();
    const auto origin = originOf(entity);
    const auto angle = angleOf(entity);

    Pose pose { origin, angle };
    if (!actor.points.empty()) pose = poseAt(actor, _time);

    auto& shown = _actorNodes[actor.entity];
    auto* model = modelOf(*node);
    double inside = 0;

    const int index = clipAt(actor, static_cast<Time>(_time));

    if (index >= 0)
    {
        const auto& clip = actor.clips[index];
        const auto path = animPath(entity, clip.anim);

        if (auto anim = findAnim(path); anim && model)
        {
            shown.anim = path;

            double cycles;
            std::tie(cycles, inside) = placeInClip(clip, *anim, _time);

            // The model has the first joint where the file says. The game takes its place in the base frame away,
            // and lets it wander on with every repetition, or keeps it on the spot.
            auto offset = -rootAt(*anim, inside);
            if (!actor.walks()) offset += carried(*anim, cycles, inside);

            model->setAnim(placedPose(*anim, inside, offset));
            model->updateAnim(0);
        }
    }

    if (!shown.head || !shown.head->isPartOf(node))
    {
        shown.head.reset();
        shown.head = ActorHead::create(node);
    }
    if (shown.head && model && model->getAnim()) shown.head->update(*model->getAnim(), inside);

    // Like a drag that never ends: the keys of the entity stay as they are
    node->setType(TRANSFORM_PRIMITIVE);
    node->setTranslation(pose.position - origin);
    node->setRotation(Quaternion::createForZ(degrees_to_radians(pose.yaw - angle)));
}

void CutsceneEditor::restoreActor(ActorNode& actor)
{
    actor.head.reset();

    auto node = actor.node.lock();
    if (!node) return;

    node->revertTransform();

    if (actor.anim.empty()) return;
    actor.anim.clear();

    if (auto* model = modelOf(*node)) model->setAnim(md5::IMD5AnimPtr());

    if (auto def = GlobalEntityClassManager().findModel(node->getEntity().getKeyValue("model")))
    {
        scene::applyIdlePose(node->getModelKey().getNode(), def);
    }
}

void CutsceneEditor::restoreActors()
{
    for (auto& [name, actor] : _actorNodes) restoreActor(actor);
    _actorNodes.clear();
}

void CutsceneEditor::showLines()
{
    if (!_open || !hasScene())
    {
        _lines.clear();
        return;
    }

    std::optional<AABB> box;
    if (auto node = _scene.start == Start::Area ? findEntity(_scene.startBox) : EntityNodePtr())
    {
        auto& entity = node->getEntity();
        const auto mins = string::convert<Vector3>(entity.getKeyValue("mins"));
        const auto maxs = string::convert<Vector3>(entity.getKeyValue("maxs"));
        box = AABB(originOf(entity) + (mins + maxs) * 0.5, (maxs - mins) * 0.5);
    }

    _lines.show(_scene, watchPoints(_scene), _selection, !(_playing && _lookThroughCamera), box);
}

void CutsceneEditor::redraw()
{
    GlobalMainFrame().updateAllWindows();
}

Time CutsceneEditor::animLength(const Actor& actor, const AnimClip& clip) const
{
    auto found = _actorNodes.find(actor.entity);
    auto node = found == _actorNodes.end() ? EntityNodePtr() : found->second.node.lock();
    auto anim = node ? findAnim(animPath(node->getEntity(), clip.anim)) : md5::IMD5AnimPtr();
    return anim ? lengthOf(*anim) : 1000;
}

Time CutsceneEditor::clipEnd(const Actor& actor, std::size_t clip) const
{
    const auto next = clip + 1 < actor.clips.size() ? actor.clips[clip + 1].time : _scene.length;
    if (actor.clips[clip].repeats == AnimClip::UntilNext) return next;
    return std::min<double>(next, actor.clips[clip].time + double(animLength(actor, actor.clips[clip])) * actor.clips[clip].repeats);
}

// ---- the files for the game ----

void CutsceneEditor::prepareForSave()
{
    const auto cameras = findCameras();
    const auto map = GlobalMapModule().getPathBeingSaved();
    if (cameras.empty() || map.empty()) return;

    // The names of entities and of the map may have changed since
    const auto path = gamePath(map);
    UndoableCommand command("prepareCutscenes");

    for (const auto& camera : cameras)
    {
        auto& entity = camera->getEntity();
        const auto scene = fromKeys(entity.getKeyValue("name"), keysOf(entity));

        setKey(entity, "spawnclass", CameraSpawnClass);
        setKey(entity, "anim", CameraAnim);
        setKey(entity, std::string("anim ") + CameraAnim, cameraFileFor(path, scene.name));
        syncStartBox(scene);
    }
}

void CutsceneEditor::writeGameFiles()
{
    const auto map = GlobalMapModule().getPathBeingSaved();
    if (map.empty()) return;

    std::vector<Cutscene> scenes;
    for (const auto& camera : findCameras())
    {
        scenes.push_back(fromKeys(camera->getEntity().getKeyValue("name"), keysOf(camera->getEntity())));
    }

    const auto base = os::removeExtension(os::standardPath(map));
    const auto script = base + ".script";
    auto existing = fs::exists(script) ? readFile(script) : std::string();

    // The game's own levels have it in a pak. A file beside the map comes before that one, so it has to hold all of it.
    if (existing.empty())
    {
        if (auto file = GlobalFileSystem().openTextFile(gamePath(map) + ".script"))
        {
            std::stringstream content;
            content << std::istream(&file->getInputStream()).rdbuf();
            existing = content.str();
        }
    }

    const bool ours = existing.rfind(ScriptMark, 0) == 0;

    // No cutscenes and none before
    if (scenes.empty() && !ours) return;

    std::string failed;
    const auto write = [&](const std::string& path, const std::string& content)
    {
        if (!writeFile(path, content)) failed = path;
    };

    for (const auto& scene : scenes) write(cameraFileFor(base, scene.name), makeCameraFile(scene, watchPoints(scene)));

    _message = _("The game's files were written with the map.");

    if (existing.empty() || ours) write(script, makeScript(scenes));
    else
    {
        // The level has a script of its own. It stays, and gets one line that brings in ours.
        write(base + "_cutscenes.script", makeScript(scenes));

        const auto include = "#include \"" + gamePath(map) + "_cutscenes.script\"";
        if (existing.find(include) == std::string::npos) write(script, include + "\n" + existing);
    }

    if (!isBesideGame(map)) _message = _("The game finds the cutscene only if the map is saved inside a \"maps\" folder.");

    if (!failed.empty())
    {
        _message = fmt::format(_("Could not write {0}"), failed);
        rError() << "Cutscene editor: could not write " << failed << std::endl;
    }

    _changed.emit();
}

}
