// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "CutsceneEditor.h"

#include "ui/iusercontrol.h"
#include "wxutil/DockablePanel.h"

#include <functional>
#include <map>
#include <vector>

class wxButton;
class wxChoice;
class wxSizer;
class wxStaticText;

namespace cutscene
{

class TimelineView;

// The window of the cutscene editor: buttons above the timeline, and below it what is picked
class CutscenePanel final : public wxutil::DockablePanel
{
public:
    CutscenePanel(wxWindow* parent, CutsceneEditor& editor);
    ~CutscenePanel() override;

protected:
    void onPanelActivated() override;
    void onPanelDeactivated() override;

private:
    // The settings of one kind of thing. refresh puts the values into its controls.
    struct Page
    {
        wxPanel* panel = nullptr;
        std::vector<std::function<void()>> refresh;
    };

    using Item = std::function<void(Cutscene&, const Selection&)>;

    wxSizer* createTopRow();
    wxSizer* createAddRow();
    Page& createPage(Selection::Kind kind);
    void createScenePage();
    void createCameraPage();
    void createPointPage();
    void createClipPage();
    void createEventPage();

    // Controls of a page, each with how its value is read from the cutscene and written to it
    void addNumber(Page& page, const wxString& label, double min, double max, double step, int digits,
        const std::function<double()>& get, const std::function<void(double)>& set);
    void addSlider(Page& page, const wxString& label, int min, int max,
        const std::function<double()>& get, const std::function<void(double)>& set);
    wxChoice* addChoice(Page& page, const wxString& label, const std::vector<wxString>& options,
        const std::function<int()>& get, const std::function<void(int)>& set);
    void addCheck(Page& page, const wxString& label, const std::function<bool()>& get, const std::function<void(bool)>& set);
    wxButton* addButton(Page& page, const wxString& label, const std::function<void()>& action);
    void addTime(Page& page, const std::function<Time*(Cutscene&, const Selection&)>& time);

    // Changes the thing that is picked
    void changePicked(const std::string& command, const Item& change);

    void refresh();
    void refreshTime();

    CutsceneEditor& _editor;
    std::map<Selection::Kind, Page> _pages;

    TimelineView* _timeline = nullptr;
    wxPanel* _pageArea = nullptr;
    wxChoice* _sceneChoice = nullptr;
    wxButton* _playButton = nullptr;
    wxStaticText* _timeText = nullptr;
    wxStaticText* _message = nullptr;
    std::vector<wxWindow*> _needScene;  // work only with a cutscene

    sigc::connection _changed;
    sigc::connection _timeChanged;
};

constexpr const char* const PanelName = "CutsceneEditor";

class CutscenePanelCreator final : public ui::IUserControlCreator
{
public:
    explicit CutscenePanelCreator(CutsceneEditor& editor) : _editor(editor) {}

    std::string getControlName() override { return PanelName; }
    std::string getDisplayName() override;
    std::string getIcon() override { return "media-playback-start-ltr.png"; }
    wxWindow* createWidget(wxWindow* parent) override { return new CutscenePanel(parent, _editor); }

private:
    CutsceneEditor& _editor;
};

}
