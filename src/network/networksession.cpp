#include "commlink/network/networksession.h"
#include "commlink/network/httpclient.h"
#include "commlink/network/httpserver.h"
#include "commlink/network/tcpclient.h"
#include "commlink/network/tcpserver.h"
#include "commlink/network/udpclient.h"
#include "commlink/network/udpserver.h"
#include "commlink/network/websocketclient.h"
#include "commlink/network/websocketserver.h"
#include <type_traits>

namespace {
using Protocol = NetworkSession::Protocol;
constexpr Protocol protocols[] = {Protocol::Tcp, Protocol::Udp, Protocol::WebSocket,
                                  Protocol::Http};
}

NetworkSession::NetworkSession(QObject* parent)
    : QObject(parent)
    , tcpClient(new TcpClient(this))
    , tcpServer(new TcpServer(this))
    , udpClient(new UdpClient(this))
    , udpServer(new UdpServer(this))
    , wsClient(new WebSocketClient(this))
    , wsServer(new WebSocketServer(this))
    , httpClient(new HttpClient(this))
    , httpServer(new HttpServer(this))
{
    const auto wireTransport = [this](auto* adapter, Transport transport, auto messageSignal) {
        using Adapter = std::remove_pointer_t<decltype(adapter)>;
        connect(adapter, messageSignal, this,
                [this, transport](const DataMessage& message, const QString& source,
                                  const QString& timestamp) {
                    emit messageReceived(transport, message, source, timestamp);
                });
        connect(adapter, &Adapter::errorOccurred, this,
                [this, transport](const QString& error) { emit errorOccurred(transport, error); });
    };
    const auto wireClient = [this, &wireTransport](auto* client, Protocol protocol,
                                                  auto messageSignal) {
        using Client = std::remove_pointer_t<decltype(client)>;
        wireTransport(client, {protocol, Side::Client}, messageSignal);
        connect(client, &Client::connected, this, &NetworkSession::clientStateChanged);
        connect(client, &Client::disconnected, this, [this, protocol] {
            emit clientStateChanged();
            emit clientDisconnected(protocol);
        });
    };
    const auto wireServer = [this, &wireTransport](auto* server, Protocol protocol,
                                                  auto messageSignal) {
        using Server = std::remove_pointer_t<decltype(server)>;
        wireTransport(server, {protocol, Side::Server}, messageSignal);
        connect(server, &Server::clientConnected, this, &NetworkSession::peerConnected);
        connect(server, &Server::clientDisconnected, this, &NetworkSession::peerDisconnected);
    };

    wireClient(tcpClient, Protocol::Tcp, &TcpClient::messageReceived);
    connect(tcpClient, &TcpClient::inviteCreated, this, &NetworkSession::tcpInviteCreated);
    connect(tcpClient, &TcpClient::invitePaired, this, &NetworkSession::tcpInvitePaired);
    connect(tcpClient, &TcpClient::inviteFailed, this, &NetworkSession::tcpInviteFailed);
    wireClient(udpClient, Protocol::Udp, &UdpClient::messageReceived);
    wireClient(wsClient, Protocol::WebSocket, &WebSocketClient::messageReceived);
    wireClient(httpClient, Protocol::Http, &HttpClient::responseReceived);
    wireServer(tcpServer, Protocol::Tcp, &TcpServer::messageReceived);
    wireTransport(udpServer, {Protocol::Udp, Side::Server}, &UdpServer::messageReceived);
    connect(udpServer, &UdpServer::peerDiscovered, this, &NetworkSession::peerConnected);
    wireServer(wsServer, Protocol::WebSocket, &WebSocketServer::messageReceived);
    wireServer(httpServer, Protocol::Http, &HttpServer::messageReceived);
    connect(wsClient, &WebSocketClient::diagnostic, this, &NetworkSession::webSocketDiagnostic);
    connect(httpClient, &HttpClient::requestQueued, this, &NetworkSession::httpRequestQueued);
    connect(httpClient, &HttpClient::responseForRequest, this,
            &NetworkSession::httpResponseForRequest);
    connect(httpClient, &HttpClient::requestFailed, this, &NetworkSession::httpRequestFailed);
    connect(httpClient, &HttpClient::responseInspected, this, &NetworkSession::httpResponseInspected);
    connect(httpClient, &HttpClient::pollingStopped, this, &NetworkSession::httpPollingStopped);
}

