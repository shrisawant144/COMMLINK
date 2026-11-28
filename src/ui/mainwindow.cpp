#include "commlink/ui/mainwindow.h"
#include "tcpinvitedialog.h"
#include <QtWidgets/QVBoxLayout>
#include <QtWidgets/QHBoxLayout>
#include <QtWidgets/QSplitter>
#include <QtWidgets/QScrollArea>
#include <QtWidgets/QMessageBox>
#include <QtWidgets/QFileDialog>
#include <QShortcut>
#include <QActionGroup>
#include <QtWidgets/QDialog>
#include <QtWidgets/QTableWidget>
#include <QtWidgets/QHeaderView>
#include <QtWidgets/QPushButton>
#include <QtWidgets/QLabel>
#include <QtWidgets/QTabWidget>
#include <QtWidgets/QScroller>
#include <QtWidgets/QTableWidgetItem>
#include <QtWidgets/QAbstractItemView>
#include <QtNetwork/QHostAddress>
#include <QtGui/QIcon>
#include <QtGui/QKeySequence>
#include <QtCore/QJsonDocument>
#include <QtCore/QJsonObject>
#include <QtCore/QUrl>
#include "commlink/core/filemanager.h"
#include "commlink/core/exportmanager.h"

namespace {
using Protocol = NetworkSession::Protocol;
using Side = NetworkSession::Side;
using Transport = NetworkSession::Transport;
constexpr Transport httpClientTransport{Protocol::Http, Side::Client};

Protocol protocolForLabel(const QString& label) {
    if (label == "TCP" || label == "TCP Server")
        return Protocol::Tcp;
    if (label == "UDP" || label == "UDP Server")
        return Protocol::Udp;
    if (label == "WebSocket" || label == "WebSocket Server")
        return Protocol::WebSocket;
    return Protocol::Http;
}

QString endpointLabel(const QString& host, int port) {
    if (host.contains("://") || port <= 0)
        return host;
    const QString address = host.contains(':') && !host.startsWith('[') ? '[' + host + ']' : host;
    return address + ':' + QString::number(port);
}
} // namespace

/**
 * @brief MainWindow constructor - Initializes the application
 * 
 * This is the main initialization sequence:
 * 
 * 1. Set window properties (title, icon, size)
 * 2. Initialize database (MessageHistoryManager)
 * 3. Connect the network session signals
 * 4. setupUI() - Creates all 5 UI panels and arranges layout
 * 5. setupMenuBar() - Creates menu bar with theme options
 * 6. setupShortcuts() - Configures keyboard shortcuts
 * 7. setupConnections() - Wires UI panel signals to MainWindow slots
 * 8. loadSettings() - Restores window geometry and preferences
 * 9. Initialize theme manager and apply theme
 * 
 * @note UI panel signals are connected in setupConnections()
 */
MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , connectionPanel(nullptr)
    , serverPanel(nullptr)
    , messagePanel(nullptr)
    , networkInfoPanel(nullptr)
    , displayPanel(nullptr)
    , statusPanel(nullptr)
    , menuBar(nullptr)
    , lightModeAction(nullptr)
    , darkModeAction(nullptr)
    , autoModeAction(nullptr)
    , networkSession(new NetworkSession(this))
{
    setWindowTitle("CommLink - Network Communication Tool (Modular)");
    
    // Set window icon
    QIcon appIcon;
    appIcon.addFile(":/assets/logo/CommLink_16.png", QSize(16, 16));
    appIcon.addFile(":/assets/logo/CommLink_32.png", QSize(32, 32));
    appIcon.addFile(":/assets/logo/CommLink_64.png", QSize(64, 64));
    appIcon.addFile(":/assets/logo/CommLink_128.png", QSize(128, 128));
    appIcon.addFile(":/assets/logo/CommLink_256.png", QSize(256, 256));
    setWindowIcon(appIcon);
    
    resize(DEFAULT_WIDTH, DEFAULT_HEIGHT);
    setMinimumSize(MIN_WIDTH, MIN_HEIGHT);
    
    // Initialize database
    if (!historyManager.initializeDatabase()) {
        QMessageBox::critical(this, "Database Error",
            "Failed to initialize message history database.\n"
            "History features will be disabled.\n"
            "Please check file permissions and disk space.");
    }
    
    setupNetworkConnections();
    setupUI();
    setupMenuBar();
    setupShortcuts();
    setupConnections();
    loadSettings();
    
    // Initialize theme
    ThemeManager::instance().loadSettings();
    connect(&ThemeManager::instance(), &ThemeManager::themeChanged, 
            this, &MainWindow::onThemeChanged);
    onThemeChanged();
    
    logMessage("CommLink started successfully", "[INFO] ");
}

void MainWindow::setupNetworkConnections()
{
    connect(networkSession, &NetworkSession::clientStateChanged, this, &MainWindow::updateStatus);
    connect(networkSession, &NetworkSession::messageReceived, this, &MainWindow::onDataReceived);
    connect(networkSession, &NetworkSession::errorOccurred, this, &MainWindow::onNetworkError);
    connect(networkSession, &NetworkSession::peerConnected, this, &MainWindow::onClientConnected);
    connect(networkSession, &NetworkSession::peerDisconnected, this,
            &MainWindow::onClientDisconnected);
    connect(networkSession, &NetworkSession::clientDisconnected, this, [this](Protocol protocol) {
        if (!(replayTransport == Transport{protocol, Side::Client}))
            return;
        switch (protocol) {
        case Protocol::Tcp: replay.stop("TCP disconnected"); break;
        case Protocol::Udp: replay.stop("UDP endpoint closed"); break;
        case Protocol::WebSocket: replay.stop("WebSocket disconnected"); break;
        case Protocol::Http: replay.stop("HTTP client closed"); break;
        }
    });
    connect(networkSession, &NetworkSession::webSocketDiagnostic, this,
            [this](const QString& description) { logMessage(description, "[WS] "); });
    connect(networkSession, &NetworkSession::httpResponseInspected, this,
            [this](const QByteArray& payload, const QString& url, int status,
                   const QVariantMap& headers, qint64 elapsed, const QString& error,
                   bool complete) {
                QString details = QString("HTTP %1; %2 ms\n").arg(status).arg(elapsed);
                for (auto it = headers.begin(); it != headers.end(); ++it)
                    details += it.key() + ": " + it.value().toString() + '\n';
                details += error;
                httpDetails = details;
                httpElapsed = elapsed;
                if (!complete)
                    displayPanel->inspector()->append(
                        DataMessage::deserialize(payload, DataFormatType::BINARY), "ERROR", "HTTP",
                        url, details, elapsed);
            });
    connect(networkSession, &NetworkSession::httpRequestQueued, this,
            [this](quint64, const DataMessage& message, const QString& method, const QString& url,
                   bool polling) {
                sendFailed = false;
                displayPanel->appendSentMessage(QString("HTTP %1 to %2 (%3 payload bytes)%4\n%5")
                                                    .arg(method, url)
                                                    .arg(message.serialize().size())
                                                    .arg(polling ? " [poll]" : "")
                                                    .arg(message.toDisplayString()));
                logMessage(QString("Queued HTTP %1 to %2").arg(method, url), "[SEND] ");
                recordMessage("sent", "HTTP", url, 0, message, "HTTP " + method + " " + url);
            });
    connect(networkSession, &NetworkSession::httpResponseForRequest, this,
            [this](quint64 id, const QByteArray& body) {
                if (replay.isActive() && replayTransport == httpClientTransport &&
                    id == replayHttpRequestId)
                    replay.receive(body);
            });
    connect(networkSession, &NetworkSession::httpRequestFailed, this, [this](quint64 id, const QString& error) {
        if (replay.isActive() && replayTransport == httpClientTransport &&
                    id == replayHttpRequestId)
            replay.stop(error);
    });
    // HTTP-specific signals
    connect(networkSession, &NetworkSession::httpPollingStopped, this, [this](const QString& reason) {
        logMessage(QString("HTTP polling stopped: %1").arg(reason), "[WARN] ");
        statusPanel->setStatusMessage("HTTP polling stopped: " + reason);
    });
}

