// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "ienginepreview.h"

#include <memory>
#include <vector>
#include <wx/event.h>
#include <wx/timer.h>

class wxProcess;
class wxProcessEvent;

namespace gameconn
{

class AutomationEngine;

/**
 * Runs dhewm3 with com_effectPreview: hidden, without a game, drawing one picture per request.
 * The engine's side is neo/framework/EffectPreview.cpp. It quits on its own when the connection ends.
 */
class EnginePreview :
    public wxEvtHandler, // must be inherited first, according to wxWidgets docs
    public game::IEnginePreview
{
private:
    std::unique_ptr<AutomationEngine> _engine;
    wxTimer _timer;
    bool _thinking = false;

    State _state = State::Stopped;
    std::string _problem;
    int _failures = 0; // since the last picture

    // The engine's process, which tells us when it ended
    wxProcess* _process = nullptr;
    long _processId = 0;
    int _port = 0;
    wxLongLong _startTime;
    wxLongLong _unusedSince;

    std::vector<game::IEnginePreviewClient*> _clients;
    game::IEnginePreviewClient* _requestedBy = nullptr;
    bool _requestPending = false;

public:
    EnginePreview();
    ~EnginePreview();

    // IEnginePreview
    bool isSupported() const override;
    State getState() const override;
    const std::string& getProblem() const override;
    void retry() override;
    void attach(game::IEnginePreviewClient& client) override;
    void detach(game::IEnginePreviewClient& client) override;
    bool serves(const game::IEnginePreviewClient& client) const override;
    bool request(game::IEnginePreviewClient& client, const game::EnginePictureRequest& request) override;

    // RegisterableModule
    std::string getName() const override;
    StringSet getDependencies() const override;
    void initialiseModule(const IApplicationContext& ctx) override;
    void shutdownModule() override;

private:
    void start();
    void stop();
    void onFailure();
    void setState(State state, const std::string& problem = {});
    void onTimer(wxTimerEvent& ev);
    void onProcessEnded(wxProcessEvent& ev);
    void onResponse(const std::string& response);
};

}