QString NetworkSession::protocolName(Protocol protocol)
{
    switch (protocol) {
    case Protocol::Tcp: return "TCP";
    case Protocol::Udp: return "UDP";
    case Protocol::WebSocket: return "WebSocket";
    case Protocol::Http: return "HTTP";
    }
    return {};
}

bool NetworkSession::connectClient(Protocol protocol, const QString& host, quint16 port,
                                   DataFormatType format)
{
    switch (protocol) {
    case Protocol::Tcp:
        tcpClient->setFormat(format);
        tcpClient->connectToHost(host, port);
        return true;
    case Protocol::Udp:
        udpClient->setFormat(format);
        return udpClient->connectToHost(host, port);
    case Protocol::WebSocket:
        wsClient->setFormat(format);
        wsClient->connectToServer(host);
        return true;
    case Protocol::Http:
        httpClient->setFormat(format);
        httpClient->setConnected(true);
        return true;
    }
    return false;
}

QString NetworkSession::connectTcpInvite(const QUrl& relay, const QString& code, DataFormatType format)
{
    tcpClient->setFormat(format);
    return tcpClient->connectWithInvite(relay, code);
}

QString NetworkSession::tcpInviteEndpoint() const
{
    return tcpClient->inviteEndpoint();
}

void NetworkSession::disconnectClient(Protocol protocol)
{
    switch (protocol) {
    case Protocol::Tcp: tcpClient->disconnect(); break;
    case Protocol::Udp: udpClient->disconnect(); break;
    case Protocol::WebSocket: wsClient->disconnect(); break;
    case Protocol::Http: httpClient->disconnect(); break;
    }
}

void NetworkSession::disconnectClients(bool connectedOnly)
{
    for (const auto protocol : protocols) {
        if (!connectedOnly || isClientConnected(protocol))
            disconnectClient(protocol);
    }
}

bool NetworkSession::isClientConnected(Protocol protocol) const
{
    switch (protocol) {
    case Protocol::Tcp: return tcpClient->isConnected();
    case Protocol::Udp: return udpClient->isConnected();
    case Protocol::WebSocket: return wsClient->isConnected();
    case Protocol::Http: return httpClient->isConnected();
    }
    return false;
}

bool NetworkSession::hasConnectedClient() const
{
    return tcpClient->isConnected() || udpClient->isConnected() ||
           wsClient->isConnected() || httpClient->isConnected();
}

bool NetworkSession::startServer(Protocol protocol, quint16 port, const QHostAddress& address,
                                 DataFormatType format)
{
    switch (protocol) {
    case Protocol::Tcp:
        tcpServer->setFormat(format);
        return tcpServer->startServer(port, address);
    case Protocol::Udp:
        udpServer->setFormat(format);
        return udpServer->startServer(port, address);
    case Protocol::WebSocket:
        wsServer->setFormat(format);
        return wsServer->startServer(port, address);
    case Protocol::Http:
        httpServer->setFormat(format);
        return httpServer->startServer(port, address);
    }
    return false;
}

void NetworkSession::stopServer(Protocol protocol)
{
    switch (protocol) {
    case Protocol::Tcp: tcpServer->stopServer(); break;
    case Protocol::Udp: udpServer->stopServer(); break;
    case Protocol::WebSocket: wsServer->stopServer(); break;
    case Protocol::Http: httpServer->stopServer(); break;
    }
}

void NetworkSession::stopServers()
{
    for (const auto protocol : protocols) {
        if (isServerListening(protocol))
            stopServer(protocol);
    }
}

bool NetworkSession::isServerListening(Protocol protocol) const
{
    switch (protocol) {
    case Protocol::Tcp: return tcpServer->isListening();
    case Protocol::Udp: return udpServer->isListening();
    case Protocol::WebSocket: return wsServer->isListening();
    case Protocol::Http: return httpServer->isListening();
    }
    return false;
}

