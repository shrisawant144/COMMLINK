#include "commlink/ui/mainwindow.h"
#include "commlink/network/httpclient.h"
#include "commlink/network/tcpclient.h"

#include <QJsonArray>
#include <QDialog>
#include <QProcess>
#include <QScopeGuard>
#include <QSslConfiguration>
#include <QSslSocket>
#include <QTcpServer>
#include <QTemporaryDir>
#include <QtTest>

class WorkflowTest : public QObject {
    Q_OBJECT
private slots:
    void init() {
        QSettings("CommLink", "ModularGUI").clear();
    }
#ifdef COMMLINK_RELAY_PYTHON
    void tcpInvitePairsTwoWindows_data() {
        QTest::addColumn<bool>("tls");
        QTest::newRow("loopback") << false;
#ifdef COMMLINK_TEST_OPENSSL
        QTest::newRow("TLS") << true;
#endif
    }
    void tcpInvitePairsTwoWindows() {
        QFETCH(bool, tls);
        QTemporaryDir certificates;
        const QString certPath = certificates.filePath("cert.pem");
        const QString keyPath = certificates.filePath("key.pem");
        QStringList args{COMMLINK_RELAY_SCRIPT, "--port", "0"};
#ifdef COMMLINK_TEST_OPENSSL
        if (tls) {
            if (!QSslSocket::supportsSsl())
                QSKIP("Qt TLS support is unavailable");
            QVERIFY(certificates.isValid());
            QProcess openssl;
            openssl.start(COMMLINK_TEST_OPENSSL,
                          {"req", "-x509", "-newkey", "rsa:2048", "-nodes", "-days", "1",
                           "-subj", "/CN=CommLink Test", "-addext", "subjectAltName=IP:127.0.0.1",
                           "-keyout", keyPath, "-out", certPath});
            QVERIFY(openssl.waitForFinished());
            QCOMPARE(openssl.exitCode(), 0);
            args << "--cert" << certPath << "--key" << keyPath;
        }
#endif
        QProcess relay;
        relay.start(COMMLINK_RELAY_PYTHON, args);
        QVERIFY(relay.waitForStarted());
        const auto stopRelay = qScopeGuard([&] {
            if (relay.state() != QProcess::NotRunning) {
                relay.kill();
                relay.waitForFinished();
            }
        });
        QTRY_VERIFY(relay.canReadLine());
        const QString endpoint = QString::fromLatin1(relay.readLine()).trimmed().mid(13);
        QVERIFY(endpoint.startsWith(tls ? "tls://127.0.0.1:" : "tcp://127.0.0.1:"));

        const auto defaultTls = QSslConfiguration::defaultConfiguration();
        const auto restoreTls = qScopeGuard([&] { QSslConfiguration::setDefaultConfiguration(defaultTls); });
        if (tls) {
            NetworkSession untrusted;
            QSignalSpy failed(&untrusted, &NetworkSession::tcpInviteFailed);
            QVERIFY(untrusted.connectTcpInvite(QUrl(endpoint), {}, DataFormatType::HEX).isEmpty());
            QTRY_COMPARE(failed.count(), 1);
            QVERIFY(!untrusted.isClientConnected(NetworkSession::Protocol::Tcp));

            const auto authorities = QSslCertificate::fromPath(certPath);
            QCOMPARE(authorities.size(), 1);
            auto trusted = defaultTls;
            trusted.setCaCertificates(authorities);
            QSslConfiguration::setDefaultConfiguration(trusted);
        }

        MainWindow host, guest;
        for (auto* window : {&host, &guest}) {
            window->findChild<ConnectionPanel*>()->setProtocol("TCP");
            window->findChild<MessagePanel*>()->setDataFormat("Hex");
            window->findChild<WorkbenchPanel*>()->setOptions({{"framing", 3}});
        }
        const auto completeDialog = [&endpoint](const QString& code) {
            auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget());
            if (!dialog)
                return;
            auto* address = dialog->findChild<QLineEdit*>("inviteRelayAddress");
            auto* codeEdit = dialog->findChild<QLineEdit*>("tcpInviteCode");
            auto* action = dialog->findChild<QPushButton*>(code.isEmpty()
                                                              ? "createTcpInvite"
                                                              : "joinTcpInvite");
            if (!address || !codeEdit || !action) {
                dialog->reject();
                return;
            }
            address->setText(endpoint);
            codeEdit->setText(code);
            action->click();
        };
        auto* hostSession = host.findChild<NetworkSession*>();
        auto* guestSession = guest.findChild<NetworkSession*>();
        QSignalSpy invite(hostSession, &NetworkSession::tcpInviteCreated);
        connect(hostSession, &NetworkSession::tcpInviteCreated, &guest, [&](const QString& code) {
            QTimer::singleShot(0, &guest, [&, code] { completeDialog(code); });
            guest.findChild<QPushButton*>("tcpInviteButton")->click();
        }, Qt::QueuedConnection);
        // Close any open invite dialogs if one of the async handshakes fails.
        QTimer watchdog;
        connect(&watchdog, &QTimer::timeout, &host, [] {
            if (auto* dialog = qobject_cast<QDialog*>(QApplication::activeModalWidget()))
                dialog->reject();
        });
        watchdog.start(3000);
        QTimer::singleShot(0, &host, [&] { completeDialog({}); });
        host.findChild<QPushButton*>("tcpInviteButton")->click();
        watchdog.stop();
        QCOMPARE(invite.count(), 1);
        QCOMPARE(hostSession->tcpInviteEndpoint(), endpoint);
        QCOMPARE(guestSession->tcpInviteEndpoint(), endpoint);

