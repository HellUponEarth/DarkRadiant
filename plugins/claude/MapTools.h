// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "CameraPicture.h"
#include "Json.h"

#include <functional>
#include <map>
#include <set>
#include <sigc++/connection.h>
#include <string>

#include "imap.h"
#include "ientity.h"

namespace claude
{

// The tools Claude can use on the open map.
//
// To add one: write a method here, list it in the constructor, and describe it in connector/server.js,
// which is what Claude reads. Both sides use the same names.
class MapTools
{
public:
    // Copies of maps from before Claude's first save go into backupFolder
    explicit MapTools(const std::string& backupFolder);
    ~MapTools();

    MapTools(const MapTools&) = delete;
    MapTools& operator=(const MapTools&) = delete;

    Json run(const std::string& tool, const Json& args);

private:
    // Look
    Json getMapInfo(const Json& args);
    Json findEntities(const Json& args);
    Json getEntities(const Json& args);
    Json findMaterials(const Json& args);
    Json findEntityClasses(const Json& args);
    Json takePicture(const Json& args);
    Json locateInPicture(const Json& args);

    // Move the user's view and selection, not the map
    Json selectEntities(const Json& args);
    Json setCamera(const Json& args);

    // Change the map. Each call is one step for undo.
    Json addEntities(const Json& args);
    Json changeEntities(const Json& args);
    Json adjustLights(const Json& args);
    Json deleteEntities(const Json& args);
    Json undo(const Json& args);
    Json redo(const Json& args);
    Json saveMap(const Json& args);

    Json stepBack(const Json& args, const char* command);
    void onMapEvent(IMap::MapEvent ev);

    struct Tool
    {
        Json (MapTools::*run)(const Json&);
        bool changesMap;
    };

    std::map<std::string, Tool> _tools;
    std::string _backupFolder;
    std::set<std::string> _backedUp; // maps that have their copy
    CameraPicture _picture;
    sigc::connection _mapEvents;
    bool _mapIsLoading = false;
};

}