void MainWindow::setupUI()
{
#ifdef COMMLINK_MOBILE_UI
    auto* tabs = new QTabWidget(this);
    tabs->setObjectName("phoneTabs");
    tabs->setTabPosition(QTabWidget::South);
    tabs->setDocumentMode(true);
    setCentralWidget(tabs);
    workbenchPanel = new WorkbenchPanel;
    workbenchPanel->setProfiles(workspaceStore.names());
    connectionPanel = new ConnectionPanel;
    serverPanel = new ServerPanel;
    messagePanel = new MessagePanel;
    networkInfoPanel = new NetworkInfoPanel;
    statusPanel = new StatusPanel;
    displayPanel = new DisplayPanel(&historyManager);
    for (auto* panel : {static_cast<QWidget*>(connectionPanel), static_cast<QWidget*>(serverPanel)}) {
        for (auto* combo : panel->findChildren<QComboBox*>()) {
            combo->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
            combo->setMinimumContentsLength(8);
        }
    }
    auto page = [](const QList<QWidget*>& panels) {
        auto* content = new QWidget;
        auto* layout = new QVBoxLayout(content);
        layout->setContentsMargins(6, 6, 6, 6);
        layout->setSpacing(10);
        for (auto* panel : panels)
            layout->addWidget(panel);
        layout->addStretch();
        auto* scroll = new QScrollArea;
        scroll->setFrameShape(QFrame::NoFrame);
        scroll->setWidgetResizable(true);
        scroll->setWidget(content);
        QScroller::grabGesture(scroll->viewport(), QScroller::TouchGesture);
        return scroll;
    };
    tabs->addTab(page({connectionPanel, serverPanel, networkInfoPanel, statusPanel}), "Connect");
    tabs->addTab(page({workbenchPanel, messagePanel}), "Send");
    tabs->addTab(displayPanel, "Inspect");
    return;
#endif
    auto *centralWidget = new QWidget(this);
    setCentralWidget(centralWidget);
    
    auto *mainLayout = new QVBoxLayout(centralWidget);
    mainLayout->setSpacing(8);
    mainLayout->setContentsMargins(8, 8, 8, 8);
    
    // Main splitter for left and right panels
    auto *mainSplitter = new QSplitter(Qt::Horizontal);
    mainSplitter->setChildrenCollapsible(false);
    mainSplitter->setHandleWidth(8);
    
    // Left panel - Controls
    auto *leftWidget = new QWidget();
    auto *leftLayout = new QVBoxLayout(leftWidget);
    leftLayout->setContentsMargins(0, 0, 0, 0);
    leftLayout->setSpacing(12);
    leftLayout->setSizeConstraint(QLayout::SetMinimumSize);

    workbenchPanel = new WorkbenchPanel();
    workbenchPanel->setProfiles(workspaceStore.names());
    connectionPanel = new ConnectionPanel();
    serverPanel = new ServerPanel();
    messagePanel = new MessagePanel();
    networkInfoPanel = new NetworkInfoPanel();

    leftLayout->addWidget(workbenchPanel);
    leftLayout->addWidget(connectionPanel);
    leftLayout->addWidget(serverPanel);
    leftLayout->addWidget(networkInfoPanel);
    leftLayout->addWidget(messagePanel);
    leftLayout->addStretch();

    // Keep each control at its natural height instead of compressing the entire
    // column when the window is shorter than the combined panels.
    auto *controlsScroll = new QScrollArea();
    controlsScroll->setObjectName("controlsScrollArea");
    controlsScroll->setFrameShape(QFrame::NoFrame);
    controlsScroll->setWidgetResizable(true);
    controlsScroll->setMinimumWidth(420);
    controlsScroll->setWidget(leftWidget);
    
    // Right panel - Display and Status
    auto *rightWidget = new QWidget();
    auto *rightLayout = new QVBoxLayout(rightWidget);
    rightLayout->setContentsMargins(0, 0, 0, 0);
    rightLayout->setSpacing(12);
    
    displayPanel = new DisplayPanel(&historyManager);
    statusPanel = new StatusPanel();
    
    rightLayout->addWidget(displayPanel, 1);
    rightLayout->addWidget(statusPanel);
    
    // Add to splitter
    mainSplitter->addWidget(controlsScroll);
    mainSplitter->addWidget(rightWidget);
    mainSplitter->setStretchFactor(0, 0);
    mainSplitter->setStretchFactor(1, 1);
    mainSplitter->setSizes({440, DEFAULT_WIDTH - 440});
    
    mainLayout->addWidget(mainSplitter);
}

void MainWindow::setupMenuBar()
{
    menuBar = new QMenuBar(this);
    setMenuBar(menuBar);
    
    // View menu
    auto *viewMenu = menuBar->addMenu("&View");
    auto *themeMenu = viewMenu->addMenu("&Appearance");
    
    auto *themeGroup = new QActionGroup(this);
    
    lightModeAction = new QAction("&Light Mode", this);
    lightModeAction->setCheckable(true);
    lightModeAction->setActionGroup(themeGroup);
    connect(lightModeAction, &QAction::triggered, this, &MainWindow::onToggleLightMode);
    themeMenu->addAction(lightModeAction);
    
    darkModeAction = new QAction("&Dark Mode", this);
    darkModeAction->setCheckable(true);
    darkModeAction->setActionGroup(themeGroup);
    connect(darkModeAction, &QAction::triggered, this, &MainWindow::onToggleDarkMode);
    themeMenu->addAction(darkModeAction);
    
    autoModeAction = new QAction("&System Default", this);
    autoModeAction->setCheckable(true);
    autoModeAction->setActionGroup(themeGroup);
    autoModeAction->setChecked(true);
    connect(autoModeAction, &QAction::triggered, this, &MainWindow::onToggleAutoMode);
    themeMenu->addAction(autoModeAction);
    
    // Help menu
    auto *helpMenu = menuBar->addMenu("&Help");
#ifdef COMMLINK_MOBILE_UI
    auto* about = helpMenu->addAction("About CommLink");
    connect(about, &QAction::triggered, this, [this] {
        QMessageBox::about(this, "CommLink", "CommLink\nTCP, UDP, WebSocket and HTTP communication workbench.\nVersion 1.0.0");
    });
#else
    auto *shortcutsAction = new QAction("Keyboard &Shortcuts", this);
    shortcutsAction->setShortcut(QKeySequence("F1"));
    connect(shortcutsAction, &QAction::triggered, this, &MainWindow::showShortcutsHelp);
    helpMenu->addAction(shortcutsAction);
#endif
}

