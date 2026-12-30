// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "EnginePreview.h"

#include "i18n.h"
#include "igame.h"
#include "itextstream.h"
#include "ui/imainframe.h"

#include <algorithm>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <fmt/format.h>
#include <wx/process.h>
#include <wx/utils.h>

#include "util/ScopedBoolLock.h"
#include "AutomationEngine.h"
#include "Dhewm3Process.h"

namespace gameconn
{

namespace
{
    constexpr int TAG_PICTURE = 1;

    // msec
    constexpr int INTERVAL_PICTURE = 5;     // while a picture is on its way
    constexpr int INTERVAL_IDLE = 250;
    constexpr int START_TIMEOUT = 120000;   // the first start with a mod can fill the engine's image cache
    constexpr int KEEP_RUNNING = 180000;    // the next look at an effect is often not far away

    constexpr int MAX_FAILURES = 2;

    // An older engine doesn't know the option and would open the game's main menu instead
    bool canDrawPreviews(const std::string& executable)
    {
        const std::string option = "com_effectPreview";

        std::ifstream file(executable, std::ios::binary);
        std::string contents((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());

        return contents.find(option) != std::string::npos;
    }

    std::string writeVector(const Vector3& v)
    {
        return fmt::format("{0:.4f} {1:.4f} {2:.4f}", v.x(), v.y(), v.z());
    }
}

EnginePreview::EnginePreview() :
    _engine(new AutomationEngine),
    _timer(this)
{
    Bind(wxEVT_TIMER, &EnginePreview::onTimer, this);
    Bind(wxEVT_END_PROCESS, &EnginePreview::onProcessEnded, this);
}

EnginePreview::~EnginePreview()
{}

bool EnginePreview::isSupported() const
{
    auto game = GlobalGameManager().currentGame();
    return game && game->hasFeature("dhewm3_link");
}

EnginePreview::State EnginePreview::getState() const
{
    return _state;
}

const std::string& EnginePreview::getProblem() const
{
    return _problem;
}

void EnginePreview::setState(State state, const std::string& problem)
{
    _state = state;
    _problem = problem;

    // A client may detach in the meantime
    for (auto* client : std::vector<game::IEnginePreviewClient*>(_clients))
    {
        if (std::find(_clients.begin(), _clients.end(), client) != _clients.end())
        {
            client->onEngineStateChanged();
        }
    }
}

void EnginePreview::retry()
{
    if (_state != State::Unavailable) return;

    if (!getDhewm3Executable(true).empty())
    {
        _failures = 0;
        setState(State::Stopped);
    }
}

void EnginePreview::attach(game::IEnginePreviewClient& client)
{
    _clients.push_back(&client);
}

void EnginePreview::detach(game::IEnginePreviewClient& client)
{
    _clients.erase(std::remove(_clients.begin(), _clients.end(), &client), _clients.end());
    if (_requestedBy == &client) _requestedBy = nullptr;

    if (_clients.empty())
    {
        _unusedSince = wxGetLocalTimeMillis();
    }
    else
    {
        _clients.back()->onEngineStateChanged(); // its turn again
    }
}

bool EnginePreview::serves(const game::IEnginePreviewClient& client) const
{
    return !_clients.empty() && _clients.back() == &client;
}

void EnginePreview::start()
{
    auto executable = getDhewm3Executable(false);

    if (executable.empty())
    {
        setState(State::Unavailable, _("the dhewm3 executable is not known"));
        return;
    }

    if (!canDrawPreviews(executable))
    {
        setState(State::Unavailable, _("this dhewm3 is too old for it"));
        return;
    }

    // Another DarkRadiant can have its own engine, and a port may still be in use after a failure
    _port = 20000 + static_cast<int>(wxGetProcessId() % 10000) + _failures;

    _process = new wxProcess(this);
    _processId = startDhewm3(executable, { "com_effectPreview", std::to_string(_port) }, _process);

    if (_processId == 0)
    {
        delete _process;
        _process = nullptr;
        setState(State::Unavailable, _("dhewm3 could not be started"));
        return;
    }

    rMessage() << "Engine preview: started " << executable << " on port " << _port << std::endl;

    _startTime = wxGetLocalTimeMillis();
    _timer.Start(INTERVAL_IDLE);
    setState(State::Starting);
}

void EnginePreview::stop()
{
    _timer.Stop();
    _requestPending = false;
    _requestedBy = nullptr;

    // Losing the connection makes the engine quit. One that never had a connection would wait for it.
    auto connected = _engine->isAlive();
    _engine->disconnect(true);

    if (_process)
    {
        if (!connected) wxKill(_processId, wxSIGKILL);

        _process->Detach(); // deletes itself when the engine has ended
        _process = nullptr;
    }
}

void EnginePreview::onFailure()
{
    stop();

    if (++_failures < MAX_FAILURES)
    {
        setState(State::Stopped); // the next request starts it again
    }
    else
    {
        rWarning() << "Engine preview: dhewm3 ended unexpectedly, see effectpreview-log.txt in its folder for log files" << std::endl;
        setState(State::Unavailable, _("dhewm3 ended unexpectedly"));
    }
}

void EnginePreview::onProcessEnded(wxProcessEvent& ev)
{
    if (!_process || ev.GetPid() != _processId) return;

    delete _process;
    _process = nullptr;
    onFailure();
}

bool EnginePreview::request(game::IEnginePreviewClient& client, const game::EnginePictureRequest& request)
{
    if (!serves(client)) return false;

    if (_state == State::Stopped) start();

    if (_state != State::Ready || _requestPending || !_engine->isAlive()) return false;

    std::string rotation;
    for (int row = 0; row < 3; ++row)
    {
        // the order of the entity key "rotation", see ParticlePreview::onModelRotationChanged
        rotation += fmt::format("{0:.6f} {1:.6f} {2:.6f} ", request.effectRotation[row * 4],
            request.effectRotation[row * 4 + 1], request.effectRotation[row * 4 + 2]);
    }

    auto message = fmt::format("message \"effect\"\ncontent:\nsize {0} {1}\ntime {2}\norigin {3}\nforward {4}\nup {5}\nfov {6}\naxis {7}\ntext\n",
        request.width, request.height, request.time, writeVector(request.viewOrigin), writeVector(request.viewForward),
        writeVector(request.viewUp), request.fov, rotation) + "{" + request.effect + "}\n";

    _requestedBy = &client;
    _requestPending = true;

    _engine->executeRequestAsync(TAG_PICTURE, message, [this](int seqno)
    {
        _requestPending = false;
        onResponse(_engine->getResponse(seqno));
    });

    _timer.Start(INTERVAL_PICTURE);
    return true;
}

void EnginePreview::onResponse(const std::string& response)
{
    game::EnginePicture picture;
    int headerLength = 0;

    if (std::sscanf(response.c_str(), "picture %d %d%n", &picture.width, &picture.height, &headerLength) == 2 &&
        response.size() == headerLength + 1 + static_cast<std::size_t>(picture.width) * picture.height * 3)
    {
        picture.pixels.assign(response.begin() + headerLength + 1, response.end());
        _failures = 0;
    }
    else
    {
        picture.error = _("the engine can't draw this effect");
        rWarning() << "Engine preview: " << response.substr(0, 200) << std::endl;
    }

    if (_requestedBy)
    {
        _requestedBy->onEnginePicture(picture);
    }
    else if (!_clients.empty())
    {
        // The one who asked is gone. The next one was turned away meanwhile and has to ask again.
        _clients.back()->onEngineStateChanged();
    }
}

void EnginePreview::onTimer(wxTimerEvent& ev)
{
    if (_thinking) return; // a client opened a dialog

    util::ScopedBoolLock lock(_thinking);

    if (_state == State::Starting)
    {
        if (_engine->connect(_port))
        {
            setState(State::Ready);
        }
        else if (wxGetLocalTimeMillis() - _startTime > START_TIMEOUT)
        {
            onFailure();
        }
        return;
    }

    if (_state != State::Ready) return;

    _engine->think();

    if (!_engine->isAlive())
    {
        onFailure();
    }
    else if (_clients.empty() && wxGetLocalTimeMillis() - _unusedSince > KEEP_RUNNING)
    {
        stop();
        setState(State::Stopped);
    }
    else if (!_requestPending && _timer.GetInterval() != INTERVAL_IDLE)
    {
        _timer.Start(INTERVAL_IDLE);
    }
}

std::string EnginePreview::getName() const
{
    return MODULE_ENGINEPREVIEW;
}

StringSet EnginePreview::getDependencies() const
{
    return { MODULE_GAMEMANAGER, MODULE_MAINFRAME };
}

void EnginePreview::initialiseModule(const IApplicationContext& ctx)
{}

void EnginePreview::shutdownModule()
{
    _clients.clear();
    stop();
    _state = State::Stopped;
}

}
