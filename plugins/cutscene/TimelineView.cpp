// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "TimelineView.h"

#include "i18n.h"
#include "string/case_conv.h"

#include <fmt/format.h>
#include <wx/control.h>
#include <wx/dcbuffer.h>
#include <wx/menu.h>

#include <algorithm>
#include <cmath>

namespace cutscene
{

namespace
{

const wxColour Background(38, 40, 44);
const wxColour RowColour(48, 51, 56);
const wxColour RowColourOther(43, 46, 51);
const wxColour NameColour(56, 60, 66);
const wxColour Grid(64, 68, 75);
const wxColour TextColour(222, 224, 228);
const wxColour FaintText(150, 154, 162);
const wxColour CameraColour(255, 204, 64);
const wxColour ActorColour(90, 200, 255);
const wxColour ClipColour(62, 110, 146);
const wxColour ClipPicked(98, 160, 205);
const wxColour EventColour(126, 214, 130);
const wxColour FadeColour(16, 16, 18);
const wxColour PlayheadColour(255, 82, 82);

constexpr int NameWidth = 170;
constexpr int RulerHeight = 28;
constexpr int RowHeight = 32;
constexpr int EndGap = 40;      // room behind the end, to take hold of it
constexpr int PointSize = 7;
constexpr int GrabDistance = 9;

double secondsBetweenLines(double pixelsPerSecond)
{
    for (double step : { 0.1, 0.25, 0.5, 1.0, 2.0, 5.0, 10.0, 30.0, 60.0 })
    {
        if (step * pixelsPerSecond >= 64) return step;
    }
    return 300;
}

// Without the folders in front, a row is only so long
wxString shortName(const std::string& name)
{
    const auto slash = name.find_last_of('/');
    return slash == std::string::npos ? name : name.substr(slash + 1);
}

wxString eventText(const Event& event)
{
    const wxString entity = event.entity.empty() ? wxString("?") : wxString(event.entity);

    switch (event.type)
    {
    case Event::Type::Trigger: return _("Trigger ") + entity;
    case Event::Type::Show: return _("Show ") + entity;
    case Event::Type::Hide: return _("Hide ") + entity;
    case Event::Type::Sound:
    case Event::Type::Music: return shortName(event.sound);
    case Event::Type::FadeOut: return _("Fade to black");
    case Event::Type::FadeIn: return _("Fade in");
    }
    return {};
}

}

TimelineView::TimelineView(wxWindow* parent, CutsceneEditor& editor) :
    wxPanel(parent, wxID_ANY, wxDefaultPosition, wxDefaultSize, wxWANTS_CHARS),
    _editor(editor)
{
    SetBackgroundStyle(wxBG_STYLE_PAINT);
    SetMinSize(wxSize(400, RulerHeight + RowHeight * 4));

    Bind(wxEVT_PAINT, &TimelineView::onPaint, this);
    Bind(wxEVT_SIZE, [this](wxSizeEvent& ev) { clampScroll(); Refresh(); ev.Skip(); });
    Bind(wxEVT_LEFT_DOWN, &TimelineView::onLeftDown, this);
    Bind(wxEVT_LEFT_UP, &TimelineView::onLeftUp, this);
    Bind(wxEVT_LEFT_DCLICK, &TimelineView::onDoubleClick, this);
    Bind(wxEVT_RIGHT_DOWN, &TimelineView::onRightDown, this);
    Bind(wxEVT_MOTION, &TimelineView::onMotion, this);
    Bind(wxEVT_MOUSEWHEEL, &TimelineView::onWheel, this);
    Bind(wxEVT_MOUSE_CAPTURE_LOST, [this](wxMouseCaptureLostEvent&) { onCaptureLost(); });

    Bind(wxEVT_MIDDLE_DOWN, [this](wxMouseEvent& ev)
    {
        if (_drag != Drag::Nothing) return;
        _drag = Drag::Pan;
        _dragStart = ev.GetPosition();
        _dragFirstTime = _firstTime;
        CaptureMouse();
    });
    Bind(wxEVT_MIDDLE_UP, [this](wxMouseEvent&) { if (_drag == Drag::Pan) endDrag(); });

    Bind(wxEVT_KEY_DOWN, [this](wxKeyEvent& ev)
    {
        if (ev.GetKeyCode() == WXK_SPACE) _editor.playing() ? _editor.pause() : _editor.play();
        else if (ev.GetKeyCode() == WXK_DELETE) _editor.deleteSelected();
        else ev.Skip();
    });
}

void TimelineView::showAll()
{
    _zoom = 1;
    _firstTime = 0;
    _scrollY = 0;
    Refresh();
}

// ---- time and place ----

double TimelineView::pixelsPerSecond() const
{
    const double length = std::max(100, _editor.scene().length) / 1000.0;
    return std::max(1.0, (GetClientSize().x - NameWidth - EndGap) / length) * _zoom;
}

double TimelineView::toTime(int x) const { return _firstTime + (x - NameWidth) * 1000.0 / pixelsPerSecond(); }
int TimelineView::toX(double time) const { return NameWidth + static_cast<int>(std::lround((time - _firstTime) * pixelsPerSecond() / 1000)); }

Time TimelineView::snapped(double time) const
{
    // Finer when zoomed in; with Shift held exactly where the mouse is
    const double step = wxGetKeyState(WXK_SHIFT) ? 1 : pixelsPerSecond() > 200 ? 50 : 100;
    return std::clamp(static_cast<Time>(std::lround(time / step) * step), 0, _editor.scene().length);
}

void TimelineView::zoom(double factor, int x)
{
    const double at = toTime(x);
    _zoom = std::clamp(_zoom * factor, 1.0, 60.0);
    _firstTime = at - (x - NameWidth) * 1000.0 / pixelsPerSecond();
    clampScroll();
    Refresh();
}

void TimelineView::clampScroll()
{
    const double visible = (GetClientSize().x - NameWidth - EndGap) * 1000.0 / pixelsPerSecond();
    _firstTime = std::clamp(_firstTime, 0.0, std::max(0.0, _editor.scene().length - visible));

    const int rows = 2 + 2 * static_cast<int>(_editor.scene().actors.size());
    _scrollY = std::clamp(_scrollY, 0, std::max(0, rows * RowHeight - (GetClientSize().y - RulerHeight)));
}

void TimelineView::layoutRows()
{
    _rows.clear();
    if (!_editor.hasScene()) return;

    int top = RulerHeight - _scrollY;
    const auto add = [&](Row::Kind kind, int actor)
    {
        _rows.push_back({ kind, actor, top, RowHeight });
        top += RowHeight;
    };

    add(Row::Kind::Camera, -1);
    for (int i = 0; i < static_cast<int>(_editor.scene().actors.size()); ++i)
    {
        add(Row::Kind::Moves, i);
        add(Row::Kind::Anims, i);
    }
    add(Row::Kind::Events, -1);
}

TimelineView::Hit TimelineView::hitTest(const wxPoint& at) const
{
    Hit hit;
    if (!_editor.hasScene()) return hit;

    const auto& scene = _editor.scene();

    if (at.y < RulerHeight)
    {
        if (at.x < NameWidth) return hit;
        hit.part = std::abs(at.x - toX(scene.length)) < GrabDistance ? Hit::Part::End : Hit::Part::Ruler;
        return hit;
    }

    for (const auto& row : _rows)
    {
        if (at.y < row.top || at.y >= row.top + row.height) continue;

        hit.row = &row;
        hit.part = at.x < NameWidth ? Hit::Part::Name : Hit::Part::Row;
        if (hit.part == Hit::Part::Name) return hit;

        int nearest = GrabDistance + 1;
        const auto pickNearest = [&](const auto& list, Selection::Kind kind)
        {
            for (std::size_t i = 0; i < list.size(); ++i)
            {
                const int distance = std::abs(at.x - toX(list[i].time));
                if (distance >= nearest) continue;

                nearest = distance;
                hit.part = Hit::Part::Item;
                hit.item = { kind, row.actor, static_cast<int>(i) };
            }
        };

        switch (row.kind)
        {
        case Row::Kind::Camera: pickNearest(scene.camera, Selection::Kind::Camera); break;
        case Row::Kind::Moves: pickNearest(scene.actors[row.actor].points, Selection::Kind::Point); break;

        case Row::Kind::Events:
            // The last one is drawn on top
            for (std::size_t i = 0; i < scene.events.size(); ++i)
            {
                const auto& event = scene.events[i];
                const bool fade = event.type == Event::Type::FadeIn || event.type == Event::Type::FadeOut;
                const int from = toX(event.time);
                const int to = std::max(from + 14, fade ? toX(event.time + event.length) : from + GetTextExtent(eventText(event)).x + 16);

                if (at.x >= from - 3 && at.x <= to)
                {
                    hit.part = Hit::Part::Item;
                    hit.item = { Selection::Kind::Event, -1, static_cast<int>(i) };
                }
            }
            break;

        case Row::Kind::Anims:
            const auto& actor = scene.actors[row.actor];
            for (std::size_t i = 0; i < actor.clips.size(); ++i)
            {
                const int from = toX(actor.clips[i].time);
                const int to = toX(_editor.clipEnd(actor, i));
                if (at.x < from || at.x > to) continue;

                hit.part = at.x > to - 6 && to - from > 16 ? Hit::Part::ItemEnd : Hit::Part::Item;
                hit.item = { Selection::Kind::Clip, row.actor, static_cast<int>(i) };
            }
            break;
        }
        return hit;
    }
    return hit;
}

Time TimelineView::timeOf(const Cutscene& scene, const Selection& item) const
{
    switch (item.kind)
    {
    case Selection::Kind::Camera: return scene.camera[item.index].time;
    case Selection::Kind::Point: return scene.actors[item.actor].points[item.index].time;
    case Selection::Kind::Clip: return scene.actors[item.actor].clips[item.index].time;
    case Selection::Kind::Event: return scene.events[item.index].time;
    case Selection::Kind::Nothing: break;
    }
    return 0;
}

// ---- mouse ----

void TimelineView::onLeftDown(wxMouseEvent& ev)
{
    SetFocus();
    if (_drag != Drag::Nothing) return;

    const auto hit = hitTest(ev.GetPosition());
    _dragStart = ev.GetPosition();
    _dragMoved = false;

    switch (hit.part)
    {
    case Hit::Part::Ruler:
        _drag = Drag::Playhead;
        _editor.setScrubbing(true);
        _editor.setTime(snapped(toTime(ev.GetX())));
        break;

    case Hit::Part::Row:
        // Beside everything: goes to that time, and nothing is picked any more.
        // In the row of an actor its figure is, ready to be dragged to where it is at that time.
        _editor.select({});
        if (hit.row->actor >= 0) _editor.selectActor(hit.row->actor);
        _drag = Drag::Playhead;
        _editor.setScrubbing(true);
        _editor.setTime(snapped(toTime(ev.GetX())));
        break;

    case Hit::Part::End:
        _drag = Drag::Length;
        _dragScene = _editor.scene();
        break;

    case Hit::Part::Item:
    case Hit::Part::ItemEnd:
        _editor.select(hit.item);

        // A point is changed where it is: the view and the actor go there
        if (hit.item.kind == Selection::Kind::Camera || hit.item.kind == Selection::Kind::Point)
        {
            _editor.pause();
            _editor.setTime(timeOf(_editor.scene(), hit.item));
        }

        _drag = hit.part == Hit::Part::ItemEnd ? Drag::Repeats : Drag::Item;
        _dragItem = hit.item;
        _dragScene = _editor.scene();
        _dragTime = toTime(ev.GetX()) - timeOf(_dragScene, hit.item);
        break;

    case Hit::Part::Name:
        if (hit.row->actor >= 0) _editor.selectActor(hit.row->actor);
        return;

    default:
        return;
    }

    if (!HasCapture()) CaptureMouse();
}

void TimelineView::onMotion(wxMouseEvent& ev)
{
    const int x = ev.GetX();

    if (_drag == Drag::Nothing)
    {
        const auto hit = hitTest(ev.GetPosition());
        SetCursor(hit.part == Hit::Part::End || hit.part == Hit::Part::ItemEnd ? wxCursor(wxCURSOR_SIZEWE) :
            hit.part == Hit::Part::Item ? wxCursor(wxCURSOR_HAND) : wxNullCursor);
        return;
    }

    if (_drag == Drag::Playhead)
    {
        _editor.setTime(snapped(toTime(x)));
        return;
    }

    if (_drag == Drag::Pan)
    {
        _firstTime = _dragFirstTime - (x - _dragStart.x) * 1000.0 / pixelsPerSecond();
        clampScroll();
        Refresh();
        return;
    }

    // A click with a shaking hand is no drag
    if (!_dragMoved && std::abs(x - _dragStart.x) < 4) return;
    _dragMoved = true;

    auto draft = _dragScene;

    if (_drag == Drag::Length)
    {
        // Measured with the scale as it was, otherwise the end would run away from the mouse
        const double scale = (GetClientSize().x - NameWidth - EndGap) / (_dragScene.length / 1000.0) * _zoom;
        const double wanted = _dragScene.length + (x - _dragStart.x) * 1000.0 / scale;
        draft.length = std::clamp(static_cast<Time>(std::lround(wanted / 100) * 100), 500, 600000);
        _editor.preview(draft);
        return;
    }

    if (_drag == Drag::Repeats)
    {
        const auto& actor = _dragScene.actors[_dragItem.actor];
        const auto& clip = actor.clips[_dragItem.index];
        const double times = (toTime(x) - clip.time) / _editor.animLength(actor, clip);
        draft.actors[_dragItem.actor].clips[_dragItem.index].repeats = std::clamp(static_cast<int>(std::lround(times)), 1, 1000);
        _editor.preview(draft);
        return;
    }

    const auto time = snapped(toTime(x) - _dragTime);

    switch (_dragItem.kind)
    {
    case Selection::Kind::Camera: draft.camera[_dragItem.index].time = time; break;
    case Selection::Kind::Point: draft.actors[_dragItem.actor].points[_dragItem.index].time = time; break;
    case Selection::Kind::Clip: draft.actors[_dragItem.actor].clips[_dragItem.index].time = time; break;
    case Selection::Kind::Event: draft.events[_dragItem.index].time = time; break;
    case Selection::Kind::Nothing: break;
    }

    auto picked = _dragItem;
    draft.sort(picked);
    _editor.preview(draft);
    _editor.select(picked);

    if (_dragItem.kind == Selection::Kind::Camera || _dragItem.kind == Selection::Kind::Point)
    {
        _editor.setScrubbing(true);
        _editor.setTime(time);
    }
}

void TimelineView::onLeftUp(wxMouseEvent& ev)
{
    if (_drag == Drag::Nothing || _drag == Drag::Pan) return;

    const auto drag = _drag;
    const bool moved = _dragMoved;
    const auto picked = _editor.selection();
    const auto result = _editor.scene();

    // Before the change, so that a selected actor is written to where it is at the end
    endDrag();

    if (drag == Drag::Playhead || !moved) return;

    _editor.change("moveOnTimeline", [&](Cutscene& scene, Selection& selection)
    {
        scene = result;
        selection = picked;
    });
}

void TimelineView::endDrag()
{
    _drag = Drag::Nothing;
    if (HasCapture()) ReleaseMouse();
    _editor.setScrubbing(false);
}

void TimelineView::onCaptureLost()
{
    const bool changed = _dragMoved && (_drag == Drag::Item || _drag == Drag::Repeats || _drag == Drag::Length);
    _drag = Drag::Nothing;
    _editor.setScrubbing(false);

    // Something else took the mouse away: as if nothing had been dragged
    if (changed)
    {
        _editor.preview(_dragScene);
        _editor.select(_dragItem);
    }
}

void TimelineView::onWheel(wxMouseEvent& ev)
{
    const int turn = ev.GetWheelRotation();
    if (turn == 0) return;

    // Over the names the list of rows moves, over the timeline it gets longer or shorter
    if (ev.GetX() < NameWidth)
    {
        _scrollY -= turn > 0 ? RowHeight : -RowHeight;
        clampScroll();
        Refresh();
    }
    else zoom(turn > 0 ? 1.25 : 0.8, ev.GetX());
}

void TimelineView::onDoubleClick(wxMouseEvent& ev)
{
    const auto hit = hitTest(ev.GetPosition());

    if (hit.part == Hit::Part::Item && hit.item.kind == Selection::Kind::Clip)
    {
        _editor.chooseClip(hit.item.actor, hit.item.index, this);
    }
    else if (hit.part == Hit::Part::Row)
    {
        const auto row = *hit.row;
        const auto time = snapped(toTime(ev.GetX()));
        addTo(row, time);
    }
}

void TimelineView::addTo(const Row& row, Time time)
{
    switch (row.kind)
    {
    case Row::Kind::Camera:
        // The view follows the timeline, so this is a point where the camera already is, to be changed from there
        _editor.setTime(time);
        _editor.setCameraPointFromView();
        break;

    case Row::Kind::Anims:
        _editor.addClip(row.actor, time, this);
        break;

    case Row::Kind::Moves:
        _editor.change("addCutscenePoint", [&](Cutscene& scene, Selection& picked)
        {
            auto& actor = scene.actors[row.actor];
            const auto pose = poseAt(actor, time);

            ActorPoint point;
            point.time = time;
            point.position = pose.position;
            point.yaw = pose.yaw;
            actor.points.push_back(point);
            picked = { Selection::Kind::Point, row.actor, static_cast<int>(actor.points.size()) - 1 };
        });
        _editor.setTime(time);
        break;

    case Row::Kind::Events:
        showRowMenu(row, time);
        break;
    }
}

void TimelineView::onRightDown(wxMouseEvent& ev)
{
    if (_drag != Drag::Nothing) return;
    const auto hit = hitTest(ev.GetPosition());

    if (hit.part == Hit::Part::Item || hit.part == Hit::Part::ItemEnd)
    {
        _editor.select(hit.item);
        showItemMenu(hit.item);
    }
    else if (hit.part == Hit::Part::Row || hit.part == Hit::Part::Name)
    {
        const auto row = *hit.row;
        showRowMenu(row, hit.part == Hit::Part::Name ? static_cast<Time>(_editor.time()) : snapped(toTime(ev.GetX())));
    }
}

void TimelineView::showItemMenu(const Selection& item)
{
    wxMenu menu;

    const auto add = [&](const wxString& text, const std::function<void()>& action)
    {
        const int id = wxWindow::NewControlId();
        menu.Append(id, text);
        menu.Bind(wxEVT_MENU, [action](wxCommandEvent&) { action(); }, id);
    };

    if (item.kind == Selection::Kind::Camera || item.kind == Selection::Kind::Point)
    {
        const auto addMove = [&](const wxString& text, Way move)
        {
            add(text, [this, item, move]()
            {
                _editor.change("setCutsceneMove", [&](Cutscene& scene, Selection&)
                {
                    if (item.kind == Selection::Kind::Camera) scene.camera[item.index].move = move;
                    else scene.actors[item.actor].points[item.index].move = move;
                });
            });
        };

        addMove(_("Pass through smoothly"), Way::Smooth);
        addMove(_("Slow down and stop here"), Way::Stop);
        addMove(_("Straight on from here"), Way::Straight);
        addMove(item.kind == Selection::Kind::Camera ? _("Cut: a new shot begins here") : _("Is suddenly here"), Way::Cut);
        menu.AppendSeparator();
    }

    if (item.kind == Selection::Kind::Clip)
    {
        add(_("Choose another animation..."), [=]() { _editor.chooseClip(item.actor, item.index, this); });
    }

    add(_("Delete"), [this]() { _editor.deleteSelected(); });
    PopupMenu(&menu);
}

void TimelineView::showRowMenu(const Row& row, Time time)
{
    wxMenu menu;

    const auto add = [&](const wxString& text, const std::function<void()>& action)
    {
        const int id = wxWindow::NewControlId();
        menu.Append(id, text);
        menu.Bind(wxEVT_MENU, [action](wxCommandEvent&) { action(); }, id);
    };

    switch (row.kind)
    {
    case Row::Kind::Camera:
        add(_("Add a camera point here"), [=]() { addTo(row, time); });
        break;

    case Row::Kind::Moves:
    case Row::Kind::Anims:
        add(_("Add a point here"), [=]() { addTo({ Row::Kind::Moves, row.actor, 0, 0 }, time); });
        add(_("Add an animation here..."), [=]() { _editor.addClip(row.actor, time, this); });
        menu.AppendSeparator();
        add(_("Remove this actor"), [=]() { _editor.removeActor(row.actor); });
        break;

    case Row::Kind::Events:
        add(_("Sound..."), [=]() { _editor.addEvent(Event::Type::Sound, time, this); });
        add(_("Music..."), [=]() { _editor.addEvent(Event::Type::Music, time, this); });
        menu.AppendSeparator();
        add(_("Trigger the selected entity"), [=]() { _editor.addEvent(Event::Type::Trigger, time, this); });
        add(_("Show the selected entity"), [=]() { _editor.addEvent(Event::Type::Show, time, this); });
        add(_("Hide the selected entity"), [=]() { _editor.addEvent(Event::Type::Hide, time, this); });
        menu.AppendSeparator();
        add(_("Fade to black"), [=]() { _editor.addEvent(Event::Type::FadeOut, time, this); });
        add(_("Fade in from black"), [=]() { _editor.addEvent(Event::Type::FadeIn, time, this); });
        break;
    }

    PopupMenu(&menu);
}

// ---- drawing ----

void TimelineView::onPaint(wxPaintEvent&)
{
    wxAutoBufferedPaintDC dc(this);
    const auto size = GetClientSize();

    dc.SetFont(GetFont());
    dc.SetBackground(wxBrush(Background));
    dc.Clear();

    layoutRows();

    if (!_editor.hasScene())
    {
        dc.SetTextForeground(FaintText);
        dc.DrawLabel(_("Fly to where the cutscene begins, then press New cutscene."), wxRect(size), wxALIGN_CENTER);
        return;
    }

    for (const auto& row : _rows) drawRow(dc, row);

    // What is behind the end does not play
    const int end = toX(_editor.scene().length);
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(Background));
    if (end < size.x) dc.DrawRectangle(end, RulerHeight, size.x - end, size.y);