void MainWindow::setupShortcuts()
{
    // Send message (Ctrl+Return)
    auto *sendShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_Return), this);
    connect(sendShortcut, &QShortcut::activated, this, &MainWindow::onSendRequested);
    
    // Connect/Disconnect (Ctrl+K)
    auto *connectShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_K), this);
    connect(connectShortcut, &QShortcut::activated, this, &MainWindow::onConnectRequested);
    
    // Load file (Ctrl+O)
    auto *loadShortcut = new QShortcut(QKeySequence::Open, this);
    connect(loadShortcut, &QShortcut::activated, this, &MainWindow::onLoadMessageRequested);
    
    // Save file (Ctrl+S)
    auto *saveShortcut = new QShortcut(QKeySequence::Save, this);
    connect(saveShortcut, &QShortcut::activated, this, &MainWindow::onSaveMessageRequested);
    
    // Clear messages (Ctrl+L)
    auto *clearShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_L), this);
    connect(clearShortcut, &QShortcut::activated, displayPanel, &DisplayPanel::clearAllMessages);
    
    // Export messages (Ctrl+E)
    auto *exportShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_E), this);
    connect(exportShortcut, &QShortcut::activated, this, &MainWindow::onExportMessagesRequested);
    
    // Export logs (Ctrl+Shift+E)
    auto *exportLogsShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_E), this);
    connect(exportLogsShortcut, &QShortcut::activated, this, &MainWindow::onExportLogsRequested);
    
    // Start/Stop Server (Ctrl+R)
    auto *serverShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_R), this);
    connect(serverShortcut, &QShortcut::activated, this, [this]() {
        if (serverPanel->isServerRunning()) {
            onStopServerRequested();
        } else {
            onStartServerRequested();
        }
    });
    
    logMessage("Keyboard shortcuts enabled. Press F1 for list.", "[INFO] ");
}

void MainWindow::setupConnections()
{
    connect(workbenchPanel, &WorkbenchPanel::stopReplayRequested, this, [this] { replay.stop(); });
    connect(workbenchPanel, &WorkbenchPanel::replayRequested, this, [this](QJsonObject config) {
        if (replay.isActive())
            return;
        const bool ignoreBody =
            serverPanel->sendTarget() == ServerPanel::RemoteServer &&
            connectionPanel->getProtocol() == "HTTP" &&
            QStringList{"GET", "HEAD"}.contains(connectionPanel->getHttpMethod());
        replayText = ignoreBody ? QString() : expandWorkspace(messagePanel->getMessage());
        replayFormat = messagePanel->getFormat();
        const bool optional =
            serverPanel->sendTarget() == ServerPanel::RemoteServer &&
            connectionPanel->getProtocol() == "HTTP" &&
            QStringList{"GET", "HEAD", "OPTIONS"}.contains(connectionPanel->getHttpMethod());
        if (replayText.isEmpty() && !optional) {
            logMessage("Enter a payload before replay", "[ERROR] ");
            return;
        }
        if (!replayText.isEmpty() && !DataMessage::validateInput(replayText, replayFormat)) {
            logMessage("Replay input is invalid", "[ERROR] ");
            return;
        }
        if (serverPanel->sendTarget() == ServerPanel::RemoteServer) {
            const auto protocol = protocolForLabel(connectionPanel->getProtocol());
            if (protocol != Protocol::Http && !connectionPanel->isConnected()) {
                logMessage("Connect before replay", "[ERROR] ");
                return;
            }
            replayTransport = Transport{protocol, Side::Client};
        } else {
            if (!serverPanel->isServerRunning() || serverPanel->getClientCount() == 0) {
                logMessage("A server with clients is required for replay", "[ERROR] ");
                return;
            }
            replayTransport = Transport{protocolForLabel(serverPanel->getProtocol()), Side::Server};
        }
        QString error;
        config["expected"] =
            WorkspaceStore::expand(config["expected"].toString(),
                                   workbenchPanel->options()["variables"].toObject(), &error);
        if (!error.isEmpty()) {
            logMessage(error, "[ERROR] ");
            return;
        }
        if (replay.start(config)) {
            connectionPanel->setEnabled(false);
            serverPanel->setEnabled(false);
            messagePanel->setEnabled(false);
            workbenchPanel->setReplayState(true, "Replay running");
            saveSettings();
        } else {
            workbenchPanel->setReplayState(false, "Invalid replay settings");
            logMessage("Invalid replay settings", "[ERROR] ");
        }
    });
    connect(&replay, &ReplayEngine::sendRequested, this, [this] {
        replayDispatch = true;
        onSendRequested();
        replayDispatch = false;
    });
    connect(&replay, &ReplayEngine::progress, this, [this](int done, int total) {
        workbenchPanel->setReplayState(true, QString("Replay %1/%2").arg(done).arg(total));
    });
    connect(&replay, &ReplayEngine::finished, this,
            [this](bool success, const QString& description) {
                connectionPanel->setEnabled(true);
                serverPanel->setEnabled(true);
                messagePanel->setEnabled(true);
                workbenchPanel->setReplayState(false, description);
                logMessage(description, success ? "[PASS] " : "[FAIL] ");
                updateStatus();
            });
    connect(workbenchPanel, &WorkbenchPanel::saveRequested, this, [this](const QString& name) {
        QString error;
        auto state = captureWorkspace();
        state["workspaceName"] = name;
        if (!workspaceStore.save(name, state, &error)) {
            QMessageBox::warning(this, "Workspace", error);
            return;
        }
        workbenchPanel->setProfiles(workspaceStore.names());
        workbenchPanel->setProfileName(name);
        saveSettings();
        logMessage("Workspace saved: " + name);
    });
    connect(workbenchPanel, &WorkbenchPanel::openRequested, this, [this](const QString& name) {
        QString error;
        const auto state = workspaceStore.load(name, &error);
        if (!error.isEmpty()) {
            QMessageBox::warning(this, "Workspace", error);
            return;
        }
        if (restoreWorkspace(state)) {
            workbenchPanel->setProfileName(name);
            saveSettings();
            logMessage("Workspace opened: " + name);
        }
    });
    connect(workbenchPanel, &WorkbenchPanel::optionsChanged, this, [this] { saveSettings(); });
    connect(displayPanel->inspector(), &TrafficInspector::replayRequested, this,
            [this](const QByteArray& payload, int format) {
                if (replay.isActive()) {
                    logMessage("Stop replay before replacing its payload", "[INFO] ");
                    return;
                }
                const bool binary = format == int(DataFormatType::BINARY) ||
                                    format == int(DataFormatType::HEX) || payload.contains('\0') ||
                                    QString::fromUtf8(payload).toUtf8() != payload;
                const QStringList formats{"JSON", "XML", "CSV", "Text", "Binary", "Hex"};
                QString chosen = binary ? "Hex" : formats.value(format, "Text");
                if (!binary &&
                    !DataMessage::validateInput(QString::fromUtf8(payload),
                                                static_cast<DataFormatType>(qBound(0, format, 5))))
                    chosen = "Text";
                messagePanel->setDataFormat(chosen);
                messagePanel->setMessage(binary ? QString::fromLatin1(payload.toHex(' '))
                                                : QString::fromUtf8(payload));
            });
    // Connection panel
    connect(connectionPanel, &ConnectionPanel::connectRequested,
            this, &MainWindow::onConnectRequested);
    connect(connectionPanel, &ConnectionPanel::tcpInviteRequested,
            this, &MainWindow::onTcpInviteRequested);
    connect(connectionPanel, &ConnectionPanel::disconnectRequested,
            this, &MainWindow::onDisconnectRequested);
    connect(connectionPanel, &ConnectionPanel::protocolChanged,
            this, &MainWindow::onClientProtocolChanged);
    connect(connectionPanel, &ConnectionPanel::httpPollingToggled,
            this, &MainWindow::onHttpPollingToggled);
    
    // Server panel
    connect(serverPanel, &ServerPanel::startServerRequested,
            this, &MainWindow::onStartServerRequested);
    connect(serverPanel, &ServerPanel::stopServerRequested,
            this, &MainWindow::onStopServerRequested);
    connect(serverPanel, &ServerPanel::protocolChanged,
            this, &MainWindow::onServerProtocolChanged);
    connect(serverPanel, &ServerPanel::configurationChanged,
            this, &MainWindow::onServerConfigurationChanged);
    
    // Message panel
    connect(messagePanel, &MessagePanel::sendRequested,
            this, &MainWindow::onSendRequested);
    connect(messagePanel, &MessagePanel::formatChanged,
            this, &MainWindow::onFormatChanged);
    connect(messagePanel, &MessagePanel::loadMessageRequested,
            this, &MainWindow::onLoadMessageRequested);
    connect(messagePanel, &MessagePanel::saveMessageRequested,
            this, &MainWindow::onSaveMessageRequested);
    
    // Server panel send mode
    connect(serverPanel, &ServerPanel::sendModeChanged,
            this, &MainWindow::onSendModeChanged);
    
    // Display panel
    connect(displayPanel, &DisplayPanel::exportMessagesRequested,
            this, &MainWindow::onExportMessagesRequested);
    connect(displayPanel, &DisplayPanel::exportLogsRequested,
            this, &MainWindow::onExportLogsRequested);
}

