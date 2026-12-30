// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "CutscenePanel.h"
#include "TimelineView.h"

#include "i18n.h"
#include "wxutil/dialog/MessageBox.h"

#include <fmt/format.h>
#include <wx/button.h>
#include <wx/checkbox.h>
#include <wx/choice.h>
#include <wx/sizer.h>
#include <wx/settings.h>
#include <wx/slider.h>
#include <wx/spinctrl.h>
#include <wx/stattext.h>
#include <wx/tglbtn.h>
#include <wx/wrapsizer.h>

#include <algorithm>
#include <cmath>

namespace cutscene
{

namespace
{

constexpr int Gap = 6;
constexpr int PageHeight = 88;

wxString timeText(double time) { return fmt::format("{:.2f} s", time / 1000); }

std::vector<wxString> moveNames(bool camera)
{
    return { _("Pass through smoothly"), _("Slow down and stop here"), _("Straight on from here"),
        camera ? _("Cut: a new shot begins here") : _("Is suddenly here") };
}

}

std::string CutscenePanelCreator::getDisplayName() { return _("Cutscene Editor"); }

CutscenePanel::CutscenePanel(wxWindow* parent, CutsceneEditor& editor) :
    DockablePanel(parent),
    _editor(editor)
{
    _timeline = new TimelineView(this, editor);
    _message = new wxStaticText(this, wxID_ANY, "");

    _pageArea = new wxPanel(this);
    _pageArea->SetSizer(new wxBoxSizer(wxVERTICAL));

    // Two rows of controls. A wrapping sizer by itself asks for the height of one control per row,
    // which leaves nothing to the timeline.
    _pageArea->SetMinSize(wxSize(-1, PageHeight));

    createScenePage();
    createCameraPage();
    createPointPage();
    createClipPage();
    createEventPage();

    auto* sizer = new wxBoxSizer(wxVERTICAL);
    sizer->Add(createTopRow(), 0, wxEXPAND | wxALL, Gap);
    sizer->Add(_timeline, 1, wxEXPAND);
    sizer->Add(createAddRow(), 0, wxEXPAND | wxALL, Gap);
    sizer->Add(_pageArea, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, Gap);
    sizer->Add(_message, 0, wxEXPAND | wxLEFT | wxRIGHT | wxBOTTOM, Gap);
    SetSizer(sizer);

    _changed = _editor.signal_changed().connect(sigc::mem_fun(this, &CutscenePanel::refresh));
    _timeChanged = _editor.signal_timeChanged().connect(sigc::mem_fun(this, &CutscenePanel::refreshTime));
    refresh();
}

CutscenePanel::~CutscenePanel()
{
    _changed.disconnect();
    _timeChanged.disconnect();
    _editor.close();
}

void CutscenePanel::onPanelActivated() { _editor.open(); }
void CutscenePanel::onPanelDeactivated() { _editor.close(); }

wxSizer* CutscenePanel::createTopRow()
{
    auto* row = new wxBoxSizer(wxHORIZONTAL);
    const auto flags = wxSizerFlags().CenterVertical().Border(wxRIGHT, Gap);

    _sceneChoice = new wxChoice(this, wxID_ANY);
    _sceneChoice->SetMinSize(wxSize(170, -1));
    _sceneChoice->Bind(wxEVT_CHOICE, [this](wxCommandEvent&)
    {
        _editor.chooseScene(_sceneChoice->GetStringSelection().ToStdString());
        _timeline->showAll();
    });
    row->Add(_sceneChoice, flags);

    const auto button = [&](const wxString& label, const wxString& help, bool needsScene, const std::function<void()>& action)
    {
        auto* added = new wxButton(this, wxID_ANY, label, wxDefaultPosition, wxDefaultSize, wxBU_EXACTFIT);
        added->SetToolTip(help);
        added->Bind(wxEVT_BUTTON, [action](wxCommandEvent&) { action(); });
        if (needsScene) _needScene.push_back(added);
        row->Add(added, flags);
        return added;
    };

    button(_("New cutscene"), _("Begins with what the 3D view shows now"), false, [this]()
    {
        _editor.createScene();
        _timeline->showAll();
    });

    button(_("Delete"), _("Removes the cutscene with its actors"), true, [this]()
    {
        const auto question = fmt::format(_("Delete {0} and its actors? Undo brings them back."), _editor.scene().name);
        wxutil::Messagebox box(_("Delete cutscene"), question, ui::IDialog::MESSAGE_ASK, this);
        if (box.run() == ui::IDialog::RESULT_YES) _editor.deleteScene();
    });

    row->AddStretchSpacer();

    button("|<", _("To the beginning"), true, [this]() { _editor.setTime(0); });

    _playButton = button(_("Play"), _("Plays the cutscene in the 3D view (space bar)"), true, [this]()
    {
        _editor.playing() ? _editor.pause() : _editor.play();
    });
    _playButton->SetMinSize(wxSize(90, -1));

    _timeText = new wxStaticText(this, wxID_ANY, "00.00 s / 000.00 s", wxDefaultPosition, wxDefaultSize, wxST_NO_AUTORESIZE);
    row->Add(_timeText, flags);

    row->AddStretchSpacer();

    auto* look = new wxCheckBox(this, wxID_ANY, _("Look through the camera"));
    look->SetToolTip(_("Off: watch from where you are, and see the ways of the camera and the actors"));
    look->SetValue(_editor.lookThroughCamera());
    look->Bind(wxEVT_CHECKBOX, [this](wxCommandEvent& ev) { _editor.setLookThroughCamera(ev.IsChecked()); });
    row->Add(look, flags);

    button(_("Show all"), _("Fits the whole cutscene into the window. The mouse wheel zooms."), true, [this]() { _timeline->showAll(); });

    return row;
}

wxSizer* CutscenePanel::createAddRow()
{
    auto* row = new wxBoxSizer(wxHORIZONTAL);

    const auto button = [&](const wxString& label, const wxString& help, const std::function<void()>& action)
    {
        auto* added = new wxButton(this, wxID_ANY, label);
        added->SetToolTip(help);
        added->Bind(wxEVT_BUTTON, [action](wxCommandEvent&) { action(); });
        _needScene.push_back(added);
        row->Add(added, wxSizerFlags().CenterVertical().Border(wxRIGHT, Gap));
    };

    button(_("Set camera from the 3D view"), _("The camera is here at this time. Changes the point if there already is one."),
        [this]() { _editor.setCameraPointFromView(); });

    button(_("Add actor..."), _("Choose a figure and what it does. It stands in front of you, move it in the map like anything else."),
        [this]() { _editor.addActorFromChooser(this); });

    button(_("Add sound..."), _("If an entity is selected in the map, the sound comes from there"),
        [this]() { _editor.addEvent(Event::Type::Sound, static_cast<Time>(_editor.time()), this); });

    auto* hint = new wxStaticText(this, wxID_ANY, _("Right-click a row for more. Drag to change times."));
    hint->SetForegroundColour(wxSystemSettings::GetColour(wxSYS_COLOUR_GRAYTEXT));
    row->Add(hint, wxSizerFlags().CenterVertical().Border(wxLEFT, Gap));

    return row;
}

// ---- pages ----

CutscenePanel::Page& CutscenePanel::createPage(Selection::Kind kind)
{
    auto& page = _pages[kind];
    page.panel = new wxPanel(_pageArea);
    page.panel->SetSizer(new wxWrapSizer(wxHORIZONTAL, wxWRAPSIZER_DEFAULT_FLAGS));
    _pageArea->GetSizer()->Add(page.panel, 0, wxEXPAND);
    page.panel->Hide();
    return page;
}

namespace
{

// A label and its control stay together when the row is broken into two
void addLabelled(wxPanel* panel, const wxString& label, wxWindow* control)
{
    auto* pair = new wxBoxSizer(wxHORIZONTAL);
    if (!label.empty()) pair->Add(new wxStaticText(panel, wxID_ANY, label), wxSizerFlags().CenterVertical().Border(wxRIGHT, 4));
    pair->Add(control, wxSizerFlags().CenterVertical());
    panel->GetSizer()->Add(pair, wxSizerFlags().CenterVertical().Border(wxRIGHT | wxBOTTOM, 10));
}

}

void CutscenePanel::addNumber(Page& page, const wxString& label, double min, double max, double step, int digits,
    const std::function<double()>& get, const std::function<void(double)>& set)
{
    auto* control = new wxSpinCtrlDouble(page.panel, wxID_ANY, "", wxDefaultPosition, wxDefaultSize, wxSP_ARROW_KEYS, min, max, min, step);
    control->SetDigits(digits);
    control->Bind(wxEVT_SPINCTRLDOUBLE, [set](wxSpinDoubleEvent& ev) { set(ev.GetValue()); });
    addLabelled(page.panel, label, control);

    page.refresh.push_back([=]()
    {
        const double value = get();
        if (std::abs(control->GetValue() - value) > 0.0005) control->SetValue(value);
    });
}

void CutscenePanel::addSlider(Page& page, const wxString& label, int min, int max,
    const std::function<double()>& get, const std::function<void(double)>& set)
{
    auto* control = new wxSlider(page.panel, wxID_ANY, min, min, max, wxDefaultPosition, wxSize(170, -1));
    auto* value = new wxStaticText(page.panel, wxID_ANY, "0000");

    // The number follows at once, the map is changed when the slider is let go
    control->Bind(wxEVT_SLIDER, [=](wxCommandEvent&) { value->SetLabel(std::to_string(control->GetValue())); });
    control->Bind(wxEVT_SCROLL_CHANGED, [=](wxScrollEvent&) { set(control->GetValue()); });

    addLabelled(page.panel, label, control);
    addLabelled(page.panel, "", value);

    page.refresh.push_back([=]()
    {
        const int shown = static_cast<int>(std::lround(get()));
        if (control->GetValue() != shown) control->SetValue(shown);
        value->SetLabel(std::to_string(shown));
    });
}

wxChoice* CutscenePanel::addChoice(Page& page, const wxString& label, const std::vector<wxString>& options,
    const std::function<int()>& get, const std::function<void(int)>& set)
{
    auto* control = new wxChoice(page.panel, wxID_ANY);
    for (const auto& option : options) control->Append(option);
    control->Bind(wxEVT_CHOICE, [=](wxCommandEvent&) { set(control->GetSelection()); });
    addLabelled(page.panel, label, control);
    page.refresh.push_back([=]() { control->SetSelection(get()); });
    return control;
}

void CutscenePanel::addCheck(Page& page, const wxString& label, const std::function<bool()>& get, const std::function<void(bool)>& set)
{
    auto* control = new wxCheckBox(page.panel, wxID_ANY, label);
    control->Bind(wxEVT_CHECKBOX, [set](wxCommandEvent& ev) { set(ev.IsChecked()); });
    addLabelled(page.panel, "", control);
    page.refresh.push_back([=]() { control->SetValue(get()); });
}

wxButton* CutscenePanel::addButton(Page& page, const wxString& label, const std::function<void()>& action)
{
    auto* control = new wxButton(page.panel, wxID_ANY, label);
    control->Bind(wxEVT_BUTTON, [action](wxCommandEvent&) { action(); });
    addLabelled(page.panel, "", control);
    return control;
}

void CutscenePanel::changePicked(const std::string& command, const Item& change)
{
    _editor.change(command, [&](Cutscene& scene, Selection& picked) { if (scene.has(picked)) change(scene, picked); });
}

void CutscenePanel::addTime(Page& page, const std::function<Time*(Cutscene&, const Selection&)>& time)
{
    addNumber(page, _("Time"), 0, 600, 0.1, 2,
        [=]()
        {
            auto scene = _editor.scene();
            return *time(scene, _editor.selection()) / 1000.0;
        },
        [=](double value)
        {
            const auto wanted = static_cast<Time>(std::lround(value * 1000));
            changePicked("setCutsceneTime", [&](Cutscene& scene, const Selection& picked) { *time(scene, picked) = wanted; });
        });
}

void CutscenePanel::createScenePage()
{
    auto& page = createPage(Selection::Kind::Nothing);

    addChoice(page, _("Starts"), { _("when something calls it"), _("when the player walks into the start box"), _("when the level begins") },
        [this]() { return static_cast<int>(_editor.scene().start); },
        [this](int start) { _editor.setStart(static_cast<Start>(start)); });

    auto* find = addButton(page, _("Select the start box"), [this]() { _editor.selectStartBox(); });
    find->SetToolTip(_("Then move it in the map like anything else"));
    page.refresh.push_back([=]() { find->Enable(_editor.scene().start == Start::Area); });

    addSlider(page, _("Box size"), 32, 1024, [this]() { return _editor.startBoxSize(); },
        [this](double size) { _editor.setStartBoxSize(size); });

    addCheck(page, _("Only once"), [this]() { return _editor.scene().once; },
        [this](bool once) { _editor.change("setCutsceneOnce", [&](Cutscene& scene, Selection&) { scene.once = once; }); });

    addCheck(page, _("Remove monsters that are fighting"), [this]() { return _editor.scene().removeMonsters; },
        [this](bool remove) { _editor.change("setCutsceneMonsters", [&](Cutscene& scene, Selection&) { scene.removeMonsters = remove; }); });

    addNumber(page, _("Length"), 0.5, 600, 0.5, 1, [this]() { return _editor.scene().length / 1000.0; },
        [this](double length) { _editor.change("setCutsceneLength", [&](Cutscene& scene, Selection&)
            { scene.length = static_cast<Time>(std::lround(length * 1000)); }); });
}

void CutscenePanel::createCameraPage()
{
    auto& page = createPage(Selection::Kind::Camera);
    const auto point = [this]() -> const CameraPoint& { return _editor.scene().camera[_editor.selection().index]; };

    addTime(page, [](Cutscene& scene, const Selection& picked) { return &scene.camera[picked.index].time; });

    addChoice(page, _("Camera"), moveNames(true), [=]() { return static_cast<int>(point().move); }, [this](int move)
    {
        changePicked("setCutsceneMove", [&](Cutscene& scene, const Selection& picked) { scene.camera[picked.index].move = static_cast<Way>(move); });
    });

    // Free, one of the actors, or whatever is watched already
    auto* watch = addChoice(page, _("Looks at"), {}, []() { return 0; }, [](int) {});
    page.refresh.push_back([=]()
    {
        std::vector<wxString> names { _("where it was set") };
        for (const auto& actor : _editor.scene().actors) names.push_back(actor.entity);

        const wxString watched = point().watch;
        if (!watched.empty() && std::find(names.begin(), names.end(), watched) == names.end()) names.push_back(watched);

        watch->Set(names);
        watch->SetSelection(watched.empty() ? 0 : watch->FindString(watched, true));
    });
    watch->Bind(wxEVT_CHOICE, [=](wxCommandEvent&)
    {
        const auto name = watch->GetSelection() == 0 ? std::string() : watch->GetStringSelection().ToStdString();
        changePicked("setCutsceneWatch", [&](Cutscene& scene, const Selection& picked) { scene.camera[picked.index].watch = name; });
    });

    auto* selected = addButton(page, _("Look at the selected entity"), [this]()
    {
        const auto name = _editor.selectedEntity();
        if (name.empty()) return;
        changePicked("setCutsceneWatch", [&](Cutscene& scene, const Selection& picked) { scene.camera[picked.index].watch = name; });
    });
    selected->SetToolTip(_("Select something in the map first"));

    addSlider(page, _("Zoom (field of view)"), 10, 130, [=]() { return point().fov; }, [this](double fov)
    {
        changePicked("setCutsceneFov", [&](Cutscene& scene, const Selection& picked) { scene.camera[picked.index].fov = fov; });
    });

    addButton(page, _("Delete"), [this]() { _editor.deleteSelected(); });
}

void CutscenePanel::createPointPage()
{
    auto& page = createPage(Selection::Kind::Point);
    const auto actor = [this]() -> const Actor& { return _editor.scene().actors[_editor.selection().actor]; };
    const auto point = [=]() -> const ActorPoint& { return actor().points[_editor.selection().index]; };

    addTime(page, [](Cutscene& scene, const Selection& picked) { return &scene.actors[picked.actor].points[picked.index].time; });

    addChoice(page, _("Actor"), moveNames(false), [=]() { return static_cast<int>(point().move); }, [this](int move)
    {
        changePicked("setCutsceneMove", [&](Cutscene& scene, const Selection& picked)
            { scene.actors[picked.actor].points[picked.index].move = static_cast<Way>(move); });
    });

    addCheck(page, _("Looks where it walks"), [=]() { return point().faceAhead; }, [this](bool ahead)
    {
        changePicked("setCutsceneFacing", [&](Cutscene& scene, const Selection& picked)
        {
            auto& changed = scene.actors[picked.actor].points[picked.index];
            if (!ahead) changed.yaw = poseAt(scene.actors[picked.actor], changed.time).yaw;
            changed.faceAhead = ahead;
        });
    });

    addCheck(page, _("There only during the cutscene"), [=]() { return actor().onlyInCutscene; }, [this](bool only)
    {
        changePicked("setCutsceneActorStays", [&](Cutscene& scene, const Selection& picked) { scene.actors[picked.actor].onlyInCutscene = only; });
    });

    addButton(page, _("Delete"), [this]() { _editor.deleteSelected(); });
}

void CutscenePanel::createClipPage()
{
    auto& page = createPage(Selection::Kind::Clip);
    const auto clip = [this]() -> const AnimClip&
    {
        const auto& picked = _editor.selection();
        return _editor.scene().actors[picked.actor].clips[picked.index];
    };

    addTime(page, [](Cutscene& scene, const Selection& picked) { return &scene.actors[picked.actor].clips[picked.index].time; });

    auto* choose = addButton(page, "", [this]() { _editor.chooseClip(_editor.selection().actor, _editor.selection().index, this); });
    choose->SetToolTip(_("Choose another animation"));
    page.refresh.push_back([=]() { choose->SetLabel(clip().anim + "..."); choose->SetMinSize(choose->GetBestSize()); });

    addCheck(page, _("Again and again until the next one"), [=]() { return clip().repeats == AnimClip::UntilNext; }, [this](bool endless)
    {
        changePicked("setCutsceneRepeats", [&](Cutscene& scene, const Selection& picked)
            { scene.actors[picked.actor].clips[picked.index].repeats = endless ? AnimClip::UntilNext : 1; });
    });

    addNumber(page, _("Times"), 1, 1000, 1, 0, [=]() { return std::max(1, clip().repeats); }, [this](double times)
    {
        changePicked("setCutsceneRepeats", [&](Cutscene& scene, const Selection& picked)
            { scene.actors[picked.actor].clips[picked.index].repeats = static_cast<int>(times); });
    });

    addButton(page, _("Delete"), [this]() { _editor.deleteSelected(); });
}

void CutscenePanel::createEventPage()
{
    auto& page = createPage(Selection::Kind::Event);
    const auto event = [this]() -> const Event& { return _editor.scene().events[_editor.selection().index]; };
    const auto hasSound = [=]() { return event().type == Event::Type::Sound || event().type == Event::Type::Music; };
    const auto isFade = [=]() { return event().type == Event::Type::FadeIn || event().type == Event::Type::FadeOut; };

    addTime(page, [](Cutscene& scene, const Selection& picked) { return &scene.events[picked.index].time; });

    addChoice(page, _("What"), { _("Trigger"), _("Show"), _("Hide"), _("Sound"), _("Music"), _("Fade to black"), _("Fade in from black") },
        [=]() { return static_cast<int>(event().type); }, [this](int type)
    {
        changePicked("setCutsceneEvent", [&](Cutscene& scene, const Selection& picked) { scene.events[picked.index].type = static_cast<Event::Type>(type); });
    });

    auto* who = addButton(page, "", [this]()
    {
        const auto name = _editor.selectedEntity();
        changePicked("setCutsceneEvent", [&](Cutscene& scene, const Selection& picked) { scene.events[picked.index].entity = name; });
    });
    who->SetToolTip(_("Select an entity in the map and press this"));
    page.refresh.push_back([=]()
    {
        const auto& name = event().entity;
        who->SetLabel(name.empty() ? _("Use the selected entity") : wxString(_("Entity: ")) + name);
        who->SetMinSize(who->GetBestSize());
        who->Enable(!isFade() && event().type != Event::Type::Music);
    });

    auto* sound = addButton(page, "", [=]()
    {
        const auto name = _editor.chooseSound(event().sound, this);
        if (name.empty()) return;
        changePicked("setCutsceneSound", [&](Cutscene& scene, const Selection& picked) { scene.events[picked.index].sound = name; });
    });
    page.refresh.push_back([=]()
    {
        sound->SetLabel(event().sound.empty() ? wxString(_("Choose a sound...")) : event().sound + "...");
        sound->SetMinSize(sound->GetBestSize());
        sound->Enable(hasSound());
    });

    addNumber(page, _("Fade takes"), 0, 30, 0.25, 2, [=]() { return event().length / 1000.0; }, [this](double length)
    {
        changePicked("setCutsceneFade", [&](Cutscene& scene, const Selection& picked)
            { scene.events[picked.index].length = static_cast<Time>(std::lround(length * 1000)); });
    });

    addButton(page, _("Delete"), [this]() { _editor.deleteSelected(); });
}

// ---- showing ----

void CutscenePanel::refresh()
{
    const bool hasScene = _editor.hasScene();

    wxArrayString names;
    for (const auto& name : _editor.sceneNames()) names.Add(name);
    if (_sceneChoice->GetStrings() != names) _sceneChoice->Set(names);
    _sceneChoice->SetStringSelection(_editor.scene().name);
    _sceneChoice->Enable(!names.empty());

    for (auto* window : _needScene) window->Enable(hasScene);

    _playButton->SetLabel(_editor.playing() ? _("Pause") : _("Play"));

    const auto kind = _editor.scene().has(_editor.selection()) ? _editor.selection().kind : Selection::Kind::Nothing;
    for (auto& [each, page] : _pages)
    {
        page.panel->Show(hasScene && each == kind);
        if (!page.panel->IsShown()) continue;
        for (const auto& refreshControl : page.refresh) refreshControl();
        page.panel->Layout();
    }

    if (_message->GetLabel() != _editor.message()) _message->SetLabel(_editor.message());

    Layout();
    refreshTime();
}

void CutscenePanel::refreshTime()
{
    _timeText->SetLabel(timeText(_editor.time()) + " / " + timeText(_editor.scene().length));
    _timeline->Refresh();
}

}
