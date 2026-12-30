// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "GameFiles.h"

#include "math/FloatTools.h"

#include <fmt/format.h>

#include <algorithm>
#include <cctype>
#include <cmath>

namespace cutscene
{

namespace
{

// The rotation as the camera file has it: x, y, z of a quaternion whose w is positive.
// Same sums as idAngles::ToQuat and idQuat::ToCQuat.
Vector3 compressedRotation(const Vector3& angles)
{
    const double pitch = degrees_to_radians(angles[0]) * 0.5;
    const double yaw = degrees_to_radians(angles[1]) * 0.5;
    const double roll = degrees_to_radians(angles[2]) * 0.5;

    const double sx = std::sin(roll), cx = std::cos(roll);
    const double sy = std::sin(pitch), cy = std::cos(pitch);
    const double sz = std::sin(yaw), cz = std::cos(yaw);

    const Vector3 q(cx * sy * sz - sx * cy * cz, -cx * sy * cz - sx * cy * sz, sx * sy * cz - cx * cy * sz);
    const double w = cx * cy * cz + sx * sy * sz;

    return w < 0 ? -q : q;
}

// A script name can only have letters, digits and underscores. Other characters become their number,
// so that two entities never get the same name here: one double name and the whole script is refused.
std::string scriptName(const std::string& name)
{
    std::string result;
    for (unsigned char c : name)
    {
        if (c < 128 && (std::isalpha(c) || c == '_' || (std::isdigit(c) && !result.empty()))) result += static_cast<char>(c);
        else result += fmt::format("_{:02x}", c);
    }
    return result;
}

std::string quoted(const std::string& text)
{
    std::string result = "\"";
    for (char c : text) if (c != '"' && c != '\\' && c != '\n') result += c;
    return result + "\"";
}

std::string vectorText(const Vector3& value) { return "'" + numbers(value) + "'"; }
std::string seconds(double time) { return number(time / 1000.0); }

const char* const Helpers = R"(	// At 120 game steps a second the camera moves in every step, but a script only goes on in every second one,
	// unless its function asks for sys.getFrameTime(). Without it an actor would jerk in the picture of a moving camera.

	// waits until a moment, however long the last thing took
	void until( float moment ) {
		float left;
		sys.getFrameTime();	// goes on in every step
		left = moment - sys.getTime();
		if ( left > 0 ) {
			sys.wait( left );
		}
	}

	// moves an actor along a curve
	void walk( entity who, float begin, float end, vector p0, vector p1, vector speed0, vector speed1 ) {
		float u;
		float v;
		sys.getFrameTime();	// goes on in every step
		until( begin );
		while ( sys.getTime() < end ) {
			u = ( sys.getTime() - begin ) / ( end - begin );
			v = 1 - u;
			who.setOrigin( p0 * ( v * v * ( 1 + 2 * u ) ) + p1 * ( u * u * ( 1 + 2 * v ) ) + speed0 * ( u * v * v ) - speed1 * ( u * u * v ) );
			sys.waitFrame();
		}
		who.setOrigin( p1 );
	}

	// turns an actor from one heading to another
	void turn( entity who, float begin, float end, float yaw0, float yaw1 ) {
		vector angles;
		angles = '0 0 0';
		sys.getFrameTime();	// goes on in every step
		until( begin );
		while ( sys.getTime() < end ) {
			angles_y = yaw0 + ( yaw1 - yaw0 ) * ( sys.getTime() - begin ) / ( end - begin );
			who.setAngles( angles );
			sys.waitFrame();
		}
		angles_y = yaw1;
		who.setAngles( angles );
	}