// Connection handlers
void MainWindow::onConnectRequested()
{
    if (connectionPanel->isConnected()) {
        onDisconnectRequested();
        return;
    }
    
    if (!validateInputs()) {
        return;
    }
    
    const auto protocol = protocolForLabel(connectionPanel->getProtocol());
    const QString host = expandWorkspace(connectionPanel->getHost());
    if (host.isEmpty())
        return;
    activeClientEndpoint = host;
    configureTransports();
    const int port = connectionPanel->getPort();
    if (!networkSession->connectClient(protocol, host, quint16(port), messagePanel->getFormat())) {
        QMessageBox::warning(this, "Connection Error", "Failed to connect via UDP");
        return;
    }

    switch (protocol) {
    case Protocol::Tcp:
        logMessage(QString("Connecting to TCP server at %1:%2").arg(host).arg(port), "[CONNECT] ");
        break;
    case Protocol::Udp:
        logMessage(QString("Configuring UDP endpoint at %1:%2").arg(host).arg(port), "[CONNECT] ");
        break;
    case Protocol::WebSocket:
        logMessage(QString("Connecting to WebSocket server at %1").arg(host), "[CONNECT] ");
        break;
    case Protocol::Http:
        connectionPanel->setConnectionState(true);
        logMessage(QString("HTTP client ready for %1").arg(host), "[CONNECT] ");
        if (connectionPanel->isHttpPollingEnabled()) {
            networkSession->startHttpPolling(host);
            logMessage("HTTP long-polling enabled", "[HTTP] ");
        }
        break;
    }
}

void MainWindow::onTcpInviteRequested()
{
    if (connectionPanel->getProtocol() != "TCP" || networkSession->hasConnectedClient())
        return;
    configureTransports();
    if (showTcpInviteDialog(this, *networkSession, messagePanel->getFormat())) {
        serverPanel->setSendTarget(ServerPanel::RemoteServer);
        logMessage("TCP invite connected via " + networkSession->tcpInviteEndpoint(), "[CONNECT] ");
        updateStatus();
    }
}

void MainWindow::onDisconnectRequested()
{
    replay.stop("Connection closed");
    const QString protocol = connectionPanel->getProtocol();
    const bool wasInvite = !networkSession->tcpInviteEndpoint().isEmpty();
    networkSession->disconnectClient(protocolForLabel(protocol));

    connectionPanel->setConnectionState(false);
    updateStatus();
    logMessage(wasInvite ? "TCP invite disconnected" : QString("Disconnected from %1 server").arg(protocol),
               "[DISCONNECT] ");
}

void MainWindow::onClientProtocolChanged(const QString &protocol)
{
    networkSession->disconnectClients(true);

    connectionPanel->setConnectionState(false);
    updateStatus();
    statusPanel->setProtocolInfo(protocol, serverPanel->getProtocol());
    logMessage(QString("Client protocol changed to %1").arg(protocol), "[INFO] ");
}

// Server handlers
void MainWindow::onStartServerRequested()
{
    configureTransports();
    QString protocol = serverPanel->getProtocol();
    int port = serverPanel->getPort();
    const QString bindAddressText = serverPanel->getBindAddressText();
    const bool success = networkSession->startServer(protocolForLabel(protocol), quint16(port),
                                                     serverPanel->getBindAddress(),
                                                     messagePanel->getFormat());

    if (success) {
        serverPanel->setServerState(true);
        statusPanel->setServerStatus("Running", true);
        updateStatus();
        logMessage(QString("%1 started on %2:%3").arg(protocol, bindAddressText).arg(port), "[SERVER] ");
    } else {
        QMessageBox::critical(this, "Server Error",
            QString("Failed to start %1 on %2:%3\n\nPlease check if the port is already in use and whether the selected bind address is available.")
                .arg(protocol, bindAddressText)
                .arg(port));
        logMessage(QString("Failed to start %1 on %2:%3").arg(protocol, bindAddressText).arg(port), "[ERROR] ");
    }
}

void MainWindow::onStopServerRequested()
{
    if (replayTransport && replayTransport->side == Side::Server)
        replay.stop("Server stopped");
    const QString protocol = serverPanel->getProtocol();
    networkSession->stopServer(protocolForLabel(protocol));
    serverPanel->setServerState(false);
    serverPanel->clearClients();
    statusPanel->setServerStatus("Stopped", false);
    statusPanel->setClientCount(0);
    logMessage(QString("%1 stopped").arg(protocol), "[SERVER] ");
}

void MainWindow::onServerProtocolChanged(const QString &protocol)
{
    networkSession->stopServers();

    // Clear client lists
    serverPanel->clearClients();
    
    serverPanel->setServerState(false);
    updateStatus();
    statusPanel->setProtocolInfo(connectionPanel->getProtocol(), protocol);
    networkInfoPanel->updateServerContext(protocol, serverPanel->getBindAddressText(), serverPanel->getPort());
    logMessage(QString("Server protocol changed to %1").arg(protocol), "[INFO] ");
}

void MainWindow::onServerConfigurationChanged()
{
    networkInfoPanel->updateServerContext(serverPanel->getProtocol(),
                                          serverPanel->getBindAddressText(),
                                          serverPanel->getPort());
    updateStatusBar();
}

void MainWindow::onSendModeChanged(const QString &mode)
{
    updateSendButtonState();
    logMessage(QString("Send mode changed to %1").arg(mode), "[INFO] ");
}

