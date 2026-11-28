#include "tcpinvitedialog.h"
#include "commlink/network/networksession.h"

#include <QApplication>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QUrl>
#include <QVBoxLayout>

bool showTcpInviteDialog(QWidget* parent, NetworkSession& session, DataFormatType format)
{
    QDialog dialog(parent);
    dialog.setWindowTitle("TCP Invite");
    auto* layout = new QVBoxLayout(&dialog);
    auto* relayLabel = new QLabel("&Relay address");
    auto* relay = new QLineEdit;
    relay->setObjectName("inviteRelayAddress");
    relay->setPlaceholderText("tls://relay.example.com:443");
    relayLabel->setBuddy(relay);
    layout->addWidget(relayLabel);
    layout->addWidget(relay);

    auto* codeLabel = new QLabel("&Invite code");
    auto* code = new QLineEdit;
    code->setObjectName("tcpInviteCode");
    codeLabel->setBuddy(code);
    layout->addWidget(codeLabel);
    layout->addWidget(code);

    auto* actions = new QHBoxLayout;
    auto* create = new QPushButton("Create invite");
    create->setObjectName("createTcpInvite");
    auto* join = new QPushButton("Join");
    join->setObjectName("joinTcpInvite");
    auto* copy = new QPushButton("Copy code");
    copy->setEnabled(false);
    actions->addWidget(create);
    actions->addWidget(join);
    actions->addWidget(copy);
    layout->addLayout(actions);

    auto* status = new QLabel("Both devices must use the same relay address.");
    status->setTextFormat(Qt::PlainText);
    status->setWordWrap(true);
    layout->addWidget(status);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    layout->addWidget(buttons);

    bool pending = false;
    const auto updateButtons = [&] {
        const bool hasAddress = !relay->text().trimmed().isEmpty();
        create->setEnabled(!pending && hasAddress);
        join->setEnabled(!pending && hasAddress && !code->text().trimmed().isEmpty());
    };
    const auto setPending = [&](bool value) {
        pending = value;
        relay->setReadOnly(value);
        code->setReadOnly(value);
        copy->setEnabled(false);
        updateButtons();
    };
    const auto start = [&](const QString& invite) {
        setPending(true);
        status->setText("Connecting to relay…");
        const QString error = session.connectTcpInvite(
            QUrl(relay->text().trimmed(), QUrl::StrictMode), invite, format);
        if (!error.isEmpty()) {
            setPending(false);
            status->setText(error);
        }
    };
    QObject::connect(relay, &QLineEdit::textChanged, &dialog, updateButtons);
    QObject::connect(code, &QLineEdit::textChanged, &dialog, updateButtons);
    QObject::connect(create, &QPushButton::clicked, &dialog, [&] {
        code->clear();
        start({});
    });
    QObject::connect(join, &QPushButton::clicked, &dialog,
                     [&] { start(code->text().trimmed()); });
    QObject::connect(copy, &QPushButton::clicked, &dialog,
                     [&] { QApplication::clipboard()->setText(code->text()); });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(&session, &NetworkSession::tcpInviteCreated, &dialog,
                     [&](const QString& invite) {
                         code->setText(invite);
                         copy->setEnabled(true);
                         status->setText("Share this code with one peer. It expires in five minutes.");
                     });
    QObject::connect(&session, &NetworkSession::tcpInviteFailed, &dialog,
                     [&](const QString& reason) {
                         setPending(false);
                         status->setText(reason);
                     });
    QObject::connect(&session, &NetworkSession::tcpInvitePaired, &dialog, &QDialog::accept);
    updateButtons();
    relay->setFocus();
    const bool paired = dialog.exec() == QDialog::Accepted;
    if (!paired && pending)
        session.disconnectClient(NetworkSession::Protocol::Tcp);
    return paired;
}
