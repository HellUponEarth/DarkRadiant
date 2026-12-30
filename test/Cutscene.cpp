// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "gtest/gtest.h"

#include "../plugins/cutscene/Cutscene.h"
#include "../plugins/cutscene/GameFiles.h"

#include <sstream>

namespace test
{

using namespace cutscene;

namespace
{

CameraPoint cameraPoint(Time time, Way move, Vector3 position, Vector3 angles = Vector3(0, 0, 0))
{
    CameraPoint point;
    point.time = time;
    point.move = move;
    point.position = position;
    point.angles = angles;
    return point;
}

ActorPoint actorPoint(Time time, Way move, Vector3 position)
{
    ActorPoint point;
    point.time = time;
    point.move = move;
    point.position = position;
    return point;
}

void expectNear(const Vector3& a, const Vector3& b, double tolerance = 0.01)
{
    EXPECT_NEAR(a.x(), b.x(), tolerance);
    EXPECT_NEAR(a.y(), b.y(), tolerance);
    EXPECT_NEAR(a.z(), b.z(), tolerance);
}

// Reads the camera file and finds the pose like idCameraAnim::GetViewParms does
struct GameCamera
{
    struct Frame { Vector3 position, rotation; double fov; };
    int numFrames = 0, rate = 0, numCuts = 0;
    std::vector<int> cuts;
    std::vector<Frame> frames;

    explicit GameCamera(const std::string& file)
    {
        std::istringstream in(file);
        std::string word;
        while (in >> word)
        {
            if (word == "numFrames") in >> numFrames;
            else if (word == "frameRate") in >> rate;
            else if (word == "numCuts") in >> numCuts;
            else if (word == "cuts")
            {
                in >> word;
                while (in >> word && word != "}") cuts.push_back(std::stoi(word));
            }
            else if (word == "camera")
            {
                in >> word;
                Frame f;
                while (in >> word && word == "(")
                {
                    in >> f.position.x() >> f.position.y() >> f.position.z() >> word >> word;
                    in >> f.rotation.x() >> f.rotation.y() >> f.rotation.z() >> word >> f.fov;
                    frames.push_back(f);
                }
            }
        }
    }