	// starts the next animation of a func_animate, cycle -1 = again and again
	void play( entity who, string cycle ) {
		who.setKey( "cycle", cycle );
		sys.trigger( who );
	}
)";

struct Turn
{
    double begin, end;
    double from, to;
};

// The headings of an actor as few straight pieces
std::vector<Turn> findTurns(const Actor& actor, Time length)
{
    constexpr double Step = 50;         // milliseconds between two looks
    constexpr double Tolerance = 0.75;  // degrees nobody sees

    struct Sample { double time, yaw; };
    std::vector<Sample> samples;

    const double end = std::min(length, actor.points.back().time);
    for (double time = 0; ; time = std::min(time + Step, end))
    {
        const double yaw = poseAt(actor, time).yaw;
        samples.push_back({ time, samples.empty() ? yaw : samples.back().yaw + angleDifference(samples.back().yaw, yaw) });
        if (time >= end) break;
    }

    std::vector<Turn> turns;

    for (std::size_t first = 0; first + 1 < samples.size(); )
    {
        auto last = first + 1;

        // As far as one straight piece passes close to all samples in between
        auto fits = [&](std::size_t candidate)
        {
            for (auto n = first + 1; n < candidate; ++n)
            {
                const double u = (samples[n].time - samples[first].time) / (samples[candidate].time - samples[first].time);
                const double yaw = samples[first].yaw + (samples[candidate].yaw - samples[first].yaw) * u;
                if (std::abs(yaw - samples[n].yaw) > Tolerance) return false;
            }
            return true;
        };

        while (last + 1 < samples.size() && fits(last + 1)) ++last;

        if (std::abs(samples[last].yaw - samples[first].yaw) > 0.01)
        {
            turns.push_back({ samples[first].time, samples[last].time, samples[first].yaw, samples[last].yaw });
        }
        first = last;
    }

    return turns;
}

std::string makeActorScript(const Actor& actor, const std::string& name, Time length)
{
    const std::string who = "\t\tentity who;\n\t\twho = sys.getEntity( " + quoted(actor.entity) + " );\n";
    std::string text;

    if (!actor.points.empty())
    {
        const auto pose = poseAt(actor, 0);

        text += "\tvoid " + name + "_walk( float go ) {\n" + who;
        text += "\t\twho.setOrigin( " + vectorText(pose.position) + " );\n";

        for (std::size_t i = 0; i + 1 < actor.points.size(); ++i)
        {
            const auto& next = actor.points[i + 1];

            if (next.move == Way::Cut)
            {
                text += "\t\tuntil( go + " + seconds(next.time) + " );\n\t\twho.setOrigin( " + vectorText(next.position) + " );\n";
                continue;
            }

            const auto curve = curveAfter(actor, i);
            if (next.time <= actor.points[i].time || (curve.to - curve.from).getLength() < 0.01) continue;

            text += "\t\twalk( who, go + " + seconds(actor.points[i].time) + ", go + " + seconds(next.time) + ", " +
                vectorText(curve.from) + ", " + vectorText(curve.to) + ", " +
                vectorText(curve.tangentFrom) + ", " + vectorText(curve.tangentTo) + " );\n";
        }

        text += "\t}\n\n\tvoid " + name + "_turn( float go ) {\n" + who;
        text += "\t\twho.setAngles( '0 " + number(pose.yaw) + " 0' );\n";

        for (const auto& turn : findTurns(actor, length))
        {
            text += "\t\tturn( who, go + " + seconds(turn.begin) + ", go + " + seconds(turn.end) + ", " +
                number(turn.from) + ", " + number(turn.to) + " );\n";
        }

        text += "\t}\n\n";
    }

    if (!actor.clips.empty())
    {
        text += "\tvoid " + name + "_play( float go ) {\n" + who;

        for (const auto& clip : actor.clips)
        {
            text += "\t\tuntil( go + " + seconds(clip.time) + " );\n\t\tplay( who, " +
                quoted(clip.repeats == AnimClip::UntilNext ? "-1" : std::to_string(clip.repeats)) + " );\t// " + clip.anim + "\n";
        }

        text += "\t}\n\n";
    }

    return text;
}

std::string makeEventLine(const Event& event)
{
    const auto entity = "sys.getEntity( " + quoted(event.entity) + " )";

    switch (event.type)
    {
    case Event::Type::Trigger: return event.entity.empty() ? "" : "sys.trigger( " + entity + " );";
    case Event::Type::Show:    return event.entity.empty() ? "" : "who = " + entity + ";\n\t\twho.show();";
    case Event::Type::Hide:    return event.entity.empty() ? "" : "who = " + entity + ";\n\t\twho.hide();";
    case Event::Type::Music:   return event.sound.empty() ? "" : "sys.music( " + quoted(event.sound) + " );";
    case Event::Type::FadeOut: return "sys.fadeOut( '0 0 0', " + seconds(event.length) + " );";
    case Event::Type::FadeIn:  return "sys.fadeIn( '0 0 0', " + seconds(event.length) + " );";
    case Event::Type::Sound:
        // Without anybody to make it, it is heard everywhere
        if (event.sound.empty()) return "";
        if (event.entity.empty()) return "sys.music( " + quoted(event.sound) + " );";
        return "who = " + entity + ";\n\t\twho.startSoundShader( " + quoted(event.sound) + ", SND_CHANNEL_VOICE );";
    }
    return "";
}

std::string makeSceneScript(const Cutscene& scene)
{
    const auto name = scriptName(scene.name);
    std::string text = "\n\t// ---- " + scene.name + " ----\n\n\tfloat " + name + "_running;\n\n";
    std::string start;
    std::string stop;
    std::string finish;

    // A cutscene can be shorter than what is on its timeline. What still goes on at the end stops there.
    const auto run = [&](const std::string& function)
    {
        text += "\tfloat " + function + "_thread;\n";
        start += "\t\t" + function + "_thread = thread " + function + "( go );\n";
        stop += "\t\tsys.terminate( " + function + "_thread );\n";
    };

    for (std::size_t i = 0; i < scene.actors.size(); ++i)
    {
        const auto& actor = scene.actors[i];
        const auto actorName = name + "_actor" + std::to_string(i + 1);

        text += makeActorScript(actor, actorName, scene.length);

        if (!actor.points.empty())
        {
            run(actorName + "_walk");
            run(actorName + "_turn");
        }

        if (!actor.clips.empty())
        {
            run(actorName + "_play");

            // After its last animation a func_animate hides at the next trigger and is back at the first one,
            // ready for another time
            finish += "\t\twho = sys.getEntity( " + quoted(actor.entity) + " );\n\t\tsys.trigger( who );\n";
            finish += actor.onlyInCutscene ? "\t\twho.hide();\n" : "\t\twho.show();\n";
        }
        else if (actor.onlyInCutscene)
        {
            // Without an animation nothing else would show it
            const auto who = "\t\twho = sys.getEntity( " + quoted(actor.entity) + " );\n";
            start += who + "\t\twho.show();\n";
            finish += who + "\t\twho.hide();\n";
        }
    }

    std::string lines;
    bool dark = false;

    for (const auto& event : scene.events)
    {
        const auto line = makeEventLine(event);
        if (line.empty() || event.time > scene.length) continue;

        lines += "\t\tuntil( go + " + seconds(event.time) + " );\n\t\t" + line + "\n";
        if (event.type == Event::Type::FadeOut) dark = true;
        if (event.type == Event::Type::FadeIn) dark = false;
    }

    if (!lines.empty())
    {
        text += "\tvoid " + name + "_events( float go ) {\n\t\tentity who;\n" + lines + "\t}\n\n";
        run(name + "_events");
    }

    // Nobody can play on a black screen
    if (dark) finish += "\t\tsys.fadeIn( '0 0 0', 0.5 );\n";

    const auto camera = "sys.getEntity( " + quoted(scene.name) + " )";

    text += "\tvoid scene_" + name + "() {\n\t\tfloat go;\n\t\tentity who;\n"
        "\t\tif ( " + name + "_running ) {\n\t\t\treturn;\n\t\t}\n"
        "\t\t" + name + "_running = 1;\n"
        "\t\tgo = sys.getTime();\n" + start +
        "\t\tsys.trigger( " + camera + " );\n"
        "\t\tsys.waitFor( " + camera + " );\n"
        "\t\tuntil( go + " + seconds(scene.length) + " );\n"
        "\t\tsys.waitFrame();\n" + stop + finish +
        "\t\t" + name + "_running = 0;\n\t}\n";

    return text;
}

}