        const auto send = [](MainWindow& from, const QString& hex) {
            from.findChild<MessagePanel*>()->setMessage(hex);
            return QMetaObject::invokeMethod(&from, "onSendRequested");
        };
        const auto verifyTraffic = [&endpoint](MainWindow& window, const QByteArray& incoming) {
            auto* inspector = window.findChild<TrafficInspector*>();
            QTRY_COMPARE(inspector->records().size(), 2);
            for (const auto& record : inspector->records()) {
                const auto entry = record.toObject();
                QCOMPARE(entry["endpoint"].toString(), endpoint);
                if (entry["direction"].toString() == "RX") {
                    QCOMPARE(QByteArray::fromBase64(entry["payloadBase64"].toString().toLatin1()),
                             incoming);
                    return;
                }
            }
            QFAIL("No received TCP payload in the traffic inspector");
        };
        QVERIFY(send(host, "00 80 ff"));
        QVERIFY(send(guest, "ff 0a 00"));
        verifyTraffic(host, QByteArray::fromHex("ff0a00"));
        verifyTraffic(guest, QByteArray::fromHex("0080ff"));

        NetworkSession third;
        QSignalSpy rejected(&third, &NetworkSession::tcpInviteFailed);
        QVERIFY(third.connectTcpInvite(QUrl(endpoint), invite.first().first().toString(),
                                       DataFormatType::HEX).isEmpty());
        QTRY_COMPARE(rejected.count(), 1);
        QVERIFY(!third.isClientConnected(NetworkSession::Protocol::Tcp));
        QVERIFY(!third.connectTcpInvite(QUrl("tcp://192.0.2.10:8765"), {},
                                        DataFormatType::HEX).isEmpty());
        QVERIFY(QMetaObject::invokeMethod(&host, "onDisconnectRequested"));
        QTRY_VERIFY(!guestSession->isClientConnected(NetworkSession::Protocol::Tcp));
    }
