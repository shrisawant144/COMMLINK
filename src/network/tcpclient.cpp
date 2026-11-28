#include "commlink/network/tcpclient.h"
#include <QDateTime>
#include <QRegularExpression>
#include <QSslSocket>
#include <utility>

namespace {
constexpr int inviteHandshakeTimeoutMs = 10000;
constexpr int inviteWaitTimeoutMs = 310000;
constexpr qint64 maxInviteLine = 128;

bool validInviteCode(const QString& code) {
    static const QRegularExpression pattern(QStringLiteral("\\A[A-Za-z0-9_-]{24}\\z"));
    return pattern.match(code).hasMatch();
}
}

TcpClient::TcpClient(QObject *parent) 
    : QObject(parent), m_format(DataFormatType::JSON), m_connected(false) {
    m_socket = new QSslSocket(this);
    m_socket->setReadBufferSize(StreamFramer::MaximumPayload + 32);
    m_connectionTimer = new QTimer(this);
    m_connectionTimer->setSingleShot(true);
    
    connect(m_socket, &QTcpSocket::connected, this, &TcpClient::onConnected);
    connect(m_socket, &QSslSocket::encrypted, this, &TcpClient::sendInviteRequest);
    connect(m_socket, &QTcpSocket::disconnected, this, &TcpClient::onDisconnected);
    connect(m_socket, &QTcpSocket::readyRead, this, &TcpClient::onReadyRead);
    connect(m_socket, &QTcpSocket::errorOccurred,
            this, &TcpClient::onError);
    connect(m_connectionTimer, &QTimer::timeout, this, &TcpClient::onConnectionTimeout);
}

void TcpClient::connectToHost(const QString& host, quint16 port) {
    invitePhase = InvitePhase::None;
    inviteRequest.clear();
    m_socket->abort();
    m_framer.reset();
    m_socket->connectToHost(host, port);
    m_connectionTimer->start(CONNECTION_TIMEOUT_MS);
}

QString TcpClient::connectWithInvite(const QUrl& relay, const QString& code) {
    const bool tls = relay.scheme() == "tls";
    const bool local = relay.scheme() == "tcp" && QHostAddress(relay.host()).isLoopback();
    if ((!tls && !local) || !relay.isValid() || relay.host().isEmpty() ||
        relay.port() < 1 || relay.port() > 65535 || !relay.userInfo().isEmpty() ||
        relay.hasQuery() || relay.hasFragment() ||
        (!relay.path().isEmpty() && relay.path() != "/")) {
        return "Enter a TLS relay address (tls://host:port), or use tcp:// for loopback testing.";
    }
    if (!code.isEmpty() && !validInviteCode(code))
        return "Enter the 24-character invite code.";
    if (tls && !QSslSocket::supportsSsl())
        return "TLS is unavailable in this Qt build.";

    invitePhase = InvitePhase::None;
    m_socket->abort();
    m_connected = false;
    m_framer.reset();
    invitePhase = InvitePhase::Connecting;
    inviteUsesTls = tls;
    creatingInvite = code.isEmpty();
    inviteRequest = creatingInvite ? QByteArray("COMMLINK/1 CREATE\n")
                                   : QByteArray("COMMLINK/1 JOIN ") + code.toLatin1() + '\n';
    peerEndpoint = relay.adjusted(QUrl::RemovePath).toString();
    m_connectionTimer->start(inviteHandshakeTimeoutMs);
    if (tls) {
        m_socket->setPeerVerifyMode(QSslSocket::VerifyPeer);
        m_socket->setProtocol(QSsl::TlsV1_2OrLater);
        m_socket->connectToHostEncrypted(relay.host(), quint16(relay.port()));
    } else {
        m_socket->connectToHost(relay.host(), quint16(relay.port()));
    }
    return {};
}

QString TcpClient::inviteEndpoint() const {
    return invitePhase == InvitePhase::Paired && m_connected ? peerEndpoint : QString();
}

void TcpClient::disconnect() {
    m_connectionTimer->stop();
    if (invitePending()) {
        invitePhase = InvitePhase::None;
        inviteRequest.clear();
        m_socket->abort();
        return;
    }
    m_connected = false;
    m_socket->disconnectFromHost();
}

void TcpClient::sendMessage(const DataMessage& message) {
    QByteArray data = m_framer.encode(message.serialize());
    if (!m_connected || message.serialize().size() > StreamFramer::MaximumPayload ||
        (m_framer.mode == StreamFramer::Delimiter && m_framer.delimiter.isEmpty())) {
        emit errorOccurred("TCP client is not connected or payload is too large");
        return;
    }
    if (m_socket->bytesToWrite() + data.size() > 16 * 1024 * 1024) {
        emit errorOccurred("TCP send buffer is full; wait for the peer to read");
        return;
    }
    qint64 bytesWritten = m_socket->write(data);
    if (bytesWritten == -1) {
        emit errorOccurred("Failed to write data: " + m_socket->errorString());
        return;
    }
    m_socket->flush();
}

bool TcpClient::isConnected() const {
    return m_connected;
}

