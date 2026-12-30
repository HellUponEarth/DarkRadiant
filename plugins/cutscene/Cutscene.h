// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "math/Vector3.h"

#include <map>
#include <string>
#include <vector>

// What a cutscene is: where the camera and the actors are at any moment, and what happens when.
// Nothing here knows about the map or the windows, see CutsceneEditor for that.
namespace cutscene
{

// Times are milliseconds from the start of the cutscene, never game steps: how many steps
// the game does in a second may change.
using Time = int;

// How the way through a point goes. The numbers are saved in maps.
enum class Way
{
    Smooth = 0,     // passes through without slowing down
    Stop = 1,       // slows down to a stop, then sets off again
    Straight = 2,   // goes on in a straight line, at the same speed all the way
    Cut = 3,        // is suddenly here: a new camera shot, or an actor put somewhere else
};

// Angles are pitch, yaw, roll as the game has them: a positive pitch looks down.
struct CameraPoint
{
    Time time = 0;
    Way move = Way::Smooth;
    Vector3 position;
    Vector3 angles;
    double fov = 90;
    std::string watch;  // name of what the camera keeps looking at from here on; empty = the angles count
};

struct ActorPoint
{
    Time time = 0;
    Way move = Way::Smooth;
    Vector3 position;
    double yaw = 0;
    bool faceAhead = true;  // looks where it walks; false = yaw counts
};

struct AnimClip
{
    static constexpr int UntilNext = 0;

    Time time = 0;
    int repeats = 1;        // UntilNext = goes on until the next animation, or for ever
    std::string anim;
};

struct Actor
{
    std::string entity;
    bool onlyInCutscene = true; // hidden before and after
    std::vector<ActorPoint> points;
    std::vector<AnimClip> clips;

    // With a way to go, the way moves the actor and the animation plays on the spot.
    // Without one the animation may move it, as id's own cutscene animations do.
    bool walks() const { return points.size() > 1; }
};

struct Event
{
    // The names of these are saved in maps, see EventNames
    enum class Type { Trigger, Show, Hide, Sound, Music, FadeOut, FadeIn };

    Time time = 0;
    Type type = Type::Trigger;
    std::string entity;     // whom it happens to; for Sound, who makes it
    std::string sound;      // sound shader
    Time length = 1000;     // of a fade
};

enum class Start
{
    Nothing = 0,    // something in the map or a script calls it
    Area = 1,       // the player walks into the start box
    Level = 2,      // the level begins
};

struct Pose
{
    Vector3 position;
    double yaw = 0;
};

struct View
{
    Vector3 position;
    Vector3 angles;
    double fov = 90;
};

// Where to look when a camera watches something.
// An actor of the cutscene: the point above its feet. Anything else: the place itself.
using WatchPoints = std::map<std::string, Vector3>;

// What is picked on the timeline
struct Selection
{
    enum class Kind { Nothing, Camera, Point, Clip, Event };

    Kind kind = Kind::Nothing;
    int actor = -1;
    int index = -1;

    bool operator==(const Selection& other) const
    {
        return kind == other.kind && actor == other.actor && index == other.index;
    }
};

struct Cutscene
{
    std::string name;   // of the camera entity that holds it
    Time length = 10000;
    Start start = Start::Area;
    std::string startBox;
    bool once = true;
    bool removeMonsters = false; // id's cutscenes remove monsters that are fighting; otherwise they freeze and go on after

    std::vector<CameraPoint> camera;
    std::vector<Actor> actors;
    std::vector<Event> events;

    // Everything in order of time, and within the cutscene
    void sort();

    // The same, and picked still means the same thing afterwards
    void sort(Selection& picked);

    bool has(const Selection& picked) const;

    View viewAt(double time, const WatchPoints& watch) const;

    // The camera of one shot at a time that may be its very end, where viewAt already has the next shot
    View viewInShot(std::size_t shot, double time, const WatchPoints& watch) const;

    // Where the shots begin: the start and every cut
    std::vector<Time> shots() const;
};

Pose poseAt(const Actor& actor, double time);

// The way from points[i] to the next as a curve: position = start, end and the speed at both, times its length
struct Curve
{
    Vector3 from, to;
    Vector3 tangentFrom, tangentTo;

    Vector3 at(double u) const;
    Vector3 directionAt(double u) const;
};

Curve curveAfter(const Actor& actor, std::size_t i);
Curve curveAfter(const std::vector<CameraPoint>& points, std::size_t i);

// Which clip plays at a time, -1 = none has started
int clipAt(const Actor& actor, Time time);

double angleDifference(double from, double to); // the short way round, -180 to 180
Vector3 lookAt(const Vector3& from, const Vector3& to);

const char* eventName(Event::Type type);

// A cutscene is kept in the keys of its camera entity, so that it is saved, copied and undone with the map.
using Keys = std::map<std::string, std::string>;

constexpr const char* const KeyPrefix = "cutscene_";
constexpr const char* const LengthKey = "cutscene_length";  // every cutscene has this one

Keys toKeys(const Cutscene& scene);
Cutscene fromKeys(const std::string& name, const Keys& keys);

// A number as short as it can be, with a dot on every computer
std::string number(double value, int decimals = 3);
std::string numbers(const Vector3& value, int decimals = 3);

}