// Prepare the payload, route it through the network session, and update the UI.
void MainWindow::onSendRequested()
{
    if (replay.isActive() && !replayDispatch)
        return;
    sendFailed = false;
    auto fail = [this](const QString& reason) {
        sendFailed = true;
        if (replayDispatch)
            replay.stop(reason);
        else
            QMessageBox::warning(this, "Send failed", reason);
    };
    const bool ignoreBody = serverPanel->sendTarget() == ServerPanel::RemoteServer &&
                            connectionPanel->getProtocol() == "HTTP" &&
                            QStringList{"GET", "HEAD"}.contains(connectionPanel->getHttpMethod());
    QString messageText = ignoreBody       ? QString()
                          : replayDispatch ? replayText
                                           : expandWorkspace(messagePanel->getMessage());
    const bool bodyOptional =
        serverPanel->sendTarget() == ServerPanel::RemoteServer &&
        connectionPanel->getProtocol() == "HTTP" &&
        QStringList{"GET", "HEAD", "OPTIONS"}.contains(connectionPanel->getHttpMethod());
    if (messageText.isEmpty() && !bodyOptional) {
        fail("Message cannot be empty");
        return;
    }

    DataFormatType format = replayDispatch ? replayFormat : messagePanel->getFormat();
    if (!(bodyOptional && messageText.isEmpty()) &&
        !DataMessage::validateInput(messageText, format)) {
        fail("Invalid input for selected format");
        return;
    }

    QVariant parsedData = DataMessage::parseInput(messageText, format);
    DataMessage msg(format, parsedData);
    if (format != DataFormatType::BINARY && format != DataFormatType::HEX)
        msg = DataMessage::deserialize(messageText.toUtf8(), format);
    QString timestamp = QDateTime::currentDateTime().toString("yyyy-MM-dd HH:mm:ss");

    const auto sendTarget = serverPanel->sendTarget();
    if (sendTarget != ServerPanel::RemoteServer) {
        const QString serverLabel = serverPanel->getProtocol();
        const auto protocol = protocolForLabel(serverLabel);
        const QString name = NetworkSession::protocolName(protocol);
        if (sendTarget == ServerPanel::Broadcast) {
            if (!networkSession->broadcast(protocol, msg)) {
                fail("Server not listening");
                return;
            }
            if (protocol == Protocol::Udp) {
                displayPanel->appendSentMessage("UDP broadcast to observed peers: " + messageText);
            } else {
                const bool queued = protocol == Protocol::Http;
                const QString label = serverLabel + (queued ? " Broadcast (queued)" : " Broadcast");
                displayPanel->appendSentMessage(
                    QString("[%1] → %2:\n%3").arg(timestamp, label, messageText));
                logMessage(serverLabel + (queued ? " queued broadcast" : " broadcast to all clients"),
                           "[SEND] ");
            }
            recordMessage("sent", name, "broadcast", serverPanel->getPort(), msg);
            return;
        }

        const QString peer = serverPanel->getTargetClient();
        if (peer.isEmpty()) {
            fail("No client selected");
            return;
        }
        if (!networkSession->sendToPeer(protocol, peer, msg)) {
            fail("Client not found or disconnected");
            return;
        }
        displayPanel->appendSentMessage(
            QString("[%1] → %2 to %3:\n%4").arg(timestamp, serverLabel, peer, messageText));
        logMessage(QString("%1 sent to %2").arg(serverLabel, peer), "[SEND] ");
        const int colon = peer.lastIndexOf(':');
        recordMessage("sent", name, colon > 0 ? peer.left(colon) : peer,
                      colon > 0 ? peer.mid(colon + 1).toInt() : 0, msg);
        return;
    }

    const QString label = connectionPanel->getProtocol();
    const auto protocol = protocolForLabel(label);
    if (protocol == Protocol::Http) {
        const QString url = expandWorkspace(connectionPanel->getHost());
        configureTransports();
        const auto requestId =
            networkSession->sendHttpRequest(url, connectionPanel->getHttpMethod(), msg);
        if (replayDispatch)
            replayHttpRequestId = requestId;
        return;
    }
    if (!networkSession->sendToRemote(protocol, msg)) {
        fail("Not connected");
        return;
    }
    const QString inviteEndpoint = networkSession->tcpInviteEndpoint();
    const int port = protocol == Protocol::WebSocket || !inviteEndpoint.isEmpty()
                         ? 0 : connectionPanel->getPort();
    const QString destination = inviteEndpoint.isEmpty()
                                    ? endpointLabel(connectionPanel->getHost(), port)
                                    : inviteEndpoint;
    displayPanel->appendSentMessage(
        QString("[%1] → %2 to %3:\n%4").arg(timestamp, label, destination, messageText));
    logMessage("Sent via " + label, "[SEND] ");
    recordMessage("sent", label, inviteEndpoint.isEmpty() ? activeClientEndpoint : inviteEndpoint,
                  port, msg);
}

void MainWindow::onFormatChanged(const QString &format)
{
    networkSession->setFormat(messagePanel->getFormat());

    logMessage(QString("Data format changed to %1").arg(format), "[INFO] ");
}

void MainWindow::onLoadMessageRequested()
{
    QString defaultLoc = FileManager::getDefaultSaveLocation();
    QString filter = "JSON Files (*.json);;XML Files (*.xml);;CSV Files (*.csv);;Text Files (*.txt);;All Files (*)";
    QString filename = QFileDialog::getOpenFileName(this, "Load Message", defaultLoc, filter);
    
    if (!filename.isEmpty()) {
        DataFormatType format = messagePanel->getFormat();
        QString content = FileManager::loadMessageFromFile(filename, format);
        if (!content.isEmpty()) {
            messagePanel->setMessage(content);
            QString formatStr = messagePanel->getDataFormat();
            QMessageBox::information(this, "Success", formatStr + " file loaded successfully");
            logMessage(QString("Message loaded from %1").arg(filename), "[FILE] ");
        } else {
            QMessageBox::warning(this, "Error", "Failed to load message from file");
        }
    }
}

void MainWindow::onSaveMessageRequested()
{
    QString defaultLoc = FileManager::getDefaultSaveLocation();
    QString formatStr = messagePanel->getDataFormat().toLower();
    QString defaultName = "/message." + formatStr;
    QString filter = "JSON Files (*.json);;XML Files (*.xml);;CSV Files (*.csv);;Text Files (*.txt);;All Files (*)";
    QString filename = QFileDialog::getSaveFileName(this, "Save Message", defaultLoc + defaultName, filter);
    
    if (!filename.isEmpty()) {
        QString content = messagePanel->getMessage();
        DataFormatType format = messagePanel->getFormat();
        if (FileManager::saveMessageToFile(content, filename, format)) {
            QString displayFormat = messagePanel->getDataFormat();
            QMessageBox::information(this, "Success", displayFormat + " file saved successfully");
            logMessage(QString("Message saved to %1").arg(filename), "[FILE] ");
        } else {
            QMessageBox::warning(this, "Error", "Failed to save message to file");
        }
    }
}

// Display handlers
void MainWindow::onExportMessagesRequested()
{
    QString defaultLoc = FileManager::getDefaultSaveLocation();
    QString filename = QFileDialog::getSaveFileName(this, "Export Messages", 
        defaultLoc + "/messages.json", 
        "JSON Files (*.json);;Text Files (*.txt);;CSV Files (*.csv);;All Files (*)");
    
    if (!filename.isEmpty()) {
        // Detect format from file extension
        QString format = "json";
        if (filename.endsWith(".txt")) format = "txt";
        else if (filename.endsWith(".csv")) format = "csv";
        
        if (ExportManager::exportMessages(receivedMessages, format, filename)) {
            QMessageBox::information(this, "Success", "Messages exported successfully to: " + filename);
            logMessage(QString("Messages exported to %1").arg(filename), "[EXPORT] ");
        } else {
            QMessageBox::warning(this, "Error", "Failed to export messages");
        }
    }
}

