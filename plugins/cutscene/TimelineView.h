// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "CutsceneEditor.h"

#include <wx/panel.h>

class wxDC;
class wxMenu;

namespace cutscene
{

// The timeline: a row for the camera, two for every actor, one for sounds and events.
// Everything on it is picked, moved and made with the mouse.
class TimelineView final : public wxPanel
{
public:
    TimelineView(wxWindow* parent, CutsceneEditor& editor);

    // All of the cutscene fits into the window again
    void showAll();

private:
    struct Row
    {
        enum class Kind { Camera, Moves, Anims, Events };

        Kind kind;
        int actor;
        int top;
        int height;
    };

    // What is under the mouse
    struct Hit
    {
        enum class Part { Nothing, Ruler, End, Item, ItemEnd, Row, Name };

        Part part = Part::Nothing;
        const Row* row = nullptr;
        Selection item;
    };

    void layoutRows();
    Hit hitTest(const wxPoint& at) const;

    double toTime(int x) const;
    int toX(double time) const;
    Time snapped(double time) const;
    double pixelsPerSecond() const;
    void zoom(double factor, int x);
    void clampScroll();

    void onPaint(wxPaintEvent&);
    void onLeftDown(wxMouseEvent&);
    void onLeftUp(wxMouseEvent&);
    void onDoubleClick(wxMouseEvent&);
    void onRightDown(wxMouseEvent&);
    void onMotion(wxMouseEvent&);
    void onWheel(wxMouseEvent&);
    void onCaptureLost();
    void endDrag();

    void drawRuler(wxDC& dc);
    void drawRow(wxDC& dc, const Row& row);
    void drawPoint(wxDC& dc, int x, int middle, Way move, bool picked, const wxColour& colour);
    void drawClips(wxDC& dc, const Row& row);
    void drawEvents(wxDC& dc, const Row& row);

    void showItemMenu(const Selection& item);
    void showRowMenu(const Row& row, Time time);
    void addTo(const Row& row, Time time);

    Time timeOf(const Cutscene& scene, const Selection& item) const;

    CutsceneEditor& _editor;
    std::vector<Row> _rows;

    double _zoom = 1;           // 1 = all of it fits
    double _firstTime = 0;      // at the left edge
    int _scrollY = 0;

    enum class Drag { Nothing, Playhead, Item, Repeats, Length, Pan };
    Drag _drag = Drag::Nothing;
    bool _dragMoved = false;
    wxPoint _dragStart;
    double _dragTime = 0;       // from the start of what is dragged to the mouse
    double _dragFirstTime = 0;
    Cutscene _dragScene;
    Selection _dragItem;
};

}
