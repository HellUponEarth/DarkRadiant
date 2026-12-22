// Code Modification - Doom WAD Import: this whole file is new.
#include "DoomWadDialog.h"

#include <fmt/format.h>

#include "i18n.h"
#include "ifiletypes.h"
#include "ui/imainframe.h"

#include "command/ExecutionFailure.h"
#include "os/file.h"
#include "registry/registry.h"
#include "string/convert.h"
#include "wxutil/FileChooser.h"
#include "wxutil/dialog/MessageBox.h"

namespace ui
{

namespace
{
    constexpr const char* const RKEY_LAST_WAD = "user/ui/doomWadConverter/lastWad";
}

DoomWadDialog::DoomWadDialog(const std::string& wadPath, const std::vector<std::string>& mapNames) :
    Dialog(_("Convert Doom WAD Map"), GlobalMainFrame().getWxTopLevelWindow()),
    _wadPath(wadPath)
{
    map::wad::ConversionSettings defaults;

    IDialog::ComboBoxOptions options(mapNames.begin(), mapNames.end());
    _map = addComboBox(_("Map:"), options);
    setElementValue(_map, mapNames.front());

    _scale = addSpinButton(_("Scale (1.5 fits the Doom 3 player):"), 0.5, 4, 0.25, 2);
    setElementValue(_scale, string::to_string(defaults.scale));

    _openDoors = addCheckbox(_("Open closed doorways"));
    setElementValue(_openDoors, defaults.openDoors ? "1" : "0");

    _steps = addCheckbox(_("Add steps where Doom's are too high"));
    setElementValue(_steps, defaults.addSteps ? "1" : "0");

    _grates = addCheckbox(_("Add see-through walls (grates, bars)"));
    setElementValue(_grates, defaults.addGrates ? "1" : "0");

    _playerStart = addCheckbox(_("Add a player start"));
    setElementValue(_playerStart, defaults.addPlayerStart ? "1" : "0");

    _previewLight = addCheckbox(_("Add an even preview light"));
    setElementValue(_previewLight, defaults.addPreviewLight ? "1" : "0");
}

map::wad::ConversionSettings DoomWadDialog::getSettings()
{
    map::wad::ConversionSettings settings;

    settings.wadPath = _wadPath;
    settings.mapName = getElementValue(_map);
    settings.scale = string::convert<double>(getElementValue(_scale), settings.scale);
    settings.openDoors = getElementValue(_openDoors) == "1";
    settings.addSteps = getElementValue(_steps) == "1";
    settings.addGrates = getElementValue(_grates) == "1";
    settings.addPlayerStart = getElementValue(_playerStart) == "1";
    settings.addPreviewLight = getElementValue(_previewLight) == "1";

    return settings;
}

void DoomWadDialog::Show(const cmd::ArgumentList& args)
{
    try
    {
        wxutil::FileChooser fileChooser(_("Select a Doom WAD file"), true, filetype::TYPE_DOOM_WAD, "wad");

        auto lastWad = registry::getValue<std::string>(RKEY_LAST_WAD);
        if (!lastWad.empty() && os::fileOrDirExists(lastWad))
        {
            fileChooser.setCurrentPath(lastWad);
        }

        auto wadPath = fileChooser.display();
        if (wadPath.empty()) return;

        auto mapNames = GlobalDoomWadConverter().getMapNames(wadPath);

        if (mapNames.empty())
        {
            throw cmd::ExecutionFailure(_("There are no maps in this WAD file."));
        }

        registry::setValue(RKEY_LAST_WAD, wadPath);

        DoomWadDialog dialog(wadPath, mapNames);
        if (dialog.run() != IDialog::RESULT_OK) return;

        auto settings = dialog.getSettings();
        auto mapPath = GlobalDoomWadConverter().getDefaultMapPath(settings.mapName);

        // Don't throw away the work on a map that was converted before
        if (os::fileOrDirExists(mapPath) &&
            wxutil::Messagebox::Show(_("Replace map?"),
                fmt::format(_("The file {0} exists already.\nReplace it with a new conversion? All changes made to it will be lost."), mapPath),
                IDialog::MESSAGE_ASK) != IDialog::RESULT_YES)
        {
            return;
        }

        GlobalDoomWadConverter().convertToFile(settings, mapPath);

        // The materials may be new
        GlobalCommandSystem().executeCommand("ReloadDecls");
        GlobalCommandSystem().executeCommand("OpenMap", mapPath);
    }
    catch (const std::runtime_error& ex)
    {
        throw cmd::ExecutionFailure(ex.what());
    }
}

} // namespace
// End of Code Modification - Doom WAD Import