bool NetworkSession::hasListeningServer() const
{
    return tcpServer->isListening() || udpServer->isListening() ||
           wsServer->isListening() || httpServer->isListening();
}

bool NetworkSession::sendToRemote(Protocol protocol, const DataMessage& message)
{
    if (!isClientConnected(protocol))
        return false;
    switch (protocol) {
    case Protocol::Tcp: tcpClient->sendMessage(message); return true;
    case Protocol::Udp: udpClient->sendMessage(message); return true;
    case Protocol::WebSocket: wsClient->sendMessage(message); return true;
    case Protocol::Http: return false; // HTTP requires a URL and method per request.
    }
    return false;
}

bool NetworkSession::broadcast(Protocol protocol, const DataMessage& message)
{
    if (!isServerListening(protocol))
        return false;
    switch (protocol) {
    case Protocol::Tcp: tcpServer->sendToAll(message); return true;
    case Protocol::Udp: udpServer->sendToAll(message); return true;
    case Protocol::WebSocket: wsServer->sendToAll(message); return true;
    case Protocol::Http: httpServer->queueMessageForAll(message); return true;
    }
    return false;
}

bool NetworkSession::sendToPeer(Protocol protocol, const QString& peer, const DataMessage& message)
{
    if (!isServerListening(protocol))
        return false;
    switch (protocol) {
    case Protocol::Tcp:
        if (auto* client = tcpServer->findClientByAddress(peer)) {
            tcpServer->sendToClient(client, message);
            return true;
        }
        break;
    case Protocol::Udp: {
        const int colon = peer.lastIndexOf(':');
        if (colon > 0) {
            udpServer->sendTo(QHostAddress(peer.left(colon)), peer.mid(colon + 1).toUShort(),
                              message);
            return true;
        }
        break;
    }
    case Protocol::WebSocket:
        if (auto* client = wsServer->findClientByAddress(peer)) {
            wsServer->sendToClient(client, message);
            return true;
        }
        break;
    case Protocol::Http:
        if (auto* client = httpServer->findClientByAddress(peer)) {
            httpServer->queueMessageForClient(client, message);
            return true;
        }
        break;
    }
    return false;
}

quint64 NetworkSession::sendHttpRequest(QString url, const QString& method,
                                        const DataMessage& message)
{
    if (!url.startsWith("http://") && !url.startsWith("https://"))
        url.prepend("http://");
    for (auto verb : {HttpClient::GET, HttpClient::PUT, HttpClient::DELETE, HttpClient::PATCH,
                      HttpClient::HEAD, HttpClient::OPTIONS}) {
        if (method == HttpClient::methodToString(verb))
            return httpClient->sendRequest(url, verb, message);
    }
    return httpClient->sendRequest(url, HttpClient::POST, message);
}

void NetworkSession::setFormat(DataFormatType format)
{
    tcpClient->setFormat(format);
    tcpServer->setFormat(format);
    udpClient->setFormat(format);
    udpServer->setFormat(format);
    wsClient->setFormat(format);
    wsServer->setFormat(format);
    httpClient->setFormat(format);
    httpServer->setFormat(format);
}

void NetworkSession::configureTcp(StreamFramer::Mode framing, const QByteArray& delimiter,
                                  bool keepAlive)
{
    tcpClient->setFraming(framing, delimiter);
    tcpServer->setFraming(framing, delimiter);
    tcpClient->setKeepAlive(keepAlive);
    tcpServer->setKeepAlive(keepAlive);
}

void NetworkSession::configureHttp(int timeout, const QList<QPair<QString, QString>>& headers)
{
    httpClient->clearHeaders();
    httpClient->setTimeout(timeout);
    for (const auto& header : headers)
        httpClient->addHeader(header.first, header.second);
}

void NetworkSession::setWebSocketPingInterval(int milliseconds)
{
    wsClient->setPingInterval(milliseconds);
}

void NetworkSession::startHttpPolling(const QString& url)
{
    httpClient->startPolling(url);
}

void NetworkSession::stopHttpPolling()
{
    httpClient->stopPolling();
}