    drawRuler(dc);

    const int now = toX(_editor.time());
    if (now >= NameWidth)
    {
        dc.SetPen(wxPen(PlayheadColour, 2));
        dc.DrawLine(now, 8, now, size.y);
        dc.SetBrush(wxBrush(PlayheadColour));
        const wxPoint head[] { { now - 7, 4 }, { now + 7, 4 }, { now + 7, 12 }, { now, 20 }, { now - 7, 12 } };
        dc.SetPen(*wxTRANSPARENT_PEN);
        dc.DrawPolygon(5, head);
    }
}

void TimelineView::drawRuler(wxDC& dc)
{
    const auto size = GetClientSize();
    const double length = _editor.scene().length;

    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(NameColour));
    dc.DrawRectangle(0, 0, size.x, RulerHeight);

    const double step = secondsBetweenLines(pixelsPerSecond());
    dc.SetTextForeground(TextColour);

    for (int i = static_cast<int>(_firstTime / 1000 / step); i * step * 1000 <= length; ++i)
    {
        const int x = toX(i * step * 1000);
        if (x < NameWidth) continue;

        dc.SetPen(wxPen(FaintText));
        dc.DrawLine(x, RulerHeight - 8, x, RulerHeight);
        dc.DrawText(number(i * step, 2) + " s", x + 4, 5);
    }

    // The end, with a handle to pull it
    const int end = toX(length);
    dc.SetPen(wxPen(TextColour, 2));
    dc.DrawLine(end, 0, end, size.y);
    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(TextColour));
    dc.DrawRectangle(end - 1, 5, 9, RulerHeight - 10);

    dc.SetBrush(wxBrush(NameColour));
    dc.DrawRectangle(0, 0, NameWidth, RulerHeight);
}