    Vector3 positionAt(int time) const
    {
        const int frameTime = time * rate;
        int frame = frameTime / 1000;
        const double lerp = (frameTime % 1000) / 1000.0;
        for (int cut : cuts)
        {
            if (frame < cut) break;
            ++frame;
        }
        if (frame > numFrames - 2) return frames.back().position;
        return frames[frame].position * (1 - lerp) + frames[frame + 1].position * lerp;
    }
};

}

TEST(Cutscene, KeysKeepEverything)
{
    Cutscene scene;
    scene.name = "intro";
    scene.length = 12345;
    scene.start = Start::Level;
    scene.startBox = "trigger_1";
    scene.once = false;
    scene.removeMonsters = true;
    scene.camera = { cameraPoint(0, Way::Smooth, { 1, 2, 3 }, { -10, 90, 5 }), cameraPoint(2500, Way::Cut, { 4.25, 5, -6 }) };
    scene.camera[1].watch = "sarge";
    scene.camera[1].fov = 60;

    Actor actor;
    actor.entity = "sarge";
    actor.onlyInCutscene = false;
    actor.points = { actorPoint(0, Way::Stop, { 0, 0, 0 }), actorPoint(1000, Way::Straight, { 100, 0, 0 }) };
    actor.points[1].faceAhead = false;
    actor.points[1].yaw = 45;
    actor.clips = { { 500, 0, "walk" }, { 700, 3, "idle" } };
    scene.actors = { actor };

    Event sound;
    sound.type = Event::Type::Sound;
    sound.time = 1500;
    sound.entity = "sarge";
    sound.sound = "snd_hello";
    Event fade;
    fade.type = Event::Type::FadeOut;
    fade.time = 9000;
    fade.length = 1500;
    scene.events = { sound, fade };

    const auto keys = toKeys(scene);
    const auto again = fromKeys("intro", keys);

    EXPECT_EQ(toKeys(again), keys);
    EXPECT_EQ(again.length, 12345);
    EXPECT_EQ(again.camera[1].watch, "sarge");
    EXPECT_EQ(again.camera[1].move, Way::Cut);
    EXPECT_EQ(again.actors.at(0).clips.at(1).anim, "idle");
    EXPECT_FALSE(again.actors[0].points[1].faceAhead);
    EXPECT_EQ(again.events.at(0).sound, "snd_hello");
    EXPECT_EQ(again.events.at(1).length, 1500);

    // DarkRadiant drops keys without a value
    for (const auto& [key, value] : keys) EXPECT_FALSE(value.empty()) << key;
}

TEST(Cutscene, BrokenKeysAreHarmless)
{
    auto scene = fromKeys("x", { { "cutscene_length", "abc" }, { "cutscene_camera_1", "nonsense" },
        { "cutscene_camera_2", "-5 99 1" }, { "cutscene_event_1", "1 explode" }, { "cutscene_actor_1_anim_1", "1 1 x" } });

    EXPECT_EQ(scene.length, 100);
    EXPECT_EQ(scene.camera.size(), 2);
    EXPECT_TRUE(scene.events.empty());
    EXPECT_TRUE(scene.actors.empty());
}

TEST(Cutscene, CameraGoesThroughItsPoints)
{
    Cutscene scene;
    scene.camera = { cameraPoint(0, Way::Smooth, { 0, 0, 0 }, { 0, 170, 0 }),
        cameraPoint(1000, Way::Smooth, { 100, 0, 0 }, { 0, -170, 0 }), cameraPoint(3000, Way::Stop, { 100, 200, 0 }, { 0, -90, 0 }) };

    for (const auto& point : scene.camera) expectNear(scene.viewAt(point.time, {}).position, point.position);

    // The short way over 180 degrees, not all the way round
    const auto yaw = scene.viewAt(500, {}).angles.y();
    EXPECT_LT(std::abs(angleDifference(180, yaw)), 10);

    // No jerk in the middle, a stop at the end
    auto speed = [&](double t) { return (scene.viewAt(t + 1, {}).position - scene.viewAt(t, {}).position); };
    expectNear(speed(998), speed(1001), 0.005);
    EXPECT_LT(speed(2990).getLength(), 0.01);
}

// Four slow seconds and then a quick move: the curve must not swing out sideways, there may be a wall
TEST(Cutscene, CameraKeepsNearItsPoints)
{
    Cutscene scene;
    scene.length = 5000;
    const Vector3 places[] = { { -320, -200, 60 }, { 50, -225, 60 }, { 180, -60, 60 } };
    const Time times[] = { 0, 4000, 4800 };

    for (int i = 0; i < 3; ++i)
    {
        CameraPoint point;
        point.time = times[i];
        point.position = places[i];
        scene.camera.push_back(point);
    }

    for (int time = 0; time <= 4800; time += 20)
    {
        const auto position = scene.viewAt(time, {}).position;
        EXPECT_GT(position.y(), -245) << time;
        EXPECT_LT(position.x(), 200) << time;
    }
}

TEST(Cutscene, CameraWatchesAWalkingActor)
{
    Cutscene scene;
    scene.camera = { cameraPoint(0, Way::Smooth, { 0, 0, 0 }) };
    scene.camera[0].watch = "sarge";

    Actor actor;
    actor.entity = "sarge";
    actor.points = { actorPoint(0, Way::Straight, { 100, -100, -60 }), actorPoint(1000, Way::Smooth, { 100, 100, -60 }) };
    scene.actors = { actor };

    const WatchPoints watch { { "sarge", { 0, 0, 60 } } };
    EXPECT_NEAR(scene.viewAt(0, watch).angles.y(), -45, 0.01);
    EXPECT_NEAR(scene.viewAt(500, watch).angles.y(), 0, 0.01);
    EXPECT_NEAR(scene.viewAt(1000, watch).angles.y(), 45, 0.01);
}

TEST(Cutscene, ActorLooksWhereItWalks)
{
    Actor actor;
    actor.points = { actorPoint(0, Way::Stop, { 0, 0, 0 }), actorPoint(2000, Way::Stop, { 0, 200, 0 }),
        actorPoint(4000, Way::Stop, { 0, 200, 0 }), actorPoint(6000, Way::Stop, { -200, 200, 0 }) };

    EXPECT_NEAR(poseAt(actor, 0).yaw, 90, 0.01);
    EXPECT_NEAR(poseAt(actor, 1000).yaw, 90, 0.01);
    EXPECT_NEAR(poseAt(actor, 3000).yaw, 90, 0.01);
    EXPECT_NEAR(std::abs(poseAt(actor, 5000).yaw), 180, 0.01);
    expectNear(poseAt(actor, 3000).position, { 0, 200, 0 });
}

TEST(Cutscene, GameShowsTheSameCamera)
{
    Cutscene scene;
    scene.length = 4000;
    scene.camera = { cameraPoint(0, Way::Smooth, { 0, 0, 0 }), cameraPoint(900, Way::Smooth, { 90, 50, 0 }),
        cameraPoint(1500, Way::Cut, { 1000, 0, 0 }), cameraPoint(2500, Way::Smooth, { 1100, 0, 0 }),
        cameraPoint(3000, Way::Cut, { 5000, 0, 0 }) };

    const GameCamera game(makeCameraFile(scene, {}));

    EXPECT_EQ(game.numFrames, static_cast<int>(game.frames.size()));
    EXPECT_EQ(game.numCuts, 2);
    ASSERT_EQ(game.cuts.size(), 2);

    // Before, on and after the cuts: never a picture from between two shots
    for (int time = 0; time < 4000; time += 4) expectNear(game.positionAt(time), scene.viewAt(time, {}).position, 0.2);
}

TEST(Cutscene, CameraRotationIsTheGames)
{
    Cutscene scene;
    scene.length = 100;
    scene.camera = { cameraPoint(0, Way::Smooth, { 0, 0, 0 }, { 0, 90, 0 }) };

    // idAngles( 0, 90, 0 ).ToQuat() has z = -sin( 45 degrees )
    expectNear(GameCamera(makeCameraFile(scene, {})).frames[0].rotation, { 0, 0, -0.70710678 }, 1e-6);
}

TEST(Cutscene, ScriptNames)
{
    EXPECT_EQ(scriptFunction("intro_1"), "cutscene::scene_intro_1");
    EXPECT_NE(scriptFunction("a.b"), scriptFunction("a_b"));
    EXPECT_NE(scriptFunction("a.b"), scriptFunction("a-b"));
}

// The black screen would stay, because it came after the end
TEST(Cutscene, NothingHappensAfterTheEnd)
{
    Cutscene scene;
    scene.name = "intro";
    scene.length = 5000;

    Event fade;
    fade.type = Event::Type::FadeOut;
    fade.time = 6000;
    scene.events.push_back(fade);
    EXPECT_EQ(makeScript({ scene }).find("sys.fadeOut"), std::string::npos);

    // On time it is there, and is taken away again
    scene.events[0].time = 4000;
    const auto script = makeScript({ scene });
    EXPECT_NE(script.find("sys.fadeOut"), std::string::npos);
    EXPECT_NE(script.find("sys.fadeIn"), std::string::npos);
    EXPECT_NE(script.find("sys.terminate( intro_events_thread )"), std::string::npos);
}

// Making a cutscene shorter and longer again must not change anything on its timeline
TEST(Cutscene, ShorterKeepsTheTimes)
{
    Cutscene scene;
    scene.name = "intro";
    scene.length = 10000;
    scene.camera.resize(2);
    scene.camera[1].time = 8000;

    Actor actor;
    actor.entity = "guard";
    actor.points.resize(2);
    actor.points[1].time = 4000;
    actor.points[1].position = Vector3(100, 0, 0);
    scene.actors.push_back(actor);

    scene.length = 3000;
    scene.sort();
    EXPECT_EQ(scene.camera[1].time, 8000);
    EXPECT_EQ(scene.actors[0].points[1].time, 4000);

    // The guard walks as fast as before and is stopped, the camera file ends with the cutscene
    EXPECT_NE(makeScript({ scene }).find("walk( who, go + 0, go + 4,"), std::string::npos);
    EXPECT_NE(makeCameraFile(scene, {}).find("numFrames 91\n"), std::string::npos);
}

}
