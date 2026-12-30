// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <string>
#include <vector>

class wxProcess;

namespace gameconn
{

constexpr const char* const RKEY_DHEWM3_EXECUTABLE = "user/ui/gameConnection/dhewm3Executable";

// Returns an empty string if it isn't known where the executable is.
// With askUser the user can select it, which returns an empty string if they cancelled.
std::string getDhewm3Executable(bool askUser);

// The name of the mod folder in this registry key like the game knows it, empty for the base game
std::string getDhewm3ModName(const std::string& registryKey);

// Starts dhewm3 with the current game and mod. The arguments are console variables and their values.
// Returns the process id, or 0 if it couldn't be started. The process object is optional, see wxExecute.
long startDhewm3(const std::string& executable, const std::vector<std::string>& cvars, wxProcess* process = nullptr);

}