void MainWindow::onExportLogsRequested()
{
    QString defaultLoc = FileManager::getDefaultSaveLocation();
    QString filename = QFileDialog::getSaveFileName(this, "Export Logs", 
        defaultLoc + "/logs.txt", 
        "Text Files (*.txt);;CSV Files (*.csv);;All Files (*)");
    
    if (!filename.isEmpty()) {
        // Detect format from file extension
        QString format = filename.endsWith(".csv") ? "csv" : "txt";
        
        QStringList logs;
        logs << displayPanel->getLogs();
        if (ExportManager::exportLogs(logs, format, filename)) {
            QMessageBox::information(this, "Success", "Logs exported successfully to: " + filename);
            logMessage(QString("Logs exported to %1").arg(filename), "[EXPORT] ");
        } else {
            QMessageBox::warning(this, "Error", "Failed to export logs");
        }
    }
}

void MainWindow::onDataReceived(Transport transport, const DataMessage& msg, const QString& source,
                                const QString& timestamp)
{
    if (replay.isActive() && !(transport == httpClientTransport) && replayTransport == transport &&
        (serverPanel->sendTarget() != ServerPanel::SelectedClient ||
         source == serverPanel->getTargetClient() ||
         source.startsWith(serverPanel->getTargetClient() + " [")))
        replay.receive(msg.serialize());
    receivedMessages.append(msg);
    receivedBytes += msg.serialize().size();
    while (!receivedMessages.isEmpty() &&
           (receivedMessages.size() > 2000 || receivedBytes > 64 * 1024 * 1024)) {
        receivedBytes -= receivedMessages.first().serialize().size();
        receivedMessages.removeFirst();
    }

    const QString protocol = NetworkSession::protocolName(transport.protocol);
    const QString message = QString("[%1] ← %2 from %3:\n%4\n")
                                .arg(timestamp, protocol, source, msg.toDisplayString());
    const bool server = transport.side == Side::Server;
    displayPanel->appendReceivedMessage(message, server);
    logMessage(QString("%1 received %2 message from %3")
                   .arg(server ? "Server" : "Client", protocol, source), "[RECV] ");

    // Save to history database
    QString host = source;
    int port = 0;
    
    // Parse host and port from source
    if (protocol == "HTTP") {
        if (source.startsWith("http://") || source.startsWith("https://")) {
            QUrl url(source.split(" ").first());
            host = url.host();
            port = url.port(url.scheme() == "https" ? 443 : 80);
        } else {
            QStringList parts = source.split(" ").first().split(":");
            if (parts.size() >= 2) {
                port = parts.last().toInt();
                parts.removeLast();
                host = parts.join(":");
            }
        }
    } else if (!source.startsWith("tls://") && !source.startsWith("tcp://")) {
        QStringList parts = source.split(":");
        if (parts.size() >= 2) {
            port = parts.last().toInt();
            parts.removeLast();
            host = parts.join(":");
        }
    }

    if (!recordMessage("received", protocol, host, port, msg, source)) {
        logMessage("Failed to save message to history", "[WARN] ");
    }

    // Save settings on successful receive
    saveSettings();
}

void MainWindow::onClientConnected(const QString &clientInfo)
{
    serverPanel->addClient(clientInfo);
    statusPanel->setClientCount(serverPanel->getClientCount());
    
    updateSendButtonState();
    logMessage(QString("Client connected: %1").arg(clientInfo), "[CLIENT] ");
}

void MainWindow::onClientDisconnected(const QString &clientInfo)
{
    serverPanel->removeClient(clientInfo);
    statusPanel->setClientCount(serverPanel->getClientCount());
    
    updateSendButtonState();
    logMessage(QString("Client disconnected: %1").arg(clientInfo), "[CLIENT] ");
}

void MainWindow::onNetworkError(Transport transport, const QString& error)
{
    sendFailed = true;
    const bool isHttpClient = transport == httpClientTransport;
    if (replayTransport == transport && (!isHttpClient || replayDispatch))
        replay.stop(error);
    if (!isHttpClient) {
        const bool server = transport.side == Side::Server;
        const QString protocol = NetworkSession::protocolName(transport.protocol);
        const QString relay = !server && transport.protocol == Protocol::Tcp
                                  ? networkSession->tcpInviteEndpoint() : QString();
        const QString endpoint =
            server ? endpointLabel(serverPanel->getBindAddressText(), serverPanel->getPort())
            : !relay.isEmpty() ? relay
                   : endpointLabel(
                         activeClientEndpoint.isEmpty() ? connectionPanel->getHost()
                                                        : activeClientEndpoint,
                         protocol == "TCP" || protocol == "UDP" ? connectionPanel->getPort() : 0);
        displayPanel->inspector()->append(
            DataMessage::deserialize(QByteArray(""), DataFormatType::TEXT), "ERROR", protocol,
            endpoint, error);
    }
    logMessage(QString("Network error: %1").arg(error), "[ERROR] ");
    statusPanel->setStatusMessage("Network error: " + error);
    updateStatus();
}

void MainWindow::onHttpPollingToggled(bool enabled)
{
    if (enabled && networkSession->isClientConnected(Protocol::Http)) {
        const QString url = expandWorkspace(connectionPanel->getHost());
        networkSession->startHttpPolling(url);
        logMessage("HTTP long-polling enabled", "[HTTP] ");
    } else {
        networkSession->stopHttpPolling();
        logMessage("HTTP long-polling disabled", "[HTTP] ");
    }
}

// Theme handlers
void MainWindow::onThemeChanged()
{
    // Apply theme to the entire application
    ThemeManager::instance().applyTheme(this);
#ifdef COMMLINK_MOBILE_UI
    setStyleSheet(styleSheet() + QStringLiteral(
        "QPushButton, QComboBox, QLineEdit, QSpinBox, QDateTimeEdit { min-height: 34px; }"
        "QTabBar::tab { padding: 10px 8px; min-height: 24px; }"
        "QMenuBar::item { padding: 10px; }"));
#endif
    
    // Update menu checkmarks
    ThemeManager::Theme theme = ThemeManager::instance().currentTheme();
    if (theme == ThemeManager::Theme::Light) {
        lightModeAction->setChecked(true);
    } else if (theme == ThemeManager::Theme::Dark) {
        darkModeAction->setChecked(true);
    } else {
        autoModeAction->setChecked(true);
    }
    
    // Update status bar to reflect theme change
    updateStatus();
}

void MainWindow::onToggleLightMode()
{
    ThemeManager::instance().setTheme(ThemeManager::Theme::Light);
    logMessage("Theme changed to Light Mode", "[THEME] ");
}

void MainWindow::onToggleDarkMode()
{
    ThemeManager::instance().setTheme(ThemeManager::Theme::Dark);
    logMessage("Theme changed to Dark Mode", "[THEME] ");
}

void MainWindow::onToggleAutoMode()
{
    ThemeManager::instance().setTheme(ThemeManager::Theme::Auto);
    logMessage("Theme changed to System Default", "[THEME] ");
}

