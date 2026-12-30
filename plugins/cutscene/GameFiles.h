// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "Cutscene.h"

#include <string>
#include <vector>

// Writes a cutscene the way id made theirs: an .md5camera file for the camera, and a map script for the rest.
namespace cutscene
{

// Pictures per second in the camera file. The game draws what is in between.
constexpr int CameraRate = 30;

std::string makeCameraFile(const Cutscene& scene, const WatchPoints& watch);

// The first line of every script written here. A file without it belongs to somebody else and is left alone.
constexpr const char* const ScriptMark = "// Written by the cutscene editor of DarkRadiant.";

// The script of a level with all of its cutscenes.
std::string makeScript(const std::vector<Cutscene>& scenes);

// The function that plays a cutscene, for the "call" key of a trigger
std::string scriptFunction(const std::string& sceneName);

}
