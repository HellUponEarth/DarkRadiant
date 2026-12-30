// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "CutsceneEditor.h"
#include "CutscenePanel.h"

#include "icameraview.h"
#include "icommandsystem.h"
#include "ieclass.h"
#include "ientity.h"
#include "imd5anim.h"
#include "imodule.h"
#include "irender.h"
#include "iscenegraph.h"
#include "iselection.h"
#include "isound.h"
#include "ui/idialogmanager.h"
#include "ui/imainframe.h"
#include "ui/imenumanager.h"
#include "ui/iuserinterface.h"

#include "i18n.h"

namespace cutscene
{

// Cutscenes on a timeline. Cutscene is what one is made of, GameFiles writes it for the game,
// CutsceneEditor joins it to the open map, CutscenePanel and TimelineView are the window.
class CutsceneModule final : public RegisterableModule
{
public:
    std::string getName() const override { return "CutsceneEditor"; }

    StringSet getDependencies() const override
    {
        return { MODULE_CAMERA_MANAGER, MODULE_COMMANDSYSTEM, MODULE_DIALOGMANAGER, MODULE_ECLASSMANAGER, MODULE_ENTITY,
            MODULE_MAINFRAME, MODULE_MAP, MODULE_MENUMANAGER, MODULE_RENDERSYSTEM, MODULE_SCENEGRAPH, MODULE_SELECTIONSYSTEM,
            MODULE_SOUNDMANAGER, MODULE_USERINTERFACE, md5::MODULE_ANIMATIONCACHE };
    }

    void initialiseModule(const IApplicationContext&) override
    {
        _editor = std::make_unique<CutsceneEditor>();
        GlobalUserInterface().registerControl(std::make_shared<CutscenePanelCreator>(*_editor));

        GlobalMainFrame().signal_MainFrameConstructed().connect([]()
        {
            GlobalMainFrame().addControl(PanelName, IMainFrame::ControlSettings::bottom(1120, 400));
        });

        GlobalMenuManager().add("main/map", "CutsceneEditorPanel", ui::menu::ItemType::Item, _("Cutscene Editor..."),
            "media-playback-start-ltr.png", std::string(ui::TOGGLE_CONTROL_STATEMENT_PREFIX) + PanelName);
    }

    void shutdownModule() override
    {
        GlobalUserInterface().unregisterControl(PanelName);
        _editor.reset();
    }

private:
    std::unique_ptr<CutsceneEditor> _editor;
};

}

extern "C" void DARKRADIANT_DLLEXPORT RegisterModule(IModuleRegistry& registry)
{
    module::performDefaultInitialisation(registry);
    registry.registerModule(std::make_shared<cutscene::CutsceneModule>());
}
