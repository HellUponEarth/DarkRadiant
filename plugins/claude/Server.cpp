// Copyright (C) 2026 Dhewm3Enhanced contributors. Written by Claude (AI). License: see LICENSE.
// SPDX-License-Identifier: GPL-2.0-or-later
#include "Server.h"

#include "itextstream.h"
#include "os/fs.h"

#include <fstream>
#include <random>

namespace claude
{

namespace
{
    // Longest request. Tools take names and key values, nothing big.
    constexpr std::size_t MaxRequest = 4 << 20;

    std::string createToken()
    {
        static const char* const Digits = "0123456789abcdef";
        std::random_device random;
        std::string token;

        for (int i = 0; i < 32; ++i) token += Digits[random() & 15];

        return token;
    }
}

Server::Server(const std::string& connectionFile, Handler handler) :
    _connectionFile(connectionFile),
    _handler(std::move(handler))
{
    Bind(wxEVT_SOCKET, &Server::onConnect, this, 1);
    Bind(wxEVT_SOCKET, &Server::onClient, this, 2);
}

Server::~Server()
{
    stop();
}

bool Server::start()
{
    if (_socket) return true;

    wxIPV4address address;
    address.Hostname("127.0.0.1");
    address.Service(0); // any free port

    _socket = new wxSocketServer(address, wxSOCKET_NOWAIT);
    wxIPV4address actual;

    if (!_socket->IsOk() || !_socket->GetLocal(actual))
    {
        rError() << "Claude connection: cannot listen on this computer" << std::endl;
        stop();
        return false;
    }

    _socket->SetEventHandler(*this, 1);
    _socket->SetNotify(wxSOCKET_CONNECTION_FLAG);
    _socket->Notify(true);
    _token = createToken();

    // The file must be private before the token is in it
    std::error_code ignored;
    std::ofstream(_connectionFile, std::ios::trunc).close();
    fs::permissions(_connectionFile, fs::perms::owner_read | fs::perms::owner_write, ignored);

    std::ofstream file(_connectionFile, std::ios::trunc);
    file << Json().set("port", static_cast<int>(actual.Service())).set("token", _token).toString() << std::endl;

    if (!file)
    {
        rError() << "Claude connection: cannot write " << _connectionFile << std::endl;
        stop();
        return false;
    }

    rMessage() << "Claude connection: listening on port " << actual.Service() << std::endl;
    return true;
}

void Server::stop()
{
    while (!_clients.empty()) drop(_clients.begin()->first);

    if (!_socket) return;

    _socket->Destroy();
    _socket = nullptr;

    // A second DarkRadiant may have put its own port there
    std::string content;
    std::getline(std::ifstream(_connectionFile), content);

    if (!_token.empty() && content.find(_token) != std::string::npos)
    {
        std::error_code ignored;
        fs::remove(_connectionFile, ignored);
    }
}

void Server::onConnect(wxSocketEvent&)
{
    auto client = _socket ? _socket->Accept(false) : nullptr;
    if (!client) return;

    client->SetFlags(wxSOCKET_NOWAIT);
    client->SetTimeout(10);
    client->SetEventHandler(*this, 2);
    client->SetNotify(wxSOCKET_INPUT_FLAG | wxSOCKET_LOST_FLAG);
    client->Notify(true);
    _clients[client];
}

void Server::drop(wxSocketBase* client)
{
    if (_clients.erase(client) == 0) return;

    client->Notify(false);
    client->Destroy();
}

void Server::onClient(wxSocketEvent& ev)
{
    auto client = ev.GetSocket();
    auto found = _clients.find(client);
    if (found == _clients.end()) return;

    char data[16384];

    do
    {
        client->Read(data, sizeof(data));
        found->second.append(data, client->LastReadCount());
    } while (client->LastReadCount() > 0 && found->second.size() <= MaxRequest);

    // A tool can open a dialog and let other events in, so look the client up again for every line
    while ((found = _clients.find(client)) != _clients.end())
    {
        auto end = found->second.find('\n');

        if (end == std::string::npos)
        {
            if (found->second.size() > MaxRequest) drop(client);
            break;
        }

        auto line = found->second.substr(0, end);
        found->second.erase(0, end + 1);

        if (!answer(*client, line)) drop(client);
    }

    if (ev.GetSocketEvent() == wxSOCKET_LOST) drop(client);
}

bool Server::answer(wxSocketBase& client, const std::string& line)
{
    Json request;
    Json reply;

    // A web page can make the browser send text to a local port. That is no JSON, or has no token:
    // hang up at the first line and say nothing.
    try
    {
        request = Json::parse(line);
        if (request["token"].asString() != _token) return false;
    }
    catch (const std::runtime_error&)
    {
        return false;
    }

    reply.set("id", request["id"]);

    if (_busy)
    {
        reply.set("error", "DarkRadiant is still busy with the request before. It may be waiting for the user to answer a dialog.");
    }
    else
    {
        _busy = true;

        try
        {
            reply.set("result", _handler(request["tool"].asString(), request["args"]));
        }
        catch (const std::exception& ex)
        {
            reply.set("error", ex.what());
        }

        _busy = false;
    }

    if (_clients.count(&client) == 0) return true; // gone in the meantime

    auto text = reply.toString() + "\n";
    client.SetFlags(wxSOCKET_WAITALL | wxSOCKET_BLOCK);
    client.Write(text.data(), static_cast<wxUint32>(text.size()));
    bool sent = client.LastWriteCount() == text.size();
    client.SetFlags(wxSOCKET_NOWAIT);

    return sent;
}

}