void TcpClient::onConnected() {
    if (invitePending()) {
        if (!inviteUsesTls)
            sendInviteRequest();
        return;
    }
    peerEndpoint = m_socket->peerAddress().toString() + ":" + QString::number(m_socket->peerPort());
    activateConnection();
}

void TcpClient::activateConnection() {
    m_connectionTimer->stop();
    m_connected = true;
    emit connected();
}

void TcpClient::onDisconnected() {
    if (invitePending()) {
        failInvite("The relay closed before the invite was paired.");
        return;
    }
    while (readBatch()) {
    }
    m_connectionTimer->stop();
    m_connected = false;
    invitePhase = InvitePhase::None;
    emit disconnected();
}

void TcpClient::onReadyRead() {
    if (invitePending() && !readInviteReply())
        return;
    if (readBatch() && !readScheduled) {
        readScheduled = true;
        QTimer::singleShot(0, this, [this] {
            readScheduled = false;
            onReadyRead();
        });
    }
}

bool TcpClient::invitePending() const {
    return invitePhase != InvitePhase::None && invitePhase != InvitePhase::Paired;
}

void TcpClient::sendInviteRequest() {
    if (invitePhase != InvitePhase::Connecting)
        return;
    invitePhase = InvitePhase::SigningIn;
    const QByteArray request = std::exchange(inviteRequest, {});
    if (m_socket->write(request) != request.size() && invitePending())
        failInvite("Could not send the invite request.");
}

bool TcpClient::readInviteReply() {
    while (invitePending() && m_socket->canReadLine()) {
        const QByteArray reply = m_socket->readLine(maxInviteLine + 1);
        if (!reply.endsWith('\n')) {
            failInvite("The relay response was too long.");
            return false;
        }
        if (reply.startsWith("ERROR ")) {
            failInvite(QString::fromUtf8(reply.mid(6).trimmed()));
            return false;
        }
        if (invitePhase == InvitePhase::SigningIn && creatingInvite && reply.startsWith("INVITE ")) {
            const QString code = QString::fromLatin1(reply.mid(7).trimmed());
            if (validInviteCode(code)) {
                invitePhase = InvitePhase::WaitingForPeer;
                m_connectionTimer->start(inviteWaitTimeoutMs);
                emit inviteCreated(code);
                continue;
            }
        }
        const bool canPair = invitePhase == InvitePhase::WaitingForPeer ||
                             (invitePhase == InvitePhase::SigningIn && !creatingInvite);
        if (canPair && reply == "READY\n") {
            invitePhase = InvitePhase::Paired;
            activateConnection();
            if (m_connected)
                emit invitePaired();
            return m_connected;
        }
        failInvite("The relay sent an invalid invite response.");
        return false;
    }
    if (invitePending() && m_socket->bytesAvailable() >= maxInviteLine)
        failInvite("The relay response was too long.");
    return false;
}

void TcpClient::failInvite(const QString& reason) {
    invitePhase = InvitePhase::None;
    inviteRequest.clear();
    m_connectionTimer->stop();
    m_socket->abort();
    emit inviteFailed(reason);
}

bool TcpClient::readBatch() {
    const auto frames = m_framer.feed(m_socket->bytesAvailable() > 0
                                          ? m_socket->read(m_framer.mode == StreamFramer::Raw
                                                               ? StreamFramer::MaximumPayload
                                                               : StreamFramer::MaximumPayload + 32)
                                          : QByteArray());
    const auto endpoint = peerEndpoint;
    const auto error = m_framer.error;
    for (const auto& frame : frames) {
        auto message = DataMessage::deserialize(frame.payload, m_format);
        message.wireBytes = frame.wire;
        emit messageReceived(message, endpoint,
                             QDateTime::currentDateTimeUtc().toString(Qt::ISODateWithMs));
    }
    if (!error.isEmpty()) {
        emit errorOccurred(error);
        m_socket->abort();
        return false;
    }
    return frames.size() == StreamFramer::FrameBatchSize || m_socket->bytesAvailable() > 0;
}

void TcpClient::onError(QAbstractSocket::SocketError error) {
    if (invitePending()) {
        failInvite(m_socket->errorString());
        return;
    }
    if (invitePhase == InvitePhase::Paired && error == QAbstractSocket::RemoteHostClosedError)
        return;
    m_connectionTimer->stop();
    emit errorOccurred(m_socket->errorString());
}

void TcpClient::onConnectionTimeout() {
    if (invitePending()) {
        failInvite(invitePhase == InvitePhase::WaitingForPeer
                       ? "The invite expired before anyone joined." : "Relay connection timed out.");
        return;
    }
    if (m_socket->state() != QAbstractSocket::ConnectedState) {
        m_socket->abort();
        emit errorOccurred("Connection timeout");
    }
}

void TcpClient::setFraming(StreamFramer::Mode mode, const QByteArray& delimiter) {
    if (m_framer.mode == mode && m_framer.delimiter == delimiter)
        return;
    m_framer.reset();
    m_framer.mode = mode;
    m_framer.delimiter = delimiter;
}
void TcpClient::setKeepAlive(bool enabled) {
    m_socket->setSocketOption(QAbstractSocket::KeepAliveOption, enabled ? 1 : 0);
}
quint16 TcpClient::localPort() const {
    return m_socket->localPort();
}
