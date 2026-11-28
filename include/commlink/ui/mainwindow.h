#pragma once
#include <QtWidgets/QMainWindow>
#include <QtWidgets/QMenuBar>
#include <QAction>
#include <QtCore/QSettings>
#include <QtGui/QCloseEvent>
#include <optional>
#include "commlink/network/networksession.h"

// Core components
#include "../core/filemanager.h"
#include "../core/exportmanager.h"
#include "../core/messagehistorymanager.h"
#include "../core/logger.h"
#include "thememanager.h"

// UI Panels
#include "../core/replayengine.h"
#include "../core/workspacestore.h"
#include "connectionpanel.h"
#include "displaypanel.h"
#include "messagepanel.h"
#include "networkinfopanel.h"
#include "serverpanel.h"
#include "statuspanel.h"
#include "workbenchpanel.h"

/**
 * @brief Main application window with modular UI components
 * 
 * Orchestrates all UI panels and manages network communication.
 * This is a complete rewrite of the monolithic GUI with a modular architecture.
 * 
 * @section flow_sec Code Flow Overview
 * 
 * The MainWindow follows a signal-slot orchestration pattern:
 * 
 * @subsection startup_flow Application Startup Flow
 * 
 * 1. Constructor is called from main()
 * 2. setupNetworkConnections() - Connects signals from the NetworkSession
 * 3. setupUI() - Creates all 5 UI panels
 * 4. setupConnections() - Wires UI panel signals to MainWindow slots
 * 5. loadSettings() - Restores window state
 * 
 * @subsection connection_flow Connection Flow
 * 
 * User clicks "Connect" → ConnectionPanel emits connectRequested() → 
 * MainWindow::onConnectRequested() → NetworkSession::connectClient() →
 * NetworkSession emits clientStateChanged() → MainWindow::updateStatus()
 * 
 * @subsection send_flow Message Sending Flow
 * 
 * User types message → Clicks "Send" → MessagePanel emits sendRequested() →
 * MainWindow::onSendRequested() → Validates input → Parses to DataMessage →
 * NetworkSession routes the message to the appropriate protocol adapter →
 * UI updated + Database saved
 * 
 * @subsection receive_flow Message Receiving Flow
 * 
 * A protocol adapter receives and decodes a message →
 * NetworkSession emits messageReceived() → MainWindow::onDataReceived() →
 * DisplayPanel updated + Database saved + Logged
 * 
 * @see @ref CODE_FLOW.md for detailed flow documentation
 */
class MainWindow : public QMainWindow
{
    Q_OBJECT

public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override = default;

protected:
    void closeEvent(QCloseEvent *event) override;

private slots:
    // Connection handlers
    /**
     * @brief Handles client connection request from ConnectionPanel
     * 
     * Flow:
     * 1. Receives connectRequested() signal from ConnectionPanel
     * 2. Validates user inputs (host, port)
     * 3. Gets protocol, host, port from ConnectionPanel
     * 4. Delegates to NetworkSession::connectClient()
     * 5. Connection happens asynchronously
     * 6. When connected, NetworkSession emits clientStateChanged()
     * 7. MainWindow::updateStatus() is called to update UI
     * 
     * @note All network connections are asynchronous and non-blocking
     */
    void onConnectRequested();
    void onTcpInviteRequested();
    
    /**
     * @brief Handles client disconnection request
     * 
     * @flow
     * 1. Receives disconnectRequested() signal
     * 2. Delegates to NetworkSession::disconnectClient()
     * 3. Updates UI connection state
     */
    void onDisconnectRequested();
    
    /**
     * @brief Handles protocol change in ConnectionPanel
     * 
     * Updates UI fields visibility based on selected protocol
     */
    void onClientProtocolChanged(const QString &protocol);
    
    // Server handlers
    /**
     * @brief Handles server start request from ServerPanel
     * 
     * @flow
     * 1. Receives startServerRequested() signal
     * 2. Gets protocol and port from ServerPanel
     * 3. Delegates to NetworkSession::startServer()
     * 4. Server starts listening on specified port
     * 5. Updates UI to show server is running
     */
    void onStartServerRequested();
    
    /**
     * @brief Handles server stop request
     * 
     * Stops the server and updates UI
     */
    void onStopServerRequested();
    
    /**
     * @brief Handles server protocol change
     */
    void onServerProtocolChanged(const QString &protocol);
    void onServerConfigurationChanged();
    
    /**
     * @brief Handles send mode change (Client/Server Broadcast/Selected)
     */
    void onSendModeChanged(const QString &mode);
    
    // Message handlers
    /**
     * @brief Handles message send request from MessagePanel
     * 
     * Flow:
     * 1. Receives sendRequested() signal from MessagePanel
     * 2. Gets message text and format from MessagePanel
     * 3. Validates input format (JSON, XML, etc.)
     * 4. Parses input string to QVariant using DataMessage::parseInput()
     * 5. Creates DataMessage object with format and parsed data
     * 6. Checks send mode (Client or Server)
     * 7. If Client mode:
     *    - Gets protocol from ConnectionPanel
     *    - Routes through NetworkSession to the appropriate client
     *    - Network component serializes DataMessage to bytes
     *    - Bytes sent over network
     * 8. If Server mode:
     *    - Broadcasts to all clients or sends to selected client
     * 9. Updates DisplayPanel with sent message
     * 10. Logs the action
     * 11. Saves to database via MessageHistoryManager
     * 
     * @note Message serialization format depends on DataFormatType
     * @see DataMessage::serialize() for serialization details
     */
    void onSendRequested();
    