void TimelineView::drawRow(wxDC& dc, const Row& row)
{
    const auto size = GetClientSize();
    const auto& scene = _editor.scene();
    const int middle = row.top + row.height / 2;
    const bool other = row.kind == Row::Kind::Events ? false : row.actor % 2 == 0;

    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(other ? RowColourOther : RowColour));
    dc.DrawRectangle(0, row.top, size.x, row.height);

    dc.SetPen(wxPen(Grid));
    const double step = secondsBetweenLines(pixelsPerSecond()) * 1000;
    for (double time = 0; time <= scene.length; time += step)
    {
        const int x = toX(time);
        if (x >= NameWidth && x < size.x) dc.DrawLine(x, row.top, x, row.top + row.height);
    }

    dc.SetClippingRegion(NameWidth, std::max(RulerHeight, row.top), std::max(0, size.x - NameWidth), row.height);

    // A line joins the points, dotted where nothing moves in between
    const auto drawWay = [&](const auto& points, Selection::Kind kind, const wxColour& colour)
    {
        for (std::size_t i = 0; i + 1 < points.size(); ++i)
        {
            if (points[i + 1].move == Way::Cut) continue;
            const bool still = (points[i + 1].position - points[i].position).getLength() < 0.01;
            dc.SetPen(wxPen(colour, still ? 1 : 3, still ? wxPENSTYLE_DOT : wxPENSTYLE_SOLID));
            dc.DrawLine(toX(points[i].time), middle, toX(points[i + 1].time), middle);
        }
        for (std::size_t i = 0; i < points.size(); ++i)
        {
            const bool picked = _editor.selection() == Selection { kind, row.actor, static_cast<int>(i) };
            drawPoint(dc, toX(points[i].time), middle, points[i].move, picked, colour);
        }
    };

    wxString name;
    wxColour mark;

    switch (row.kind)
    {
    case Row::Kind::Camera:
        name = _("Camera");
        mark = CameraColour;
        drawWay(scene.camera, Selection::Kind::Camera, CameraColour);
        break;

    case Row::Kind::Moves:
        name = scene.actors[row.actor].entity;
        mark = ActorColour;
        drawWay(scene.actors[row.actor].points, Selection::Kind::Point, ActorColour);
        break;

    case Row::Kind::Anims:
        name = _("animations");
        drawClips(dc, row);
        break;

    case Row::Kind::Events:
        name = _("Sounds and events");
        mark = EventColour;
        drawEvents(dc, row);
        break;
    }

    dc.DestroyClippingRegion();

    dc.SetPen(*wxTRANSPARENT_PEN);
    dc.SetBrush(wxBrush(NameColour));
    dc.DrawRectangle(0, row.top, NameWidth - 1, row.height - (row.kind == Row::Kind::Moves ? 0 : 1));

    if (mark.IsOk())
    {
        dc.SetBrush(wxBrush(mark));
        dc.DrawRectangle(0, row.top + 5, 4, row.height - 10);
    }

    dc.SetTextForeground(row.kind == Row::Kind::Anims ? FaintText : TextColour);
    const int indent = row.kind == Row::Kind::Anims ? 24 : 12;
    name = wxControl::Ellipsize(name, dc, wxELLIPSIZE_END, NameWidth - indent - 6);
    dc.DrawText(name, indent, middle - dc.GetCharHeight() / 2);
}

