// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "MapTools.h"
#include "Server.h"

#include "icameraview.h"
#include "icommandsystem.h"
#include "ieclass.h"
#include "ientity.h"
#include "igame.h"
#include "igl.h"
#include "imap.h"
#include "imodule.h"
#include "ipreferencesystem.h"
#include "irender.h"
#include "iscenegraph.h"
#include "iselection.h"
#include "ishaders.h"

#include "i18n.h"
#include "itextstream.h"
#include "registry/registry.h"

namespace claude
{

namespace
{
    constexpr const char* const RKEY_CLAUDE_ENABLED = "user/ui/claude/allowConnection";
}

// Lets Claude look at the open map and change it. Server has the connection, MapTools what it can do.
// connector/ holds the other half: the MCP server that Claude starts, which passes everything on to here.
class ClaudeModule : public RegisterableModule
{
public:
    std::string getName() const override { return "ClaudeConnection"; }

    StringSet getDependencies() const override
    {
        return { MODULE_CAMERA_MANAGER, MODULE_COMMANDSYSTEM, MODULE_ECLASSMANAGER, MODULE_ENTITY, MODULE_GAMEMANAGER,
            MODULE_MAP, MODULE_PREFERENCESYSTEM, MODULE_RENDERSYSTEM, MODULE_SCENEGRAPH, MODULE_SELECTIONSYSTEM,
            MODULE_SHADERSYSTEM, MODULE_SHARED_GL_CONTEXT, MODULE_XMLREGISTRY };
    }

    void initialiseModule(const IApplicationContext& ctx) override
    {
        _tools = std::make_unique<MapTools>(ctx.getSettingsPath() + "claude_backups/");
        _server = std::make_unique<Server>(ctx.getSettingsPath() + "claude_connection.json",
            [this](const std::string& tool, const Json& args) { return _tools->run(tool, args); });

        registry::setDefault(RKEY_CLAUDE_ENABLED, true);
        GlobalPreferenceSystem().getPage(_("Settings/Claude")).appendCheckBox(
            _("Let Claude on this computer see and change the open map"), RKEY_CLAUDE_ENABLED);

        _settingChanged = registry::connect(RKEY_CLAUDE_ENABLED, sigc::mem_fun(this, &ClaudeModule::applySetting));
        applySetting();
    }

    void shutdownModule() override
    {
        _settingChanged.disconnect();
        _server.reset();
        _tools.reset();
    }

private:
    void applySetting()
    {
        if (registry::getValue<bool>(RKEY_CLAUDE_ENABLED)) _server->start();
        else _server->stop();
    }

    std::unique_ptr<MapTools> _tools;
    std::unique_ptr<Server> _server;
    sigc::connection _settingChanged;
};

}

extern "C" void DARKRADIANT_DLLEXPORT RegisterModule(IModuleRegistry& registry)
{
    module::performDefaultInitialisation(registry);
    registry.registerModule(std::make_shared<claude::ClaudeModule>());
}
