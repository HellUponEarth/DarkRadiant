// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "Cutscene.h"

#include "math/FloatTools.h"

#include <fmt/format.h>

#include <algorithm>
#include <cmath>
#include <locale>
#include <sstream>

namespace cutscene
{

namespace
{

constexpr std::pair<Event::Type, const char*> EventNames[]
{
    { Event::Type::Trigger, "trigger" },
    { Event::Type::Show, "show" },
    { Event::Type::Hide, "hide" },
    { Event::Type::Sound, "sound" },
    { Event::Type::Music, "music" },
    { Event::Type::FadeOut, "fadeout" },
    { Event::Type::FadeIn, "fadein" },
};

// Two points this close are the same place: the way between them is standing still
constexpr double SamePlace = 0.01;

double smoothstep(double u) { return u * u * (3 - 2 * u); }

template<class Point>
std::size_t pointBefore(const std::vector<Point>& points, double time)
{
    std::size_t i = 0;
    while (i + 1 < points.size() && points[i + 1].time <= time) ++i;
    return i;
}

double lengthOf(double value) { return std::abs(value); }
double lengthOf(const Vector3& value) { return value.getLength(); }

// Speed at a point, per millisecond. value: what of the point moves
template<class Point, class Value>
auto speedAt(const std::vector<Point>& points, std::size_t i, const Value& value) -> decltype(value(i))
{
    using Result = decltype(value(i));

    if (points[i].move == Way::Stop) return Result();

    const bool hasBefore = i > 0 && points[i].move != Way::Cut && points[i].time > points[i - 1].time;
    const bool hasAfter = i + 1 < points.size() && points[i + 1].move != Way::Cut && points[i + 1].time > points[i].time;

    const double before = hasBefore ? points[i].time - points[i - 1].time : 0;
    const double after = hasAfter ? points[i + 1].time - points[i].time : 0;

    if (!hasBefore && !hasAfter) return Result();
    if (!hasBefore) return (value(i + 1) - value(i)) * (1 / after);

    auto arriving = (value(i) - value(i - 1)) * (1 / before);

    // After a straight line go on in its direction, otherwise there is a bend
    if (!hasAfter || points[i - 1].move == Way::Straight) return arriving;

    auto leaving = (value(i + 1) - value(i)) * (1 / after);

    // Halfway between both directions and not faster than the slower side. By the plain average of the speeds
    // the curve swings far out before a quick move, a camera even through walls.
    const double speedBefore = lengthOf(arriving);
    const double speedAfter = lengthOf(leaving);
    if (speedBefore <= 0 || speedAfter <= 0) return Result();

    return (arriving * (1 / speedBefore) + leaving * (1 / speedAfter)) * (std::min(speedBefore, speedAfter) / 2);
}

template<class Point>
Curve makeCurve(const std::vector<Point>& points, std::size_t i)
{
    auto position = [&](std::size_t n) { return points[n].position; };

    Curve curve;
    curve.from = curve.to = points[i].position;

    if (i + 1 >= points.size() || points[i + 1].move == Way::Cut) return curve;

    curve.to = points[i + 1].position;
    const auto way = curve.to - curve.from;

    // Standing still. Without this the curve would swing out and back.
    if (way.getLength() < SamePlace) return curve;

    if (points[i].move == Way::Straight)
    {
        curve.tangentFrom = curve.tangentTo = way;
        return curve;
    }

    auto standsBetween = [&](std::size_t n)
    {
        return n + 1 < points.size() && points[n + 1].move != Way::Cut &&
            (points[n + 1].position - points[n].position).getLength() < SamePlace;
    };

    const double duration = points[i + 1].time - points[i].time;
    if (i == 0 || !standsBetween(i - 1)) curve.tangentFrom = speedAt(points, i, position) * duration;
    if (!standsBetween(i + 1)) curve.tangentTo = speedAt(points, i + 1, position) * duration;

    return curve;
}

// 0 to 1 on the way from points[i] to the next
template<class Point>
double progress(const std::vector<Point>& points, std::size_t i, double time)
{
    if (i + 1 >= points.size()) return 0;
    const double duration = points[i + 1].time - points[i].time;
    return duration <= 0 ? 0 : std::clamp((time - points[i].time) / duration, 0.0, 1.0);
}

bool cutAfter(const std::vector<CameraPoint>& points, std::size_t i)
{
    return i + 1 >= points.size() || points[i + 1].move == Way::Cut;
}

double hermite(double from, double to, double tangentFrom, double tangentTo, double u)
{
    const double u2 = u * u;
    const double u3 = u2 * u;
    return from * (2 * u3 - 3 * u2 + 1) + tangentFrom * (u3 - 2 * u2 + u) + to * (3 * u2 - 2 * u3) + tangentTo * (u3 - u2);
}

// One of the angles or the field of view. unwrapped: the same value without jumps from 360 to 0.
double channelAt(const std::vector<CameraPoint>& points, const std::vector<double>& unwrapped, std::size_t i, double u)
{
    if (cutAfter(points, i)) return unwrapped[i];
    if (points[i].move == Way::Straight) return unwrapped[i] + (unwrapped[i + 1] - unwrapped[i]) * u;

    auto value = [&](std::size_t n) { return unwrapped[n]; };
    auto still = [&](std::size_t n) { return !cutAfter(points, n) && std::abs(unwrapped[n + 1] - unwrapped[n]) < 1e-6; };

    if (still(i)) return unwrapped[i];

    const double duration = points[i + 1].time - points[i].time;
    const double from = i > 0 && still(i - 1) ? 0 : speedAt(points, i, value) * duration;
    const double to = still(i + 1) ? 0 : speedAt(points, i + 1, value) * duration;

    return hermite(unwrapped[i], unwrapped[i + 1], from, to, u);
}

template<class Value>
std::vector<double> unwrap(const std::vector<CameraPoint>& points, const Value& value)
{
    std::vector<double> result;
    for (const auto& point : points)
    {
        const double angle = value(point);
        result.push_back(result.empty() ? angle : result.back() + angleDifference(result.back(), angle));
    }
    return result;
}

// From one heading to another within this time
constexpr double TurnTime = 400;

// Which way the actor walks, false = it stands
bool heading(const Actor& actor, std::size_t i, double u, double& yaw)
{
    const auto direction = curveAfter(actor, i).directionAt(u);
    if (std::hypot(direction.x(), direction.y()) < 1) return false;

    yaw = radians_to_degrees(std::atan2(direction.y(), direction.x()));
    return true;
}

// Which way the actor looks as it stands at a point
double yawAt(const Actor& actor, std::size_t i)
{
    const auto& point = actor.points[i];
    if (!point.faceAhead) return point.yaw;

    double yaw;

    // As it came here, or else as it will leave. Just inside the curve, because at a stop it has no direction.
    if (point.move != Way::Cut)
    {
        for (auto n = i; n > 0; --n)
        {
            if (heading(actor, n - 1, 0.98, yaw)) return yaw;
            if (!actor.points[n - 1].faceAhead) return actor.points[n - 1].yaw;
            if (actor.points[n - 1].move == Way::Cut) break;
        }
    }

    return heading(actor, i, 0.02, yaw) ? yaw : point.yaw;
}

std::vector<std::string> words(const std::string& text, std::size_t count)
{
    // The last one takes the rest, a sound shader or an animation may have a blank in its name
    std::vector<std::string> result;
    std::istringstream stream(text);
    std::string word;

    while (result.size() + 1 < count && stream >> word) result.push_back(word);
    if (std::getline(stream >> std::ws, word)) result.push_back(word);

    result.resize(count);
    return result;
}

double toNumber(const std::string& text, double fallback = 0)
{
    std::istringstream stream(text);
    stream.imbue(std::locale::classic());
    double value;
    return stream >> value && std::isfinite(value) ? value : fallback;
}

Time toTime(const std::string& seconds) { return static_cast<Time>(std::lround(std::clamp(toNumber(seconds), 0.0, 36000.0) * 1000)); }
std::string seconds(Time time) { return number(time / 1000.0); }

Way toMove(const std::string& text)
{
    return static_cast<Way>(std::clamp(static_cast<int>(toNumber(text)), 0, 3));
}

std::string moveText(Way move) { return std::to_string(static_cast<int>(move)); }

const std::string& valueOf(const Keys& keys, const std::string& key)
{
    static const std::string empty;
    auto found = keys.find(key);
    return found == keys.end() ? empty : found->second;
}

}

std::string number(double value, int decimals)
{
    auto text = fmt::format("{:.{}f}", value, decimals);

    if (text.find('.') != std::string::npos)
    {
        text.erase(text.find_last_not_of('0') + 1);
        if (text.back() == '.') text.pop_back();
    }

    return text == "-0" ? "0" : text;
}

std::string numbers(const Vector3& value, int decimals)
{
    return number(value.x(), decimals) + " " + number(value.y(), decimals) + " " + number(value.z(), decimals);
}

double angleDifference(double from, double to)
{
    return std::remainder(to - from, 360.0);
}

Vector3 lookAt(const Vector3& from, const Vector3& to)
{
    const auto d = to - from;
    if (d.getLengthSquared() == 0) return Vector3(0, 0, 0);

    return Vector3(-radians_to_degrees(std::atan2(d.z(), std::hypot(d.x(), d.y()))),
        radians_to_degrees(std::atan2(d.y(), d.x())), 0);
}

const char* eventName(Event::Type type)
{
    for (const auto& [each, name] : EventNames)
    {
        if (each == type) return name;
    }
    return "";
}

Vector3 Curve::at(double u) const
{
    const double u2 = u * u;
    const double u3 = u2 * u;
    return from * (2 * u3 - 3 * u2 + 1) + tangentFrom * (u3 - 2 * u2 + u) + to * (3 * u2 - 2 * u3) + tangentTo * (u3 - u2);
}

Vector3 Curve::directionAt(double u) const
{
    const double u2 = u * u;
    return (to - from) * (6 * u - 6 * u2) + tangentFrom * (3 * u2 - 4 * u + 1) + tangentTo * (3 * u2 - 2 * u);
}

Curve curveAfter(const Actor& actor, std::size_t i) { return makeCurve(actor.points, i); }
Curve curveAfter(const std::vector<CameraPoint>& points, std::size_t i) { return makeCurve(points, i); }

void Cutscene::sort()
{
    auto earlier = [](const auto& a, const auto& b) { return a.time < b.time; };
    auto tidy = [&](auto& list)
    {
        // What lies behind the end stays there: it isn't played, and is back when the cutscene gets longer.
        // Pulled to the end, actors would walk faster and the times would be lost.
        for (auto& item : list) item.time = std::max(item.time, 0);
        std::stable_sort(list.begin(), list.end(), earlier);
    };

    length = std::max(length, 100);
    tidy(camera);
    tidy(events);

    for (auto& actor : actors)
    {
        tidy(actor.points);
        tidy(actor.clips);
    }
}

void Cutscene::sort(Selection& picked)
{
    // Where sort() will put it: behind everything that is earlier, or as early and already in front of it
    auto follow = [&](const auto& list)
    {
        if (picked.index < 0 || picked.index >= static_cast<int>(list.size())) return;

        const auto time = [&](std::size_t i) { return std::max(list[i].time, 0); };
        const auto index = static_cast<std::size_t>(picked.index);

        int place = 0;
        for (std::size_t i = 0; i < list.size(); ++i)
        {
            if (time(i) < time(index) || (time(i) == time(index) && i < index)) ++place;
        }
        picked.index = place;
    };

    const bool hasActor = picked.actor >= 0 && picked.actor < static_cast<int>(actors.size());

    if (picked.kind == Selection::Kind::Camera) follow(camera);
    if (picked.kind == Selection::Kind::Event) follow(events);
    if (picked.kind == Selection::Kind::Point && hasActor) follow(actors[picked.actor].points);
    if (picked.kind == Selection::Kind::Clip && hasActor) follow(actors[picked.actor].clips);

    sort();
}

bool Cutscene::has(const Selection& picked) const
{
    const auto within = [&](const auto& list) { return picked.index >= 0 && picked.index < static_cast<int>(list.size()); };
    const bool hasActor = picked.actor >= 0 && picked.actor < static_cast<int>(actors.size());

    switch (picked.kind)
    {
    case Selection::Kind::Nothing: return true;
    case Selection::Kind::Camera: return within(camera);
    case Selection::Kind::Event: return within(events);
    case Selection::Kind::Point: return hasActor && within(actors[picked.actor].points);
    case Selection::Kind::Clip: return hasActor && within(actors[picked.actor].clips);
    }
    return false;
}

std::vector<Time> Cutscene::shots() const
{
    std::vector<Time> result { 0 };
    for (std::size_t i = 1; i < camera.size(); ++i)
    {
        if (camera[i].move == Way::Cut && camera[i].time > result.back()) result.push_back(camera[i].time);
    }
    return result;
}

View Cutscene::viewAt(double time, const WatchPoints& watch) const
{
    const auto starts = shots();
    std::size_t shot = 0;
    while (shot + 1 < starts.size() && starts[shot + 1] <= time) ++shot;
    return viewInShot(shot, time, watch);
}

View Cutscene::viewInShot(std::size_t shot, double time, const WatchPoints& watch) const
{
    if (camera.empty()) return View();

    const auto starts = shots();
    time = std::max(time, static_cast<double>(starts[shot]));

    // The end of a shot still belongs to it
    auto i = pointBefore(camera, shot + 1 < starts.size() ? std::min(time, starts[shot + 1] - 0.001) : time);

    const double u = progress(camera, i, time);

    View view;
    view.position = makeCurve(camera, i).at(u);
    view.fov = channelAt(camera, [&] { std::vector<double> fovs; for (const auto& p : camera) fovs.push_back(p.fov); return fovs; }(), i, u);

    auto aim = [&](std::size_t n, Vector3& angles)
    {
        auto target = camera[n].watch.empty() ? watch.end() : watch.find(camera[n].watch);
        if (target == watch.end()) return false;

        auto place = target->second;
        for (const auto& actor : actors)
        {
            if (actor.entity == camera[n].watch) place += poseAt(actor, time).position;
        }

        angles = lookAt(view.position, place);
        return true;
    };

    Vector3 from;
    const bool watches = aim(i, from);

    if (cutAfter(camera, i))
    {
        view.angles = watches ? from : camera[i].angles;
        return view;
    }

    Vector3 to;
    const bool willWatch = aim(i + 1, to);

    if (!watches && !willWatch)
    {
        for (int axis = 0; axis < 3; ++axis)
        {
            view.angles[axis] = channelAt(camera, unwrap(camera, [&](const CameraPoint& p) { return p.angles[axis]; }), i, u);
        }
        return view;
    }

    if (!watches) from = camera[i].angles;
    if (!willWatch) to = camera[i + 1].angles;

    for (int axis = 0; axis < 3; ++axis)
    {
        view.angles[axis] = from[axis] + angleDifference(from[axis], to[axis]) * smoothstep(u);
    }
    return view;
}

Pose poseAt(const Actor& actor, double time)
{
    if (actor.points.empty()) return Pose();

    const auto i = pointBefore(actor.points, time);
    const double u = progress(actor.points, i, time);
    const bool last = i + 1 >= actor.points.size();
    const bool nextIsCut = !last && actor.points[i + 1].move == Way::Cut;

    Pose pose;
    pose.position = curveAfter(actor, i).at(u);
    pose.yaw = yawAt(actor, i);

    if (last || nextIsCut) return pose;

    const double sinceStart = time - actor.points[i].time;
    const double duration = actor.points[i + 1].time - actor.points[i].time;
    const double turn = std::min(TurnTime, duration / 2);
    const double next = yawAt(actor, i + 1);

    double ahead;
    if (!heading(actor, i, std::clamp(u, 0.02, 0.98), ahead))
    {
        // Turns on the spot
        pose.yaw += angleDifference(pose.yaw, next) * smoothstep(u);
        return pose;
    }

    // Turns towards the way as it sets off, and to how it will stand as it arrives
    if (sinceStart < turn) pose.yaw += angleDifference(pose.yaw, ahead) * smoothstep(sinceStart / turn);
    else pose.yaw = ahead;

    if (duration - sinceStart < turn) pose.yaw += angleDifference(pose.yaw, next) * smoothstep(1 - (duration - sinceStart) / turn);

    return pose;
}

int clipAt(const Actor& actor, Time time)
{
    int found = -1;
    for (std::size_t i = 0; i < actor.clips.size() && actor.clips[i].time <= time; ++i) found = static_cast<int>(i);
    return found;
}

Keys toKeys(const Cutscene& scene)
{
    Keys keys;
    const std::string prefix = KeyPrefix;

    // An empty value means that the key is not there. No key may be written empty, the editor drops those.
    auto set = [&](const std::string& key, const std::string& value) { if (!value.empty()) keys[prefix + key] = value; };

    set("length", seconds(scene.length));
    set("start", std::to_string(static_cast<int>(scene.start)));
    set("start_box", scene.startBox);
    set("once", scene.once ? "1" : "0");
    set("remove_monsters", scene.removeMonsters ? "1" : "");

    for (std::size_t i = 0; i < scene.camera.size(); ++i)
    {
        const auto& point = scene.camera[i];
        const auto key = "camera_" + std::to_string(i + 1);

        set(key, seconds(point.time) + " " + moveText(point.move) + " " + numbers(point.position) + " " +
            numbers(point.angles) + " " + number(point.fov));

        // Names of entities have a key of their own: DarkRadiant changes them when the entity gets another name
        set(key + "_watch", point.watch);
    }

    for (std::size_t i = 0; i < scene.actors.size(); ++i)
    {
        const auto& actor = scene.actors[i];
        const auto key = "actor_" + std::to_string(i + 1);

        set(key, actor.entity);
        set(key + "_stays", actor.onlyInCutscene ? "" : "1");

        for (std::size_t n = 0; n < actor.points.size(); ++n)
        {
            const auto& point = actor.points[n];
            set(key + "_point_" + std::to_string(n + 1), seconds(point.time) + " " + moveText(point.move) + " " +
                numbers(point.position) + " " + number(point.yaw) + " " + (point.faceAhead ? "1" : "0"));
        }

        for (std::size_t n = 0; n < actor.clips.size(); ++n)
        {
            const auto& clip = actor.clips[n];
            set(key + "_anim_" + std::to_string(n + 1), seconds(clip.time) + " " + std::to_string(clip.repeats) + " " + clip.anim);
        }
    }

    for (std::size_t i = 0; i < scene.events.size(); ++i)
    {
        const auto& event = scene.events[i];
        const auto key = "event_" + std::to_string(i + 1);

        set(key, seconds(event.time) + " " + eventName(event.type) + " " + seconds(event.length));
        set(key + "_entity", event.entity);
        set(key + "_sound", event.sound);
    }

    return keys;
}

Cutscene fromKeys(const std::string& name, const Keys& keys)
{
    Cutscene scene;
    const std::string prefix = KeyPrefix;

    auto get = [&](const std::string& key) -> const std::string& { return valueOf(keys, prefix + key); };

    // Goes through key_1, key_2 and so on. A gap ends the list, unless somebody deleted a key by hand: look a bit further.
    auto each = [&](const std::string& key, const auto& read)
    {
        for (int i = 1, missing = 0; missing < 10; ++i)
        {
            const auto numbered = key + std::to_string(i);
            const auto& value = get(numbered);

            if (value.empty()) ++missing;
            else
            {
                missing = 0;
                read(numbered, value);
            }
        }
    };

    scene.name = name;
    scene.length = toTime(get("length"));
    scene.start = static_cast<Start>(std::clamp(static_cast<int>(toNumber(get("start"))), 0, 2));
    scene.startBox = get("start_box");
    scene.once = get("once") != "0";
    scene.removeMonsters = get("remove_monsters") == "1";

    each("camera_", [&](const std::string& key, const std::string& value)
    {
        const auto w = words(value, 9);

        CameraPoint point;
        point.time = toTime(w[0]);
        point.move = toMove(w[1]);
        point.position = Vector3(toNumber(w[2]), toNumber(w[3]), toNumber(w[4]));
        point.angles = Vector3(toNumber(w[5]), toNumber(w[6]), toNumber(w[7]));
        point.fov = std::clamp(toNumber(w[8], 90), 1.0, 170.0);
        point.watch = get(key + "_watch");
        scene.camera.push_back(point);
    });

    each("actor_", [&](const std::string& key, const std::string& value)
    {
        Actor actor;
        actor.entity = value;
        actor.onlyInCutscene = get(key + "_stays") != "1";

        each(key + "_point_", [&](const std::string&, const std::string& text)
        {
            const auto w = words(text, 7);

            ActorPoint point;
            point.time = toTime(w[0]);
            point.move = toMove(w[1]);
            point.position = Vector3(toNumber(w[2]), toNumber(w[3]), toNumber(w[4]));
            point.yaw = toNumber(w[5]);
            point.faceAhead = w[6] != "0";
            actor.points.push_back(point);
        });

        each(key + "_anim_", [&](const std::string&, const std::string& text)
        {
            const auto w = words(text, 3);

            AnimClip clip;
            clip.time = toTime(w[0]);
            clip.repeats = std::clamp(static_cast<int>(toNumber(w[1])), 0, 1000);
            clip.anim = w[2];
            if (!clip.anim.empty()) actor.clips.push_back(clip);
        });

        scene.actors.push_back(actor);
    });

    each("event_", [&](const std::string& key, const std::string& value)
    {
        const auto w = words(value, 3);

        for (const auto& [type, eventName] : EventNames)
        {
            if (w[1] != eventName) continue;

            Event event;
            event.time = toTime(w[0]);
            event.type = type;
            event.length = toTime(w[2]);
            event.entity = get(key + "_entity");
            event.sound = get(key + "_sound");
            scene.events.push_back(event);
        }
    });

    scene.sort();
    return scene;
}

}