std::string scriptFunction(const std::string& sceneName)
{
    return "cutscene::scene_" + scriptName(sceneName);
}

std::string makeCameraFile(const Cutscene& scene, const WatchPoints& watch)
{
    const auto toFrame = [](Time time) { return static_cast<int>(std::lround(time * CameraRate / 1000.0)); };
    const int end = std::max(1, toFrame(scene.length));
    const auto shots = scene.shots();

    std::string cuts;
    std::string frames;
    int numCuts = 0;
    int numFrames = 0;
    int frame = 0;

    for (std::size_t shot = 0; shot < shots.size(); ++shot)
    {
        const bool last = shot + 1 >= shots.size();
        const int shotEnd = last ? end : std::min(end, toFrame(shots[shot + 1]));

        // Shorter than a picture
        if (shotEnd <= frame) continue;

        // The game skips the picture that a cut names. It is the end of the old shot, the next one the start of the new.
        for (; ; ++frame)
        {
            double time = std::max(frame * 1000.0 / CameraRate, static_cast<double>(shots[shot]));
            if (!last) time = std::min(time, static_cast<double>(shots[shot + 1]));

            const auto view = scene.viewInShot(shot, time, watch);
            frames += "\t( " + numbers(view.position, 6) + " ) ( " + numbers(compressedRotation(view.angles), 9) + " ) " +
                number(view.fov, 5) + "\n";
            ++numFrames;

            if (frame == shotEnd) break;
        }

        if (shotEnd < end)
        {
            cuts += "\t" + std::to_string(numFrames - 1) + "\n";
            ++numCuts;
        }
        else break;
    }

    return "MD5Version 10\ncommandline \"DarkRadiant cutscene editor\"\n\nnumFrames " + std::to_string(numFrames) +
        "\nframeRate " + std::to_string(CameraRate) + "\nnumCuts " + std::to_string(numCuts) +
        "\n\ncuts {\n" + cuts + "}\n\ncamera {\n" + frames + "}\n";
}

std::string makeScript(const std::vector<Cutscene>& scenes)
{
    std::string text = std::string(ScriptMark) +
        "\n// It is written again with every save of the map: change the cutscenes there, not here.\n\nnamespace cutscene {\n\n" + Helpers;

    for (const auto& scene : scenes) text += makeSceneScript(scene);
    text += "}\n";
    return text;
}

}