void TimelineView::drawPoint(wxDC& dc, int x, int middle, Way move, bool picked, const wxColour& colour)
{
    const int size = picked ? PointSize + 2 : PointSize;
    dc.SetPen(picked ? wxPen(*wxWHITE, 2) : wxPen(Background, 1));
    dc.SetBrush(wxBrush(colour));

    switch (move)
    {
    case Way::Smooth:
        dc.DrawCircle(x, middle, size);
        break;

    case Way::Stop:
        dc.DrawRectangle(x - size + 1, middle - size + 1, size * 2 - 1, size * 2 - 1);
        break;

    case Way::Straight:
    {
        const wxPoint corners[] { { x, middle - size - 1 }, { x + size + 1, middle }, { x, middle + size + 1 }, { x - size - 1, middle } };
        dc.DrawPolygon(4, corners);
        break;
    }

    case Way::Cut:
    {
        // A wall that ends the shot before
        const wxPoint corners[] { { x, middle - 13 }, { x + size + 3, middle - 6 }, { x + size + 3, middle + 6 }, { x, middle + 13 } };
        dc.DrawPolygon(4, corners);
        break;
    }
    }
}

void TimelineView::drawClips(wxDC& dc, const Row& row)
{
    const auto& actor = _editor.scene().actors[row.actor];

    for (std::size_t i = 0; i < actor.clips.size(); ++i)
    {
        const auto& clip = actor.clips[i];
        const int from = toX(clip.time);
        const int to = std::max(from + 6, toX(_editor.clipEnd(actor, i)));
        const bool picked = _editor.selection() == Selection { Selection::Kind::Clip, row.actor, static_cast<int>(i) };

        dc.SetPen(picked ? wxPen(*wxWHITE, 2) : wxPen(Background));
        dc.SetBrush(wxBrush(picked ? ClipPicked : ClipColour));
        dc.DrawRoundedRectangle(from, row.top + 4, to - from, row.height - 8, 4);

        // Where it begins again
        const double length = _editor.animLength(actor, clip);
        dc.SetPen(wxPen(Background, 1));
        if (length * pixelsPerSecond() / 1000 > 5)
        {
            for (double time = clip.time + length; toX(time) < to - 2; time += length)
            {
                dc.DrawLine(toX(time), row.top + 6, toX(time), row.top + row.height - 6);
            }
        }

        // The name stays in sight when the beginning is scrolled away
        const int left = std::max(from, NameWidth) + 7;
        if (to - left > 16)
        {
            dc.SetTextForeground(*wxWHITE);
            dc.DrawText(wxControl::Ellipsize(clip.anim, dc, wxELLIPSIZE_END, to - left - 4), left,
                row.top + (row.height - dc.GetCharHeight()) / 2);
        }
    }
}

