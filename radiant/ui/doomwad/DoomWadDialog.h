#pragma once

// Code Modification - Doom WAD Import: this whole file is new.
#include <string>
#include <vector>

#include "icommandsystem.h"
#include "idoomwad.h"
#include "wxutil/dialog/Dialog.h"

namespace ui
{

// Asks which map of a Doom WAD should be converted and how
class DoomWadDialog :
    public wxutil::Dialog
{
private:
    std::string _wadPath;

    IDialog::Handle _map;
    IDialog::Handle _scale;
    IDialog::Handle _openDoors;
    IDialog::Handle _steps;
    IDialog::Handle _grates;
    IDialog::Handle _playerStart;
    IDialog::Handle _previewLight;

public:
    DoomWadDialog(const std::string& wadPath, const std::vector<std::string>& mapNames);

    map::wad::ConversionSettings getSettings();

    // Lets the user pick a WAD and a map, converts it and opens the result
    static void Show(const cmd::ArgumentList& args);
};

} // namespace
// End of Code Modification - Doom WAD Import
