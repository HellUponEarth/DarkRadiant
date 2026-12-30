// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "imodule.h"
#include "math/Matrix4.h"
#include "math/Vector3.h"

#include <string>
#include <vector>

/**
 * Pictures of particle effects drawn by the game engine itself (dhewm3), which runs hidden in the
 * background for as long as they are needed. The editor can't draw them on its own: smoke and fire
 * are a simulation in the engine's renderer, and a copy of it here would soon look different.
 */
namespace game
{

struct EnginePicture
{
    int width = 0;
    int height = 0;

    // RGB, three bytes each, the bottom row first (like glDrawPixels wants it)
    std::vector<unsigned char> pixels;

    // Not empty if the engine couldn't draw the effect
    std::string error;
};

struct EnginePictureRequest
{
    int width = 0;
    int height = 0;

    // msec since the start of the effect
    std::size_t time = 0;

    Vector3 viewOrigin;
    Vector3 viewForward;
    Vector3 viewUp;
    double fov = 60; // horizontal, degrees

    Matrix4 effectRotation = Matrix4::getIdentity();

    // The contents of the particle declaration, without its name and the outer braces
    std::string effect;

    bool operator==(const EnginePictureRequest& other) const
    {
        return width == other.width && height == other.height && time == other.time &&
            viewOrigin == other.viewOrigin && viewForward == other.viewForward && viewUp == other.viewUp &&
            fov == other.fov && effectRotation == other.effectRotation && effect == other.effect;
    }
};

class IEnginePreviewClient
{
public:
    virtual ~IEnginePreviewClient() {}

    // Both are called from the main thread's event loop, never from within IEnginePreview::request
    virtual void onEnginePicture(EnginePicture& picture) = 0;
    virtual void onEngineStateChanged() = 0;
};

class IEnginePreview :
    public RegisterableModule
{
public:
    enum class State
    {
        Unavailable, // see getProblem()
        Stopped,     // starts with the first request
        Starting,
        Ready,
    };

    // False if the current game doesn't run on our engine
    virtual bool isSupported() const = 0;

    virtual State getState() const = 0;

    // Why the state is Unavailable, for the user
    virtual const std::string& getProblem() const = 0;

    // Try again after a problem. Asks the user for the engine's executable if it isn't known.
    virtual void retry() = 0;

    // The engine has one simulation, so only the client that was attached last is served.
    // It is stopped a while after the last client was detached.
    virtual void attach(IEnginePreviewClient& client) = 0;
    virtual void detach(IEnginePreviewClient& client) = 0;

    virtual bool serves(const IEnginePreviewClient& client) const = 0;

    // Returns false if the engine isn't ready, is still busy with the previous request, or serves another client
    virtual bool request(IEnginePreviewClient& client, const EnginePictureRequest& request) = 0;
};

}

constexpr const char* const MODULE_ENGINEPREVIEW = "EnginePreview";

inline game::IEnginePreview& GlobalEnginePreview()
{
    static module::InstanceReference<game::IEnginePreview> _reference(MODULE_ENGINEPREVIEW);
    return _reference;
}
