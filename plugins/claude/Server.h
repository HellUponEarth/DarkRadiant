// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "Json.h"

#include <functional>
#include <map>
#include <memory>
#include <wx/event.h>
#include <wx/socket.h>

namespace claude
{

// Listens on this computer only (127.0.0.1) and answers one JSON request per line:
//
//   {"token": "...", "id": 1, "tool": "find_entities", "args": {...}}
//   {"id": 1, "result": {...}}   or   {"id": 1, "error": "..."}
//
// Port and token are new every time. They are written to a file in the user's settings folder,
// so only programs that can read the user's own files can connect.
//
// Everything runs on the main thread, from the event loop, as the scene must not be touched from elsewhere.
class Server : public wxEvtHandler
{
public:
    // Runs one tool. An exception becomes the error of the answer.
    using Handler = std::function<Json(const std::string& tool, const Json& args)>;

    Server(const std::string& connectionFile, Handler handler);
    ~Server();

    bool start();
    void stop();

private:
    void onConnect(wxSocketEvent& ev);
    void onClient(wxSocketEvent& ev);
    void drop(wxSocketBase* client);

    // False if the sender is not allowed to talk to us
    bool answer(wxSocketBase& client, const std::string& line);

    std::string _connectionFile;
    Handler _handler;
    std::string _token;
    wxSocketServer* _socket = nullptr;

    // What each client has sent since its last full line
    std::map<wxSocketBase*, std::string> _clients;

    // A tool is running. It may open a dialog, and the event loop goes on behind that.
    bool _busy = false;
};

}