    /**
     * @brief Handles data format change
     * 
     * Synchronizes format across all network components
     */
    void onFormatChanged(const QString &format);
    
    /**
     * @brief Handles load message from file request
     */
    void onLoadMessageRequested();
    
    /**
     * @brief Handles save message to file request
     */
    void onSaveMessageRequested();
    
    // Display handlers
    /**
     * @brief Handles export messages request
     */
    void onExportMessagesRequested();
    
    /**
     * @brief Handles export logs request
     */
    void onExportLogsRequested();
    
    // Network event handlers
    /**
     * @brief Displays and persists a decoded message from the network session.
     */
    void onDataReceived(NetworkSession::Transport transport, const DataMessage& msg,
                        const QString& source, const QString& timestamp);
    
    /**
     * @brief Handles client connection event from servers
     * 
     * Called when a server receives a new client connection
     */
    void onClientConnected(const QString &clientInfo);
    
    /**
     * @brief Handles client disconnection event from servers
     */
    void onClientDisconnected(const QString &clientInfo);
    
    /**
     * @brief Handles network errors from all network components
     * 
     * Displays error in status panel and logs it
     */
    void onNetworkError(NetworkSession::Transport transport, const QString& error);
    
    /**
     * @brief Handles HTTP polling toggle
     */
    void onHttpPollingToggled(bool enabled);
    
    // Theme handlers
    void onThemeChanged();
    void onToggleLightMode();
    void onToggleDarkMode();
    void onToggleAutoMode();
    
    // Utility
    void showShortcutsHelp();

private:
    /**
     * @brief Sets up the user interface
     * 
     * Creates all UI panels and arranges them in a splitter layout:
     * - Left panel: ConnectionPanel, ServerPanel, MessagePanel
     * - Right panel: DisplayPanel, StatusPanel
     */
    void setupUI();
    
    /**
     * @brief Sets up the menu bar
     * 
     * Creates View menu with theme options and Help menu
     */
    void setupMenuBar();
    
    /**
     * @brief Sets up keyboard shortcuts
     * 
     * Configures shortcuts like Ctrl+Return for send, Ctrl+K for connect
     */
    void setupShortcuts();
    
    /**
     * @brief Wires UI panel signals to MainWindow slots
     * 
     * This function establishes all signal-slot connections between:
     * - UI Panels → MainWindow slots
     * 
     * Connections made:
     * - ConnectionPanel::connectRequested → MainWindow::onConnectRequested
     * - MessagePanel::sendRequested → MainWindow::onSendRequested
     * - ServerPanel::startServerRequested → MainWindow::onStartServerRequested
     * - DisplayPanel::exportMessagesRequested → MainWindow::onExportMessagesRequested
     * - And more...
     * 
     * @note Network session signals are connected in setupNetworkConnections().
     */
    void setupConnections();
    
    void setupNetworkConnections();
    
    /**
     * @brief Saves application settings
     * 
     * Saves window geometry, theme preference, etc. to QSettings
     */
    void saveSettings();
    
    /**
     * @brief Loads application settings
     * 
     * Restores window geometry, theme, etc. from QSettings
     */
    void loadSettings();
    
    bool validateInputs();
    void updateStatus();
    void updateClientStatus();
    void updateServerStatus();
    void updateSendButtonState();
    void updateStatusBar();
    void logMessage(const QString &message, const QString &prefix = "");

    QJsonObject captureWorkspace() const;
    bool restoreWorkspace(const QJsonObject& state);
    void configureTransports();
    void restoreConversation();
    bool recordMessage(const QString& direction, const QString& protocol, const QString& host,
                       int port, const DataMessage& message, const QString& source = QString());
    QString expandWorkspace(const QString& text);
    QString activeClientEndpoint;
    QString httpDetails;
    qint64 httpElapsed = -1;
    ReplayEngine replay;
    quint64 replayHttpRequestId = 0;
    std::optional<NetworkSession::Transport> replayTransport;
    QString replayText;
    DataFormatType replayFormat = DataFormatType::TEXT;
    bool replayDispatch = false;
    bool sendFailed = false;
    qint64 receivedBytes = 0;
    WorkspaceStore workspaceStore;
    WorkbenchPanel* workbenchPanel;
    // UI Panels
    ConnectionPanel *connectionPanel;
    ServerPanel *serverPanel;
    MessagePanel *messagePanel;
    NetworkInfoPanel *networkInfoPanel;
    DisplayPanel *displayPanel;
    StatusPanel *statusPanel;

    // Menu components
    QMenuBar *menuBar;
    QAction *lightModeAction;
    QAction *darkModeAction;
    QAction *autoModeAction;

    NetworkSession* const networkSession;

    // Business logic
    MessageHistoryManager historyManager;
    QList<DataMessage> receivedMessages;

    // Constants
#ifdef COMMLINK_MOBILE_UI
    static constexpr int DEFAULT_WIDTH = 390;
    static constexpr int DEFAULT_HEIGHT = 780;
    static constexpr int MIN_WIDTH = 280;
    static constexpr int MIN_HEIGHT = 320;
#else
    static constexpr int DEFAULT_WIDTH = 1400;
    static constexpr int DEFAULT_HEIGHT = 800;
    static constexpr int MIN_WIDTH = 1000;
    static constexpr int MIN_HEIGHT = 600;
#endif
};