void TimelineView::drawEvents(wxDC& dc, const Row& row)
{
    const auto& events = _editor.scene().events;

    for (std::size_t i = 0; i < events.size(); ++i)
    {
        const auto& event = events[i];
        const bool picked = _editor.selection() == Selection { Selection::Kind::Event, -1, static_cast<int>(i) };
        const int from = toX(event.time);
        const auto text = eventText(event);
        const wxPen edge = picked ? wxPen(*wxWHITE, 2) : wxPen(Background);

        if (event.type == Event::Type::FadeOut || event.type == Event::Type::FadeIn)
        {
            // Dark where the picture is dark
            const wxRect area(from, row.top + 4, std::max(6, toX(event.time + event.length) - from), row.height - 8);
            const bool out = event.type == Event::Type::FadeOut;
            dc.GradientFillLinear(area, out ? wxColour(190, 190, 196) : FadeColour, out ? FadeColour : wxColour(190, 190, 196), wxEAST);
            dc.SetPen(edge);
            dc.SetBrush(*wxTRANSPARENT_BRUSH);
            dc.DrawRectangle(area);
            continue;
        }

        const int width = dc.GetTextExtent(text).x + 16;
        dc.SetPen(edge);
        dc.SetBrush(wxBrush(picked ? wxColour(92, 160, 96) : wxColour(58, 106, 64)));
        dc.DrawRoundedRectangle(from, row.top + 5, width, row.height - 10, 4);
        dc.SetPen(wxPen(EventColour, 3));
        dc.DrawLine(from + 1, row.top + 5, from + 1, row.top + row.height - 5);
        dc.SetTextForeground(*wxWHITE);
        dc.DrawText(text, from + 8, row.top + (row.height - dc.GetCharHeight()) / 2);
    }
}

}