// Utility
void MainWindow::showShortcutsHelp()
{
    auto *dialog = new QDialog(this);
    dialog->setWindowTitle("Keyboard Shortcuts");
    dialog->setMinimumWidth(500);
    dialog->setMinimumHeight(400);
    
    auto *layout = new QVBoxLayout(dialog);
    
    auto *table = new QTableWidget(11, 2);
    table->setHorizontalHeaderLabels({"Shortcut", "Action"});
    table->horizontalHeader()->setStretchLastSection(true);
    table->verticalHeader()->setVisible(false);
    table->setEditTriggers(QAbstractItemView::NoEditTriggers);
    
    QStringList shortcuts = {
        "F1", "Show this help",
        "Ctrl+Return", "Send message",
        "Ctrl+K", "Connect/Disconnect",
        "Ctrl+O", "Load message from file",
        "Ctrl+S", "Save message to file",
        "Ctrl+L", "Clear all messages",
        "Ctrl+E", "Export messages",
        "Ctrl+Shift+E", "Export logs",
        "Ctrl+R", "Start/Stop server",
        "Ctrl+Q", "Quit application",
        "Esc", "Close dialogs"
    };
    
    for (int i = 0; i < shortcuts.size(); i += 2) {
        int row = i / 2;
        table->setItem(row, 0, new QTableWidgetItem(shortcuts[i]));
        table->setItem(row, 1, new QTableWidgetItem(shortcuts[i + 1]));
    }
    
    table->resizeColumnsToContents();
    layout->addWidget(table);
    
    auto *closeBtn = new QPushButton("Close");
    connect(closeBtn, &QPushButton::clicked, dialog, &QDialog::accept);
    layout->addWidget(closeBtn);
    
    dialog->exec();
}

bool MainWindow::validateInputs()
{
    QString host = connectionPanel->getHost();
    int port = connectionPanel->getPort();
    QString protocol = connectionPanel->getProtocol();
    
    if (host.trimmed().isEmpty()) {
        QMessageBox::warning(this, "Invalid Input", "Host cannot be empty");
        return false;
    }
    
    // Skip port validation for WebSocket and HTTP (they use full URLs)
    if (protocol != "WebSocket" && protocol != "HTTP") {
        if (port < 1 || port > 65535) {
            QMessageBox::warning(this, "Invalid Input", "Port must be between 1 and 65535");
            return false;
        }
    }
    
    return true;
}

void MainWindow::updateStatus()
{
    workbenchPanel->setConnectionActive(networkSession->hasConnectedClient() ||
                                        serverPanel->isServerRunning() || replay.isActive());
    updateClientStatus();
    updateServerStatus();
    updateSendButtonState();
    updateStatusBar();
}

void MainWindow::updateStatusBar()
{
    const bool anyClientConnected = networkSession->hasConnectedClient();
    const bool anyServerListening = networkSession->hasListeningServer();

    const QString relay = networkSession->tcpInviteEndpoint();
    QString sendStatus = !relay.isEmpty() ? "TX: " + relay : anyClientConnected
        ? QString("TX: %1:%2").arg(connectionPanel->getHost()).arg(connectionPanel->getPort())
        : "TX: Idle";
    QString recvStatus = anyServerListening ? 
        QString("RX: %1:%2").arg(serverPanel->getBindAddressText()).arg(serverPanel->getPort()) : "RX: Idle";
    QString themeStatus = QString("UI: %1").arg(ThemeManager::instance().getThemeName());
    QString status = QString("%1 | %2 | %3").arg(sendStatus, recvStatus, themeStatus);
    
    statusPanel->setStatusMessage(status);
}

void MainWindow::updateClientStatus()
{
    const bool anyConnected = networkSession->hasConnectedClient();

    QString protocol = connectionPanel->getProtocol();
    statusPanel->setClientStatus(anyConnected ? QString("Connected (%1)").arg(protocol) : "Disconnected", anyConnected);

    connectionPanel->setConnectionState(anyConnected);
}

void MainWindow::updateServerStatus()
{
    const bool anyListening = networkSession->hasListeningServer();

    QString protocol = serverPanel->getProtocol();
    statusPanel->setServerStatus(anyListening ? QString("Running (%1)").arg(protocol) : "Stopped", anyListening);
}

void MainWindow::updateSendButtonState()
{
    const bool clientConnected = networkSession->hasConnectedClient();
    const bool serverHasClients = serverPanel->getClientCount() > 0;
    const bool serverListening = networkSession->hasListeningServer();

    auto sendTarget = serverPanel->sendTarget();

    bool canSend = false;
    if (sendTarget == ServerPanel::RemoteServer) {
        canSend = clientConnected || (connectionPanel->getProtocol() == "HTTP");
    } else if (sendTarget == ServerPanel::Broadcast) {
        canSend = serverListening && serverHasClients;
    } else if (sendTarget == ServerPanel::SelectedClient) {
        canSend = serverListening && !serverPanel->getTargetClient().isEmpty();
    }

    messagePanel->setSendButtonEnabled(canSend);
}

void MainWindow::logMessage(const QString &message, const QString &prefix)
{
    displayPanel->appendLogMessage(prefix + message);
    statusPanel->setStatusMessage(message);
}

void MainWindow::saveSettings()
{
    QSettings settings("CommLink", "ModularGUI");
    settings.setValue("workspaceState",
                      QJsonDocument(captureWorkspace()).toJson(QJsonDocument::Compact));
    settings.setValue("geometry", saveGeometry());
    settings.setValue("clientProtocol", connectionPanel->getProtocol());
    settings.setValue("clientHost", connectionPanel->getHost());
    settings.setValue("clientPort", connectionPanel->getPort());
    settings.setValue("serverProtocol", serverPanel->getProtocol());
    settings.setValue("serverBindAddress", serverPanel->getBindAddressText());
    settings.setValue("serverPort", serverPanel->getPort());
    settings.setValue("dataFormat", messagePanel->getDataFormat());
}

void MainWindow::loadSettings()
{
    QSettings settings("CommLink", "ModularGUI");
#ifndef COMMLINK_MOBILE_UI
    restoreGeometry(settings.value("geometry").toByteArray());
#endif
    
    if (settings.contains("clientProtocol")) {
        connectionPanel->setProtocol(settings.value("clientProtocol").toString());
    }
    if (settings.contains("clientHost")) {
        connectionPanel->setHost(settings.value("clientHost").toString());
    }
    if (settings.contains("clientPort")) {
        connectionPanel->setPort(settings.value("clientPort").toInt());
    }
    if (settings.contains("serverProtocol")) {
        serverPanel->setProtocol(settings.value("serverProtocol").toString());
    }
    if (settings.contains("serverBindAddress")) {
        serverPanel->setBindAddress(settings.value("serverBindAddress").toString());
    }
    if (settings.contains("serverPort")) {
        serverPanel->setPort(settings.value("serverPort").toInt());
    }
    if (settings.contains("dataFormat")) {
        messagePanel->setDataFormat(settings.value("dataFormat").toString());
    }

    const auto state =
        QJsonDocument::fromJson(settings.value("workspaceState").toByteArray()).object();
    const int retention = qBound(0, state["options"].toObject()["retentionDays"].toInt(), 3650);
    if (retention > 0)
        historyManager.deleteOldMessages(retention);
    if (!state.isEmpty())
        restoreWorkspace(state);

    networkInfoPanel->updateServerContext(serverPanel->getProtocol(),
                                          serverPanel->getBindAddressText(),
                                          serverPanel->getPort());
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    replay.stop("Application closing");
    networkSession->disconnectClients();
    networkSession->stopServers();

    // Save settings
    saveSettings();
    ThemeManager::instance().saveSettings();
    
    event->accept();
    QApplication::quit();
}

