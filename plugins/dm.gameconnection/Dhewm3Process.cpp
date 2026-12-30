// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "Dhewm3Process.h"

#include "i18n.h"
#include "igame.h"
#include "ui/imainframe.h"

#include <algorithm>
#include <wx/filedlg.h>
#include <wx/frame.h>
#include <wx/process.h>
#include <wx/utils.h>

#include "os/fs.h"
#include "os/path.h"
#include "registry/registry.h"
#include "string/case_conv.h"

namespace gameconn
{

namespace
{
#ifdef _WIN32
    constexpr const char* const DHEWM3_EXE_NAME = "dhewm3.exe";
#else
    constexpr const char* const DHEWM3_EXE_NAME = "dhewm3";
#endif
}

std::string getDhewm3ModName(const std::string& registryKey)
{
    auto name = registry::getValue<std::string>(registryKey);
    return string::to_lower_copy(name) == "base" ? std::string() : name;
}

std::string getDhewm3Executable(bool askUser)
{
    auto isFile = [](const std::string& path)
    {
        std::error_code error;
        return !path.empty() && fs::is_regular_file(fs::path(path), error);
    };

    auto path = registry::getValue<std::string>(RKEY_DHEWM3_EXECUTABLE);
    if (isFile(path)) return path;

    path = os::standardPathWithSlash(registry::getValue<std::string>(RKEY_ENGINE_PATH)) + DHEWM3_EXE_NAME;
    if (isFile(path)) return path;

    if (!askUser) return {};

    // The engine is often in the folder it was built in
    wxFileDialog dialog(GlobalMainFrame().getWxTopLevelWindow(), wxString(_("Where is the dhewm3 executable?")),
        wxString(), wxString(DHEWM3_EXE_NAME), wxString(wxFileSelectorDefaultWildcardStr), wxFD_OPEN | wxFD_FILE_MUST_EXIST);

    if (dialog.ShowModal() != wxID_OK) return {};

    path = os::standardPath(dialog.GetPath().ToStdString());
    registry::setValue(RKEY_DHEWM3_EXECUTABLE, path);
    return path;
}

long startDhewm3(const std::string& executable, const std::vector<std::string>& cvars, wxProcess* process)
{
    auto gamePath = os::standardPathWithSlash(registry::getValue<std::string>(RKEY_ENGINE_PATH));
    gamePath.pop_back();

    std::vector<std::wstring> arguments{ wxString(executable).ToStdWstring() };

    auto set = [&](const std::string& cvar, const std::string& value)
    {
        arguments.insert(arguments.end(), { L"+set", wxString(cvar).ToStdWstring(), wxString(value).ToStdWstring() });
    };

    for (std::size_t i = 0; i + 1 < cvars.size(); i += 2)
    {
        set(cvars[i], cvars[i + 1]);
    }

    set("com_launcher", "0"); // the game and mod are known already
    set("fs_basepath", gamePath);

    auto modName = getDhewm3ModName(RKEY_FS_GAME);
    auto modBaseName = getDhewm3ModName(RKEY_FS_GAME_BASE);

    if (!modName.empty()) set("fs_game", modName);
    if (!modBaseName.empty()) set("fs_game_base", modBaseName);

    std::vector<const wchar_t*> argv;
    for (const auto& argument : arguments) argv.push_back(argument.c_str());
    argv.push_back(nullptr);

    wxExecuteEnv env;
    env.cwd = wxString(fs::path(executable).parent_path().string()); // its DLLs are there

    // wxExecute returns -1 if the process was started by another way than wanted, which has no id
    return std::max(0L, wxExecute(argv.data(), wxEXEC_ASYNC, process, &env));
}

}
