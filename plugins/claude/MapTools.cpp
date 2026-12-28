// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "MapTools.h"

#include "icameraview.h"
#include "icommandsystem.h"
#include "ieclass.h"
#include "igame.h"
#include "iselection.h"
#include "ishaders.h"
#include "iundo.h"

#include "eclass.h"
#include "entitylib.h"
#include "math/AABB.h"
#include "os/fs.h"
#include "scenelib.h"
#include "string/case_conv.h"
#include "string/convert.h"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <ctime>
#include <fstream>
#include <unordered_map>
#include <wx/base64.h>

namespace claude
{

namespace
{

using Entities = std::vector<EntityNodePtr>;
using KeyValues = std::vector<std::pair<std::string, std::string>>;

// Keys of an entity with brushes or patches that must stay as they are in id's maps. The game compares the
// geometry of the .map with the .cm and .aas files next to it. When it differs, monsters find no path any more.
// The compiled .proc finds these entities by name and model.
const std::set<std::string> GeometryKeys { "origin", "rotation", "angle", "angles", "name", "model" };

const char* const GeometryHint = " has brushes or patches of its own. Moving, renaming or deleting it makes the level's "
    "compiled files (.proc, .cm, .aas) out of date, and monsters stop finding their way until the level is built again. "
    "Its colour, radius, texture and other keys are safe to change. Only if the user agrees, repeat this with allow_geometry_change.";

// Number of digits a map needs. More only makes the numbers harder to read.
double rounded(double value)
{
    return std::round(value * 1000) / 1000 + 0.0;
}

Json toJson(const Vector3& v)
{
    return Json::Array { rounded(v.x()), rounded(v.y()), rounded(v.z()) };
}

std::string numberToString(double value)
{
    return Json(value).toString();
}

Vector3 toVector(const Json& json, const std::string& what)
{
    if (json.type() != Json::Type::Array || json.asArray().size() != 3)
    {
        throw std::runtime_error(what + " must be a list of three numbers");
    }

    const auto& list = json.asArray();
    return Vector3(list[0].asNumber(), list[1].asNumber(), list[2].asNumber());
}

double numberOr(const Json& json, double standard, double lowest, double highest)
{
    return json.isNull() ? standard : std::min(std::max(json.asNumber(), lowest), highest);
}

std::string stringOr(const Json& json, const std::string& standard = {})
{
    return json.isNull() ? standard : json.asString();
}

bool isSet(const Json& json)
{
    return !json.isNull() && json.asBool();
}

// What to write into the map: texts as they are, numbers and lists of numbers the way the game wants them
std::string toKeyValue(const std::string& key, const Json& json)
{
    switch (json.type())
    {
    case Json::Type::Null: return {};
    case Json::Type::Bool: return json.asBool() ? "1" : "0";

    case Json::Type::Number:
    {
        auto number = numberToString(json.asNumber());

        // The game reads one number here as a radius that is flat, or a red light
        return key == "light_radius" || key == "_color" ? number + " " + number + " " + number : number;
    }

    case Json::Type::Array:
    {
        std::string value;
        for (const auto& number : json.asArray()) value += (value.empty() ? "" : " ") + numberToString(number.asNumber());
        return value;
    }

    default:
        // The map format has no way to write these characters
        for (char c : json.asString())
        {
            if (c == '"' || static_cast<unsigned char>(c) < 0x20)
            {
                throw std::runtime_error("The value of " + key + " must not have quotes or line breaks");
            }
        }
        return json.asString();
    }
}

KeyValues toKeyValues(const Json& json)
{
    KeyValues result;
    if (json.isNull()) return result;

    for (const auto& [key, value] : json.asObject())
    {
        if (key.empty() || key.find_first_of("\"\r\n\t") != std::string::npos)
        {
            throw std::runtime_error("Not a valid key: " + key);
        }

        if (key == "classname") throw std::runtime_error("The classname cannot change. Add a new entity instead.");

        result.emplace_back(key, toKeyValue(key, value));
    }

    return result;
}

Entities allEntities()
{
    Entities entities;

    GlobalMapModule().getRoot()->foreachNode([&](const scene::INodePtr& node)
    {
        if (auto entity = std::dynamic_pointer_cast<EntityNode>(node)) entities.push_back(entity);
        return true;
    });

    return entities;
}

Vector3 originOf(const EntityNodePtr& node)
{
    return string::convert<Vector3>(node->getEntity().getKeyValue("origin"));
}

bool isLight(const EntityNodePtr& node)
{
    return node->getEntity().getEntityClass()->isLight();
}

Vector3 colourOf(const EntityNodePtr& light)
{
    return string::convert<Vector3>(light->getEntity().getKeyValue("_color"), Vector3(1, 1, 1));
}

// Throws and names all that are missing, so that Claude need not find out one at a time
Entities findByName(const Json& names)
{
    std::unordered_map<std::string, EntityNodePtr> byName;
    for (const auto& node : allEntities()) byName[node->getEntity().getKeyValue("name")] = node;

    // The worldspawn has no name
    auto world = std::dynamic_pointer_cast<EntityNode>(GlobalMapModule().getWorldspawn());
    if (world) byName["worldspawn"] = world;

    Entities found;
    std::string missing;

    for (const auto& name : names.asArray())
    {
        auto it = byName.find(name.asString());

        if (it != byName.end())
        {
            if (std::find(found.begin(), found.end(), it->second) == found.end()) found.push_back(it->second);
        }
        else
        {
            missing += (missing.empty() ? "" : ", ") + name.asString();
        }
    }

    if (!missing.empty()) throw std::runtime_error("No entity in this map is called: " + missing);
    if (found.empty()) throw std::runtime_error("No entity was named");

    return found;
}

Json describe(const EntityNodePtr& node, bool allKeys)
{
    Json result;
    auto& entity = node->getEntity();
    const auto name = entity.getKeyValue("name");

    result.set("name", name.empty() ? entity.getKeyValue("classname") : name);
    result.set("classname", entity.getKeyValue("classname"));
    result.set("origin", toJson(originOf(node)));

    if (scene::hasChildPrimitives(node)) result.set("has_geometry", true);
    if (!node->visible()) result.set("hidden_in_editor", true);

    if (allKeys)
    {
        Json keys { Json::Object() };
        entity.forEachKeyValue([&](const std::string& key, const std::string& value) { keys.set(key, value); });
        result.set("keys", keys);

        const auto& bounds = node->worldAABB();
        if (bounds.isValid())
        {
            result.set("bounds_min", toJson(bounds.getOrigin() - bounds.getExtents()));
            result.set("bounds_max", toJson(bounds.getOrigin() + bounds.getExtents()));
        }
    }
    else if (isLight(node))
    {
        // What one wants to know of a light at a glance
        result.set("color", toJson(colourOf(node)));

        for (auto key : { "light_radius", "light_center", "light_target", "texture", "noshadows", "start_off", "break", "targetname" })
        {
            auto value = entity.getKeyValue(key);
            if (!value.empty()) result.set(key, value);
        }
    }

    return result;
}

Json describeAll(const Entities& entities, bool allKeys)
{
    Json list { Json::Array() };
    for (const auto& node : entities) list.push(describe(node, allKeys));
    return list;
}

bool contains(const std::string& text, const std::string& part)
{
    return part.empty() || string::to_lower_copy(text).find(string::to_lower_copy(part)) != std::string::npos;
}

// All the conditions of find_entities and adjust_lights
Entities filterEntities(const Json& args)
{
    const auto classname = stringOr(args["classname"]);
    const auto name = stringOr(args["name_contains"]);
    const auto key = stringOr(args["key"]);
    const auto value = stringOr(args["value_contains"]);
    const bool lights = isSet(args["lights_only"]);
    const bool selected = isSet(args["selected_only"]);
    const bool nearby = !args["near"].isNull();
    const auto centre = nearby ? toVector(args["near"], "near") : Vector3(0, 0, 0);
    const auto distance = numberOr(args["within"], 512, 0, 1e9);

    std::set<scene::INodePtr> selection;

    if (selected)
    {
        GlobalSelectionSystem().foreachSelected([&](const scene::INodePtr& node)
        {
            // Of a selected brush, its entity is meant
            auto parent = node->getParent();
            selection.insert(Node_isEntity(node) || !parent ? node : parent);
        });
    }

    auto entities = allEntities();

    entities.erase(std::remove_if(entities.begin(), entities.end(), [&](const EntityNodePtr& node)
    {
        auto& entity = node->getEntity();

        return (lights && !isLight(node))
            || (selected && selection.count(node) == 0)
            || (!classname.empty() && !string::iequals(entity.getKeyValue("classname"), classname))
            || !contains(entity.getKeyValue("name"), name)
            || (!key.empty() && (entity.getKeyValue(key).empty() || !contains(entity.getKeyValue(key), value)))
            || (nearby && (entity.isWorldspawn() || (originOf(node) - centre).getLength() > distance));
    }), entities.end());

    if (nearby)
    {
        std::stable_sort(entities.begin(), entities.end(), [&](const EntityNodePtr& a, const EntityNodePtr& b)
        {
            return (originOf(a) - centre).getLengthSquared() < (originOf(b) - centre).getLengthSquared();
        });
    }

    return entities;
}

void refuseGeometry(const EntityNodePtr& node, const Json& args)
{
    if (scene::hasChildPrimitives(node) && !isSet(args["allow_geometry_change"]))
    {
        throw std::runtime_error(node->getEntity().getKeyValue("name") + GeometryHint);
    }
}

// Pitch and yaw to look from one point to another
Vector3 anglesTowards(const Vector3& from, const Vector3& to)
{
    auto d = to - from;
    if (d.getLengthSquared() == 0) return Vector3(0, 0, 0);

    return Vector3(radians_to_degrees(std::atan2(d.z(), std::hypot(d.x(), d.y()))),
        radians_to_degrees(std::atan2(d.y(), d.x())), 0);
}

// Where to stand and look: "position" with "look_at" or "angles", or "entity" to look at one from nearby.
// What is not given stays as the user's camera has it.
void readPose(const Json& args, Vector3& position, Vector3& angles)
{
    const auto& camera = GlobalCameraManager().getActiveView();
    position = camera.getCameraOrigin();
    angles = camera.getCameraAngles();

    if (!args["position"].isNull()) position = toVector(args["position"], "position");
    if (!args["angles"].isNull()) angles = toVector(args["angles"], "angles");

    if (!args["entity"].isNull())
    {
        auto target = findByName(Json::Array { args["entity"] }).front();
        auto centre = target->getEntity().getKeyValue("origin").empty() ? target->worldAABB().getOrigin() : originOf(target);

        if (args["position"].isNull()) position = centre + Vector3(-128, -128, 64);
        angles = anglesTowards(position, centre);
    }
    else if (!args["look_at"].isNull())
    {
        angles = anglesTowards(position, toVector(args["look_at"], "look_at"));
    }
}

// DarkRadiant drops keys without a value when it saves. Some of id's maps need them: a cinematic actor in
// mars_city1 has "use_aas" "", and without that key the level stops loading.
std::vector<std::string> findEmptyKeys(const std::string& mapFile)
{
    std::vector<std::string> found;
    std::vector<std::string> inEntity;
    std::string name;
    std::string line;
    std::ifstream file(mapFile);

    auto finishEntity = [&]
    {
        for (const auto& key : inEntity) found.push_back((name.empty() ? "?" : name) + ": " + key);
        inEntity.clear();
        name.clear();
    };

    while (std::getline(file, line))
    {
        if (line.compare(0, 9, "// entity") == 0) finishEntity();
        if (line.empty() || line[0] != '"') continue;

        auto keyEnd = line.find('"', 1);
        auto start = keyEnd == std::string::npos ? keyEnd : line.find('"', keyEnd + 1);
        auto end = start == std::string::npos ? start : line.find('"', start + 1);
        if (end == std::string::npos) continue;

        auto key = line.substr(1, keyEnd - 1);
        if (end == start + 1) inEntity.push_back(key);
        if (key == "name") name = line.substr(start + 1, end - start - 1);
    }

    finishEntity();
    return found;
}

}

MapTools::MapTools(const std::string& backupFolder) :
    _tools
    {
        { "get_map_info",        { &MapTools::getMapInfo, false } },
        { "find_entities",       { &MapTools::findEntities, false } },
        { "get_entities",        { &MapTools::getEntities, false } },
        { "find_materials",      { &MapTools::findMaterials, false } },
        { "find_entity_classes", { &MapTools::findEntityClasses, false } },
        { "take_picture",        { &MapTools::takePicture, false } },
        { "locate_in_picture",   { &MapTools::locateInPicture, false } },
        { "select_entities",     { &MapTools::selectEntities, false } },
        { "set_camera",          { &MapTools::setCamera, false } },
        { "add_entities",        { &MapTools::addEntities, true } },
        { "change_entities",     { &MapTools::changeEntities, true } },
        { "adjust_lights",       { &MapTools::adjustLights, true } },
        { "delete_entities",     { &MapTools::deleteEntities, true } },
        { "undo",                { &MapTools::undo, true } },
        { "redo",                { &MapTools::redo, true } },
        { "save_map",            { &MapTools::saveMap, true } },
    },
    _backupFolder(backupFolder)
{
    _mapEvents = GlobalMapModule().signal_mapEvent().connect(sigc::mem_fun(this, &MapTools::onMapEvent));
}

MapTools::~MapTools()
{
    _mapEvents.disconnect();
}

void MapTools::onMapEvent(IMap::MapEvent ev)
{
    if (ev == IMap::MapUnloading || ev == IMap::MapLoading) _mapIsLoading = true;
    if (ev == IMap::MapUnloaded || ev == IMap::MapLoaded) _mapIsLoading = false;
}

Json MapTools::run(const std::string& name, const Json& args)
{
    auto tool = _tools.find(name);
    if (tool == _tools.end()) throw std::runtime_error("This DarkRadiant has no tool called " + name);

    if (_mapIsLoading || !GlobalMapModule().getRoot())
    {
        throw std::runtime_error("No map is open yet, or it is still loading. Try again in a moment.");
    }

    if (tool->second.changesMap)
    {
        // The user is dragging something with the mouse. Our change would become part of that step.
        if (GlobalUndoSystem().operationStarted())
        {
            throw std::runtime_error("The user is changing something right now. Try again in a moment.");
        }

        if (GlobalMapModule().getEditMode() != IMap::EditMode::Normal)
        {
            throw std::runtime_error("The user is merging two maps. Changes are possible after that.");
        }
    }

    return (this->*tool->second.run)(args);
}

Json MapTools::getMapInfo(const Json&)
{
    std::map<std::string, std::size_t> classes;
    std::size_t lights = 0;
    std::size_t total = 0;

    for (const auto& node : allEntities())
    {
        ++classes[node->getEntity().getKeyValue("classname")];
        ++total;
        if (isLight(node)) ++lights;
    }

    Json counts { Json::Object() };
    for (const auto& [name, count] : classes) counts.set(name, count);

    const auto& camera = GlobalCameraManager().getActiveView();

    return Json()
        .set("map", GlobalMapModule().getMapName())
        .set("never_saved", GlobalMapModule().isUnnamed())
        .set("unsaved_changes", GlobalMapModule().isModified())
        .set("game", GlobalGameManager().currentGame()->getName())
        .set("mod_folder", GlobalGameManager().getModPath())
        .set("entities", total)
        .set("lights", lights)
        .set("entities_by_class", counts)
        .set("selected", GlobalSelectionSystem().countSelected())
        .set("camera_position", toJson(camera.getCameraOrigin()))
        .set("camera_angles", toJson(camera.getCameraAngles()));
}

Json MapTools::findEntities(const Json& args)
{
    auto entities = filterEntities(args);
    const auto total = entities.size();
    const auto first = std::min(total, static_cast<std::size_t>(numberOr(args["skip"], 0, 0, 1e9)));
    const auto last = std::min(total, first + static_cast<std::size_t>(numberOr(args["limit"], 50, 1, 500)));

    return Json()
        .set("total", total)
        .set("entities", describeAll(Entities(entities.begin() + first, entities.begin() + last), false));
}

Json MapTools::getEntities(const Json& args)
{
    return Json().set("entities", describeAll(findByName(args["names"]), true));
}

Json MapTools::findMaterials(const Json& args)
{
    const auto part = stringOr(args["name_contains"], "lights/");
    const auto limit = static_cast<std::size_t>(numberOr(args["limit"], 100, 1, 1000));
    std::set<std::string> names;

    GlobalMaterialManager().foreachShaderName([&](const std::string& name)
    {
        if (contains(name, part)) names.insert(name);
    });

    Json list { Json::Array() };

    for (const auto& name : names)
    {
        if (list.asArray().size() == limit) break;
        list.push(name);
    }

    return Json().set("total", names.size()).set("materials", list);
}

Json MapTools::findEntityClasses(const Json& args)
{
    const auto part = args["name_contains"].asString();
    const auto limit = static_cast<std::size_t>(numberOr(args["limit"], 100, 1, 1000));
    std::set<std::string> names;

    GlobalEntityClassManager().forEachEntityClass([&](const scene::EntityClass::Ptr& eclass)
    {
        if (contains(eclass->getDeclName(), part)) names.insert(eclass->getDeclName());
    });

    Json list { Json::Array() };

    for (const auto& name : names)
    {
        if (list.asArray().size() == limit) break;
        list.push(name);
    }

    return Json().set("total", names.size()).set("classes", list);
}

Json MapTools::takePicture(const Json& args)
{
    Vector3 position, angles;
    readPose(args, position, angles);

    const auto mode = stringOr(args["mode"], "lit");
    if (mode != "lit" && mode != "textured") throw std::runtime_error("mode must be lit or textured");

    const auto png = _picture.take(position, angles,
        static_cast<int>(numberOr(args["width"], 1280, 64, 1920)),
        static_cast<int>(numberOr(args["height"], 720, 64, 1080)),
        mode == "lit" ? CameraPicture::Mode::Lit : CameraPicture::Mode::Textured);

    // The names of the lights in the picture, nearest first, or Claude would have to guess which is which
    std::multimap<double, Json> lights;

    for (const auto& node : allEntities())
    {
        int x, y;
        bool hidden;

        if (!isLight(node) || !_picture.project(originOf(node), x, y, hidden) || hidden) continue;

        const auto distance = (originOf(node) - position).getLength();
        lights.emplace(distance, Json().set("name", node->getEntity().getKeyValue("name"))
            .set("x", x).set("y", y).set("distance", std::round(distance)));
    }

    Json list { Json::Array() };

    for (const auto& light : lights)
    {
        if (list.asArray().size() == 40) break;
        list.push(light.second);
    }

    return Json()
        .set("png", wxBase64Encode(png.data(), png.size()).ToStdString())
        .set("width", _picture.width())
        .set("height", _picture.height())
        .set("position", toJson(position))
        .set("angles", toJson(angles))
        .set("lights_in_picture", list);
}

Json MapTools::locateInPicture(const Json& args)
{
    const auto x = static_cast<int>(args["x"].asNumber());
    const auto y = static_cast<int>(args["y"].asNumber());
    Vector3 point, right, below;

    if (!_picture.locate(x, y, point))
    {
        throw std::runtime_error("Nothing is at this pixel of the last picture, or no picture was taken yet.");
    }

    Json result;
    result.set("position", toJson(point));

    // The direction the surface faces, from the pixels next to it. Placing a light needs it to stay out of the wall.
    if (_picture.locate(x + 1, y, right) && _picture.locate(x, y + 1, below))
    {
        auto normal = (below - point).cross(right - point);

        if (normal.getLengthSquared() > 0) result.set("surface_faces", toJson(normal.getNormalised()));
    }

    return result;
}

Json MapTools::selectEntities(const Json& args)
{
    auto entities = findByName(args["names"]);

    if (!isSet(args["add_to_selection"])) GlobalSelectionSystem().setSelectedAll(false);

    for (const auto& node : entities) Node_setSelected(node, true);

    if (args["focus"].isNull() || args["focus"].asBool()) GlobalCommandSystem().executeCommand("FocusCameraViewOnSelection");

    return Json().set("selected", GlobalSelectionSystem().countSelected());
}

Json MapTools::setCamera(const Json& args)
{
    Vector3 position, angles;
    readPose(args, position, angles);
    GlobalCommandSystem().executeCommand("FocusViews", { cmd::Argument(position), cmd::Argument(angles) });

    return Json().set("position", toJson(position)).set("angles", toJson(angles));
}

Json MapTools::addEntities(const Json& args)
{
    struct NewEntity
    {
        scene::EntityClass::Ptr eclass;
        KeyValues keys;
        Vector3 origin;
    };

    // Read everything first: either all are added or none
    std::vector<NewEntity> additions;

    for (const auto& item : args["entities"].asArray())
    {
        const auto& classname = item["classname"].asString();
        NewEntity addition { GlobalEntityClassManager().findClass(classname), toKeyValues(item["keys"]), toVector(item["origin"], "origin") };

        if (!addition.eclass) throw std::runtime_error("The game has no entity class " + classname);

        auto has = [&](const char* key)
        {
            return std::any_of(addition.keys.begin(), addition.keys.end(), [&](const auto& pair) { return pair.first == key && !pair.second.empty(); });
        };

        if (classname == "worldspawn" || (!addition.eclass->isFixedSize() && !addition.eclass->isLight() && !has("model")))
        {
            throw std::runtime_error(classname + " is made of brushes. Only entities of a fixed size, lights and models can be added here.");
        }

        if (addition.eclass->isLight() && !has("light_radius") && !has("light_target")
            && addition.eclass->getAttributeValue("light_radius").empty())
        {
            addition.keys.emplace_back("light_radius", "320 320 320"); // as DarkRadiant's own new lights
        }

        additions.push_back(std::move(addition));
    }

    if (additions.empty()) throw std::runtime_error("No entity was given");

    Entities added;
    UndoableCommand command("claudeAddEntities");
    GlobalSelectionSystem().setSelectedAll(false);

    for (const auto& addition : additions)
    {
        auto node = GlobalEntityModule().createEntity(addition.eclass);
        auto& entity = node->getEntity();

        // Now, so that the name becomes unique in this map
        scene::addNodeToContainer(node, GlobalMapModule().getRoot());

        // The defaults that the game's definitions ask an editor to write, "editor_setKeyValueN <key>"
        for (const auto& attribute : eclass::getSpawnargsWithPrefix(addition.eclass, "editor_setKeyValue"))
        {
            auto space = attribute.getName().find(' ');
            if (space != std::string::npos) entity.setKeyValue(attribute.getName().substr(space + 1), attribute.getValue());
        }

        entity.setKeyValue("origin", string::to_string(addition.origin));

        for (const auto& [key, value] : addition.keys)
        {
            if (key != "origin") entity.setKeyValue(key, value);
        }

        Node_setSelected(node, true);
        added.push_back(node);
    }

    return Json().set("added", describeAll(added, true));
}

Json MapTools::changeEntities(const Json& args)
{
    struct Change
    {
        EntityNodePtr node;
        KeyValues keys;
    };

    // Read and check everything first: either all are changed or none
    std::vector<Change> changes;
    Entities changed;

    for (const auto& item : args["changes"].asArray())
    {
        auto node = findByName(Json::Array { item["name"] }).front();
        Change change { node, toKeyValues(item["keys"]) };

        if (!item["move_by"].isNull())
        {
            change.keys.emplace_back("origin", string::to_string(originOf(node) + toVector(item["move_by"], "move_by")));
        }

        for (const auto& [key, value] : change.keys)
        {
            if (GeometryKeys.count(key) > 0) refuseGeometry(node, args);

            if (key == "name")
            {
                if (value.empty() || node->getEntity().isWorldspawn()) throw std::runtime_error("The name cannot be empty");

                for (const auto& other : allEntities())
                {
                    if (other != node && other->getEntity().getKeyValue("name") == value)
                    {
                        throw std::runtime_error("Another entity is already called " + value);
                    }
                }
            }
        }

        if (change.keys.empty()) throw std::runtime_error("Nothing to change was given for " + item["name"].asString());

        changed.push_back(node);
        changes.push_back(std::move(change));
    }

    if (changes.empty()) throw std::runtime_error("No change was given");

    UndoableCommand command("claudeChangeEntities");

    for (const auto& change : changes)
    {
        for (const auto& [key, value] : change.keys) change.node->getEntity().setKeyValue(key, value);
    }

    return Json().set("changed", describeAll(changed, true));
}

Json MapTools::adjustLights(const Json& args)
{
    auto lights = args["names"].isNull() ? filterEntities(args) : findByName(args["names"]);

    lights.erase(std::remove_if(lights.begin(), lights.end(), [](const EntityNodePtr& node) { return !isLight(node); }), lights.end());

    if (lights.empty()) throw std::runtime_error("No light fits this description");

    const auto brightness = numberOr(args["brightness"], 1, 0, 100);
    const auto radius = numberOr(args["radius"], 1, 0.01, 100);
    const auto tint = args["tint"].isNull() ? Vector3(1, 1, 1) : toVector(args["tint"], "tint");
    const bool colourChanges = brightness != 1 || tint != Vector3(1, 1, 1);

    if (!colourChanges && radius == 1) throw std::runtime_error("Give brightness, tint or radius");

    auto scaled = [](const Vector3& v, const Vector3& factor)
    {
        return Json(Json::Array { rounded(v.x() * factor.x()), rounded(v.y() * factor.y()), rounded(v.z() * factor.z()) });
    };

    UndoableCommand command("claudeAdjustLights");
    std::size_t projected = 0;

    for (const auto& node : lights)
    {
        auto& entity = node->getEntity();

        if (colourChanges) entity.setKeyValue("_color", toKeyValue("_color", scaled(colourOf(node), tint * brightness)));

        if (radius != 1)
        {
            if (!entity.getKeyValue("light_target").empty())
            {
                // A projected light is a pyramid of several vectors. All of them grow alike.
                for (auto key : { "light_target", "light_up", "light_right", "light_start", "light_end" })
                {
                    auto value = entity.getKeyValue(key);
                    if (value.empty()) continue;
                    entity.setKeyValue(key, toKeyValue(key, scaled(string::convert<Vector3>(value), Vector3(radius, radius, radius))));
                }
                ++projected;
            }
            else
            {
                const auto old = string::convert<Vector3>(entity.getKeyValue("light_radius"), Vector3(320, 320, 320));
                entity.setKeyValue("light_radius", toKeyValue("light_radius", scaled(old, Vector3(radius, radius, radius))));
            }
        }
    }

    Json result;
    result.set("lights_changed", lights.size());
    if (projected > 0) result.set("of_these_projected", projected);

    lights.resize(std::min<std::size_t>(lights.size(), 50));
    return result.set("lights", describeAll(lights, false));
}

Json MapTools::deleteEntities(const Json& args)
{
    auto entities = findByName(args["names"]);

    for (const auto& node : entities)
    {
        if (node->getEntity().isWorldspawn()) throw std::runtime_error("The world itself cannot be deleted");
        refuseGeometry(node, args);
    }

    // Kept in the answer, in case they are wanted back after the undo steps are gone
    auto deleted = describeAll(entities, true);

    UndoableCommand command("claudeDeleteEntities");
    for (const auto& node : entities) scene::removeNodeFromParent(node);

    return Json().set("deleted", deleted);
}

Json MapTools::undo(const Json& args)
{
    return stepBack(args, "Undo");
}

Json MapTools::redo(const Json& args)
{
    return stepBack(args, "Redo");
}

Json MapTools::stepBack(const Json& args, const char* commandName)
{
    Json steps { Json::Array() };

    sigc::connection listener = GlobalUndoSystem().signal_undoEvent().connect([&](IUndoSystem::EventType type, const std::string& name)
    {
        if (type == IUndoSystem::EventType::OperationUndone || type == IUndoSystem::EventType::OperationRedone) steps.push(name);
    });

    for (int i = static_cast<int>(numberOr(args["steps"], 1, 1, 50)); i > 0; --i)
    {
        const auto before = steps.asArray().size();
        GlobalCommandSystem().executeCommand(commandName);
        if (steps.asArray().size() == before) break; // nothing left
    }

    listener.disconnect();
    return Json().set("steps", steps);
}

Json MapTools::saveMap(const Json&)
{
    auto& map = GlobalMapModule();

    if (map.isUnnamed()) throw std::runtime_error("This map has no file yet. The user must save it once with File > Save As.");

    const auto file = map.getMapName();
    std::error_code error;

    if (!fs::exists(file, error))
    {
        throw std::runtime_error("The file of this map is not on the disk (" + file + "). The user must save it with File > Save As.");
    }

    Json result;
    result.set("map", file);

    // The user's own edits are in this file. Keep it as it was before Claude's first save.
    if (_backedUp.count(file) == 0)
    {
        char time[32];
        const auto now = std::time(nullptr);
        std::strftime(time, sizeof(time), "_%Y%m%d_%H%M%S", std::localtime(&now));

        const auto copy = fs::path(_backupFolder) / (fs::path(file).stem().string() + time + fs::path(file).extension().string());
        fs::create_directories(_backupFolder, error);

        if (error || !fs::copy_file(file, copy, error) || error)
        {
            throw std::runtime_error("Not saved, because no backup could be made in " + _backupFolder + ": " + error.message());
        }

        _backedUp.insert(file);
        result.set("backup", copy.string());
    }

    const auto emptyKeys = findEmptyKeys(file);

    GlobalCommandSystem().executeCommand("SaveMap");

    if (map.isModified()) throw std::runtime_error("DarkRadiant did not save the map. It may have shown the user the reason.");

    if (!emptyKeys.empty())
    {
        Json list { Json::Array() };
        for (const auto& key : emptyKeys) list.push(key);

        result.set("lost_empty_keys", list);
        result.set("warning", "The file had keys without a value, and DarkRadiant does not write those. The game may need them: "
            "for \"use_aas\", set the value \"none\" and save again, or the level can stop loading.");
    }

    return result.set("saved", true);
}

}