QJsonObject MainWindow::captureWorkspace() const {
    return {{"version", 1},
            {"workspaceName", workbenchPanel->profileName()},
            {"sessionId", historyManager.getCurrentSessionId()},
            {"clientProtocol", connectionPanel->getProtocol()},
            {"host", connectionPanel->getHost()},
            {"port", connectionPanel->getPort()},
            {"serverProtocol", serverPanel->getProtocol()},
            {"serverPort", serverPanel->getPort()},
            {"bind", serverPanel->getBindAddressText()},
            {"format", messagePanel->getDataFormat()},
            {"payload", messagePanel->getMessage()},
            {"httpMethod", connectionPanel->getHttpMethod()},
            {"httpPolling", connectionPanel->isHttpPollingEnabled()},
            {"sendTarget", int(serverPanel->sendTarget())},
            {"options", workbenchPanel->options()}};
}
bool MainWindow::restoreWorkspace(const QJsonObject& state) {
    if (replay.isActive() || networkSession->hasConnectedClient() || serverPanel->isServerRunning()) {
        QMessageBox::information(
            this, "Workspace",
            "Disconnect clients and stop the server before opening a workspace.");
        return false;
    }
    // Cancel unfinished connection attempts before replacing endpoint settings.
    networkSession->disconnectClients();
    if (!historyManager.restoreSession(state["sessionId"].toString()))
        historyManager.startNewSession();
    workbenchPanel->setProfileName(state["workspaceName"].toString());
    connectionPanel->setProtocol(state["clientProtocol"].toString("TCP"));
    connectionPanel->setHost(state["host"].toString("127.0.0.1"));
    connectionPanel->setPort(state["port"].toInt(5000));
    serverPanel->setProtocol(state["serverProtocol"].toString("TCP Server"));
    serverPanel->setPort(state["serverPort"].toInt(8080));
    serverPanel->setBindAddress(state["bind"].toString("127.0.0.1"));
    messagePanel->setDataFormat(state["format"].toString("JSON"));
    messagePanel->setMessage(state["payload"].toString());
    const int target = state["sendTarget"].toInt();
    serverPanel->setSendTarget(target >= 0 && target <= 2
                                   ? static_cast<ServerPanel::SendTarget>(target)
                                   : ServerPanel::RemoteServer);
    workbenchPanel->setOptions(state["options"].toObject());
    connectionPanel->setHttpMethod(state["httpMethod"].toString("POST"));
    connectionPanel->setHttpPollingEnabled(state["httpPolling"].toBool());
    restoreConversation();
    return true;
}
QString MainWindow::expandWorkspace(const QString& text) {
    QString error;
    const auto value =
        WorkspaceStore::expand(text, workbenchPanel->options()["variables"].toObject(), &error);
    if (!error.isEmpty())
        QMessageBox::warning(this, "Workspace variable", error);
    return value;
}
void MainWindow::configureTransports() {
    const auto options = workbenchPanel->options();
    const int mode = options["framing"].toInt();
    const auto framing = static_cast<StreamFramer::Mode>(qBound(0, mode, 3));
    QByteArray delimiter = QByteArray::fromHex(options["delimiter"].toString("0a").toLatin1());
    if (delimiter.isEmpty())
        delimiter = "\n";
    networkSession->configureTcp(framing, delimiter, options["keepAlive"].toBool());
    QList<QPair<QString, QString>> headers;
    for (const auto& line : options["headers"].toString().split('\n')) {
        const int colon = line.indexOf(':');
        if (colon > 0)
            headers.append(qMakePair(line.left(colon).trimmed(),
                                     expandWorkspace(line.mid(colon + 1).trimmed())));
    }
    const QString authorization = workbenchPanel->authorizationHeader();
    if (!authorization.isEmpty())
        headers.append(qMakePair(QString("Authorization"), authorization));
    networkSession->configureHttp(qBound(100, options["timeoutMs"].toInt(30000), 300000), headers);
    networkSession->setWebSocketPingInterval(qBound(0, options["pingMs"].toInt(), 300000));
}
bool MainWindow::recordMessage(const QString& direction, const QString& protocol,
                               const QString& host, int port, const DataMessage& message,
                               const QString& source) {
    if (direction == "sent" && sendFailed)
        return false;
    DataMessage captured = message;
    if (direction == "sent" && protocol == "TCP") {
        StreamFramer framer;
        framer.mode = static_cast<StreamFramer::Mode>(
            qBound(0, workbenchPanel->options()["framing"].toInt(), 3));
        framer.delimiter =
            QByteArray::fromHex(workbenchPanel->options()["delimiter"].toString("0a").toLatin1());
        captured.wireBytes = framer.encode(message.serialize());
    }
    const auto timestamp = QDateTime::currentDateTimeUtc();
    QString details = direction == "sent"
                          ? "Queued to transport; remote delivery is not acknowledged.\n" + source
                          : (protocol == "HTTP" ? httpDetails + "\n" + source : source);
    const qint64 elapsed = direction == "received" && protocol == "HTTP" ? httpElapsed : -1;
    displayPanel->inspector()->append(captured, direction == "sent" ? "TX queued" : "RX", protocol,
                                      endpointLabel(host, port), details, elapsed,
                                      timestamp.toString(Qt::ISODateWithMs));
    return historyManager.saveMessage(direction, protocol, host, port, captured, source, timestamp,
                                      {{"details", details}, {"elapsedMs", elapsed}});
}

void MainWindow::restoreConversation() {
    displayPanel->clearAllMessages();
    receivedMessages.clear();
    receivedBytes = 0;
    QList<QVariantMap> restored;
    qint64 bytes = 0;
    const auto filter = "session:" + historyManager.getCurrentSessionId();
    // Fetch bounded pages so restoring a history of large payloads cannot allocate
    // all of the session's BLOBs before the inspector's retention limit applies.
    for (int offset = 0; offset < 2000; ++offset) {
        const auto page = historyManager.getMessages(filter, QDateTime(), QDateTime(), 1, offset);
        if (page.isEmpty())
            break;
        const auto& row = page.first();
        if (row["raw_payload"].isNull())
            continue;
        const qint64 size =
            row["raw_payload"].toByteArray().size() + row["raw_wire"].toByteArray().size();
        if (bytes + size > 64 * 1024 * 1024)
            break;
        bytes += size;
        restored.prepend(row);
    }
    for (const auto& row : restored) {
        auto message = DataMessage::deserialize(
            row["raw_payload"].toByteArray(),
            static_cast<DataFormatType>(qBound(0, row["format_type"].toInt(), 5)));
        message.wireBytes = row["raw_wire"].toByteArray();
        const auto metadata = row["metadata"].toMap();
        const bool sent = row["direction"] == "sent";
        displayPanel->inspector()->append(
            message, sent ? "TX queued" : "RX", row["protocol"].toString(),
            endpointLabel(row["host"].toString(), row["port"].toInt()),
            metadata.value("details", row["sender_info"]).toString(),
            metadata.value("elapsedMs", -1).toLongLong(), row["timestamp"].toString());
        if (!sent) {
            receivedMessages.append(message);
            receivedBytes += message.serialize().size();
        }
    }
}
