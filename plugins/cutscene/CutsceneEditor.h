// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "ActorHead.h"
#include "Cutscene.h"
#include "PathLines.h"

#include "imap.h"
#include "scene/EntityNode.h"

#include <functional>
#include <map>
#include <memory>
#include <set>
#include <sigc++/connection.h>
#include <sigc++/signal.h>
#include <wx/stopwatch.h>
#include <wx/timer.h>

namespace cutscene
{

// The cutscenes of the open map: reads and changes them, and plays one in the 3D view.
// The map is the only place where they are kept. CutscenePanel and TimelineView are the windows to this.
class CutsceneEditor final
{
public:
    using Change = std::function<void(Cutscene&, Selection&)>;

    CutsceneEditor();
    ~CutsceneEditor();

    // While open, the actors stand where the cutscene has them at the current time
    void open();
    void close();

    // ---- which cutscene ----

    std::vector<std::string> sceneNames() const;
    void chooseScene(const std::string& name);
    void createScene();
    void deleteScene();

    bool hasScene() const { return !_scene.name.empty(); }
    const Cutscene& scene() const { return _scene; }

    // ---- changing it ----

    // Changes the cutscene as one step of undo
    void change(const std::string& command, const Change& change);

    // Shows a change that is not final yet, such as during a drag. The next change() starts from the real one again.
    void preview(const Cutscene& draft);

    const Selection& selection() const { return _selection; }
    void select(const Selection& selection);

    /// Selects the figure in the views
    void selectActor(int index);
    void deleteSelected();

    void setCameraPointFromView();
    void addActorFromChooser(wxWindow* parent);
    void addClip(int actor, Time time, wxWindow* parent);
    void chooseClip(int actor, int clip, wxWindow* parent);
    void addEvent(Event::Type type, Time time, wxWindow* parent);
    std::string chooseSound(const std::string& current, wxWindow* parent);
    void removeActor(int actor);
    void setStart(Start start);

    // Size of the start box along its sides
    double startBoxSize() const;
    void setStartBoxSize(double size);
    void selectStartBox();

    // The name of an entity that is selected in the map, or nothing
    std::string selectedEntity() const;

    // ---- time ----

    double time() const { return _time; }
    void setTime(double time);

    // During a drag along the timeline the selected actor is not written to the map at every moment
    void setScrubbing(bool scrubbing);

    bool playing() const { return _playing; }
    void play();
    void pause();

    bool lookThroughCamera() const { return _lookThroughCamera; }
    void setLookThroughCamera(bool look);

    Time animLength(const Actor& actor, const AnimClip& clip) const;    // one time through
    Time clipEnd(const Actor& actor, std::size_t clip) const;

    // A sentence for the bottom of the window: what the last save wrote, or what went wrong
    const std::string& message() const { return _message; }

    sigc::signal<void>& signal_changed() { return _changed; }       // the cutscene, the selection or the message
    sigc::signal<void>& signal_timeChanged() { return _timeChanged; }

private:
    // The entity of an actor and how it was last seen, to notice when the user moves it
    struct ActorNode
    {
        std::weak_ptr<EntityNode> node;
        std::string origin;
        std::string angle;
        std::string anim;   // file that is applied to its model
        std::unique_ptr<ActorHead> head;
    };

    void onMapEvent(IMap::MapEvent event);
    void onTimer();
    void tick();

    void readScene(const EntityNodePtr& camera);
    void clearScene();
    void checkMap();        // did something in the map change?
    bool recordMoves();     // the user moved an actor: becomes a point of its way
    Vector3 strayed(const Actor& actor);
    void standForEditing(); // selected actors get their place written, so that a drag begins where they are seen
    void rememberPlaces();

    void writeKeys(Entity& entity, const Cutscene& scene);
    void syncActors(const Cutscene& before, const Cutscene& scene);
    void syncStartBox(const Cutscene& scene);
    void createStartBox(Cutscene& scene);

    void prepareForSave();
    void writeGameFiles();

    WatchPoints watchPoints(const Cutscene& scene) const;
    void showActors();
    void showActor(const Actor& actor);
    void restoreActor(ActorNode& actor);
    void restoreActors();
    void showCamera();
    void resetFieldOfView();
    void playEvents(double from, double to);
    void showLines();
    void redraw();

    EntityNodePtr actorNode(const std::string& name);

    Cutscene _scene;
    Keys _keys;
    std::weak_ptr<EntityNode> _camera;
    Selection _selection;
    std::map<std::string, ActorNode> _actorNodes;

    bool _open = false;
    bool _playing = false;
    bool _scrubbing = false;
    bool _lookThroughCamera = true;
    bool _undone = false;   // places in the map changed by undo or redo, not by the user's hand
    double _time = 0;
    double _playedFrom = 0;
    wxStopWatch _watch;
    wxTimer _timer;

    PathLines _lines;
    std::string _message;

    sigc::connection _mapEvents;
    sigc::connection _undoEvents;
    sigc::connection _redoEvents;
    sigc::signal<void> _changed;
    sigc::signal<void> _timeChanged;
};

}
