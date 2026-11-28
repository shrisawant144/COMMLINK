#pragma once

#include "commlink/core/dataformat.h"
#include "commlink/core/streamframer.h"
#include <QList>
#include <QMetaType>
#include <QObject>
#include <QPair>
#include <QVariant>

class HttpClient;
class HttpServer;
class QHostAddress;
class TcpClient;
class TcpServer;
class UdpClient;
class UdpServer;
class WebSocketClient;
class WebSocketServer;

// Owns protocol adapters and routes traffic independently of the UI.
class NetworkSession : public QObject {
    Q_OBJECT

public:
    enum class Protocol { Tcp, Udp, WebSocket, Http };
    Q_ENUM(Protocol)
    enum class Side { Client, Server };
    Q_ENUM(Side)
    struct Transport {
        Protocol protocol;
        Side side;

        bool operator==(const Transport& other) const {
            return protocol == other.protocol && side == other.side;
        }
    };

    explicit NetworkSession(QObject* parent = nullptr);
    static QString protocolName(Protocol protocol);

    bool connectClient(Protocol protocol, const QString& host, quint16 port, DataFormatType format);
    QString connectTcpInvite(const QUrl& relay, const QString& code, DataFormatType format);
    QString tcpInviteEndpoint() const;
    void disconnectClient(Protocol protocol);
    void disconnectClients(bool connectedOnly = false);
    bool isClientConnected(Protocol protocol) const;
    bool hasConnectedClient() const;

    bool startServer(Protocol protocol, quint16 port, const QHostAddress& address,
                     DataFormatType format);
    void stopServer(Protocol protocol);
    void stopServers();
    bool isServerListening(Protocol protocol) const;
    bool hasListeningServer() const;

    // The bool send methods report route availability. Adapter errors arrive via errorOccurred.
    bool sendToRemote(Protocol protocol, const DataMessage& message);
    bool broadcast(Protocol protocol, const DataMessage& message);
    bool sendToPeer(Protocol protocol, const QString& peer, const DataMessage& message);
    quint64 sendHttpRequest(QString url, const QString& method, const DataMessage& message);

    void setFormat(DataFormatType format);
    void configureTcp(StreamFramer::Mode framing, const QByteArray& delimiter, bool keepAlive);
    void configureHttp(int timeout, const QList<QPair<QString, QString>>& headers);
    void setWebSocketPingInterval(int milliseconds);
    void startHttpPolling(const QString& url);
    void stopHttpPolling();

signals:
    void clientStateChanged();
    void clientDisconnected(NetworkSession::Protocol protocol);
    void tcpInviteCreated(const QString& code);
    void tcpInvitePaired();
    void tcpInviteFailed(const QString& reason);
    void peerConnected(const QString& peer);
    void peerDisconnected(const QString& peer);
    void messageReceived(NetworkSession::Transport transport, const DataMessage& message, const QString& source,
                         const QString& timestamp);
    void errorOccurred(NetworkSession::Transport transport, const QString& error);
    void webSocketDiagnostic(const QString& description);
    void httpRequestQueued(quint64 id, const DataMessage& message, const QString& method,
                           const QString& url, bool polling);
    void httpResponseForRequest(quint64 id, const QByteArray& body);
    void httpRequestFailed(quint64 id, const QString& error);
    void httpResponseInspected(const QByteArray& payload, const QString& url, int status,
                               const QVariantMap& headers, qint64 elapsed, const QString& error,
                               bool complete);
    void httpPollingStopped(const QString& reason);

private:
    TcpClient* const tcpClient;
    TcpServer* const tcpServer;
    UdpClient* const udpClient;
    UdpServer* const udpServer;
    WebSocketClient* const wsClient;
    WebSocketServer* const wsServer;
    HttpClient* const httpClient;
    HttpServer* const httpServer;
};

Q_DECLARE_METATYPE(NetworkSession::Transport)