#endif
    void workspaceIdentitySurvivesRestart() {
        {
            MainWindow window;
            window.findChild<WorkbenchPanel*>()->saveRequested("Named workspace");
        }
        MainWindow reopened;
        QCOMPARE(reopened.findChild<WorkbenchPanel*>()->profileName(), QString("Named workspace"));
    }
    void workspaceConversationSurvivesRestart() {
        QTcpServer peer;
        QVERIFY(peer.listen(QHostAddress::LocalHost));
        QJsonArray original;
        WorkspaceStore store;
        QVERIFY(
            store.save("Empty session", {{"sessionId", MessageHistoryManager::generateSessionId()},
                                         {"workspaceName", "Empty session"}}));
        {
            MainWindow window;
            auto* connection = window.findChild<ConnectionPanel*>();
            connection->setProtocol("TCP");
            connection->setHost("127.0.0.1");
            connection->setPort(peer.serverPort());
            window.findChild<MessagePanel*>()->setDataFormat("Hex");
            window.findChild<MessagePanel*>()->setMessage("00 ff 80");
            window.findChild<WorkbenchPanel*>()->setOptions({{"framing", 3}});
            window.findChild<WorkbenchPanel*>()->saveRequested("Saved conversation");
            QVERIFY(QMetaObject::invokeMethod(&window, "onConnectRequested"));
            QTRY_VERIFY(peer.hasPendingConnections());
            QTRY_VERIFY(window.findChild<TcpClient*>()->isConnected());
            auto* socket = peer.nextPendingConnection();
            QVERIFY(QMetaObject::invokeMethod(&window, "onSendRequested"));
            QTRY_COMPARE(socket->bytesAvailable(), qint64(7));
            const auto bytes = socket->readAll();
            socket->write(bytes);
            socket->flush();
            auto* traffic = window.findChild<TrafficInspector*>();
            QTRY_COMPARE(traffic->records().size(), 2);
            original = traffic->records();
            QVERIFY(QMetaObject::invokeMethod(&window, "onDisconnectRequested"));
        }
        MainWindow reopened;
        const auto restored = reopened.findChild<TrafficInspector*>()->records();
        QCOMPARE(reopened.findChild<WorkbenchPanel*>()->profileName(),
                 QString("Saved conversation"));
        QCOMPARE(restored, original);
        // Opening a different named session must not merge its traffic into this one.
        reopened.findChild<WorkbenchPanel*>()->openRequested("Empty session");
        QVERIFY(reopened.findChild<TrafficInspector*>()->records().isEmpty());
    }
    void httpTimelineMatchesTransmittedBody() {
        QTcpServer peer;
        QVERIFY(peer.listen(QHostAddress::LocalHost));
        MainWindow window;
        auto* connection = window.findChild<ConnectionPanel*>();
        connection->setProtocol("HTTP");
        connection->setHost(QString("http://127.0.0.1:%1/").arg(peer.serverPort()));
        connection->setHttpMethod("GET");
        window.findChild<MessagePanel*>()->setDataFormat("JSON");
        window.findChild<MessagePanel*>()->setMessage(
            "ignored by GET, including invalid JSON and ${UNDEFINED}");
        QVERIFY(QMetaObject::invokeMethod(&window, "onSendRequested"));
        QTRY_VERIFY(peer.hasPendingConnections());
        const auto records = window.findChild<TrafficInspector*>()->records();
        QCOMPARE(records.size(), 1);
        QCOMPARE(QByteArray::fromBase64(
                     records.first().toObject()["payloadBase64"].toString().toLatin1()),
                 QByteArray());
        window.findChild<HttpClient*>()->disconnect();
    }
    void replayIgnoresEarlierHttpResponse_data() {
        QTest::addColumn<int>("earlierStatus");
        QTest::newRow("earlier success") << 200;
        QTest::newRow("earlier HTTP error") << 404;
    }
    void replayIgnoresEarlierHttpResponse() {
        QFETCH(int, earlierStatus);
        QTcpServer peer;
        QVERIFY(peer.listen(QHostAddress::LocalHost));
        MainWindow window;
        auto* connection = window.findChild<ConnectionPanel*>();
        connection->setProtocol("HTTP");
        connection->setHost(QString("http://127.0.0.1:%1/").arg(peer.serverPort()));
        connection->setHttpMethod("GET");
        auto* composer = window.findChild<MessagePanel*>();
        composer->setDataFormat("Text");
        composer->setMessage("request");
        QVERIFY(QMetaObject::invokeMethod(&window, "onSendRequested"));
        QTRY_VERIFY(peer.hasPendingConnections());
        auto* earlier = peer.nextPendingConnection();
        QSignalSpy received(window.findChild<HttpClient*>(), &HttpClient::responseReceived);
        window.findChild<WorkbenchPanel*>()->replayRequested(
            {{"count", 1}, {"assertion", 1}, {"expected", "expected"}});
        QTRY_VERIFY(peer.hasPendingConnections());
        auto* current = peer.nextPendingConnection();
        const QByteArray response =
            "HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: 8\r\n\r\nexpected";
        earlier->write(earlierStatus == 404
                           ? QByteArray(response).replace("200 OK", "404 Not Found")
                           : response);
        earlier->flush();
        QTRY_COMPARE(received.count(), 1);
        QVERIFY(!composer->isEnabled());
        current->write(response);
        current->flush();
        QTRY_VERIFY(composer->isEnabled());
        window.findChild<HttpClient*>()->disconnect();
    }
    void saveReopenSendInspectReplay() {
        QTcpServer peer;
        QVERIFY(peer.listen(QHostAddress::LocalHost));
        {
            MainWindow window;
            auto* connection = window.findChild<ConnectionPanel*>();
            connection->setProtocol("TCP");
            connection->setHost("${HOST}");
            connection->setPort(peer.serverPort());
            window.findChild<MessagePanel*>()->setDataFormat("Text");
            window.findChild<MessagePanel*>()->setMessage("hello");
            auto* workspace = window.findChild<WorkbenchPanel*>();
            workspace->setOptions(
                {{"framing", 3}, {"variables", QJsonObject{{"HOST", "127.0.0.1"}}}});
            workspace->saveRequested("Loopback");
        }
        MainWindow reopened;
        auto* composer = reopened.findChild<MessagePanel*>();
        QCOMPARE(composer->getMessage(), QString("hello"));
        QCOMPARE(reopened.findChild<ConnectionPanel*>()->getHost(), QString("${HOST}"));
        QVERIFY(QMetaObject::invokeMethod(&reopened, "onConnectRequested"));
        QTRY_VERIFY(peer.hasPendingConnections());
        QTRY_VERIFY(reopened.findChild<TcpClient*>()->isConnected());
        auto* socket = peer.nextPendingConnection();
        QVERIFY(QMetaObject::invokeMethod(&reopened, "onSendRequested"));
        StreamFramer framing;
        framing.mode = StreamFramer::Length32;
        QTRY_COMPARE(socket->bytesAvailable(), qint64(9));
        QCOMPARE(socket->readAll(), framing.encode("hello"));
        socket->write(framing.encode("echo"));
        socket->flush();
        auto* traffic = reopened.findChild<TrafficInspector*>();
        QTRY_COMPARE(traffic->records().size(), 2);
        QCOMPARE(traffic->records().first().toObject()["endpoint"].toString(),
                 QString("127.0.0.1:%1").arg(peer.serverPort()));
        QCOMPARE(QByteArray::fromBase64(
                     traffic->records().last().toObject()["payloadBase64"].toString().toLatin1()),
                 QByteArray("echo"));
        traffic->replayRequested("echo", int(DataFormatType::TEXT));
        QCOMPARE(composer->getMessage(), QString("echo"));
        QVERIFY(QMetaObject::invokeMethod(&reopened, "onSendRequested"));
        QTRY_COMPARE(socket->bytesAvailable(), qint64(8));
        QCOMPARE(socket->readAll(), framing.encode("echo"));
        connect(socket, &QTcpSocket::readyRead, socket, [socket] {
            socket->write(socket->readAll());
            socket->flush();
        });
        reopened.findChild<WorkbenchPanel*>()->replayRequested(
            {{"count", 2}, {"intervalMs", 10}, {"assertion", 1}, {"expected", "echo"}});
        QTRY_COMPARE(traffic->records().size(), 7);
        QTRY_VERIFY(composer->isEnabled());
        QVERIFY(QMetaObject::invokeMethod(&reopened, "onDisconnectRequested"));
    }
};
int main(int argc, char** argv) {
    QTemporaryDir state;
    qputenv("XDG_CONFIG_HOME", state.path().toUtf8());
    qputenv("XDG_DATA_HOME", state.path().toUtf8());
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, state.path());
    QApplication app(argc, argv);
    app.setApplicationName("CommLinkWorkflowTest");
    WorkflowTest test;
    return QTest::qExec(&test, argc, argv);
}
#include "test_workflow.moc"
