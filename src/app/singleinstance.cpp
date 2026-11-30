#include "singleinstance.h"

#include <QCryptographicHash>
#include <QDir>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLocalServer>
#include <QLocalSocket>
#include <QStandardPaths>
#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace {
constexpr int maxMessageBytes = 1024 * 1024;
constexpr int maxFiles = 64;
}

SingleInstance::SingleInstance(QString name, QObject* parent) : QObject(parent), name_(std::move(name)) {}
SingleInstance::~SingleInstance() = default;

QString SingleInstance::defaultName() {
    auto scope = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    if (const auto workspace = qEnvironmentVariable("LANGLERN_WORKSPACE_DIR"); !workspace.isEmpty())
        scope = QDir(workspace).absolutePath();
    const auto digest = QCryptographicHash::hash(scope.toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    return QStringLiteral("LinguaPDF-%1").arg(QString::fromLatin1(digest));
}

QByteArray SingleInstance::encode(const QStringList& files) {
    return QJsonDocument(QJsonObject{{QStringLiteral("open"), QJsonArray::fromStringList(files)}})
        .toJson(QJsonDocument::Compact) + '\n';
}

QStringList SingleInstance::decode(const QByteArray& message) {
    if (message.size() > maxMessageBytes) return {};
    QJsonParseError error{};
    const auto document = QJsonDocument::fromJson(message.trimmed(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) return {};
    const auto list = document.object().value(QStringLiteral("open"));
    if (!list.isArray()) return {};
    QStringList files;
    for (const auto& item : list.toArray()) {
        if (!item.isString()) return {};
        const auto path = item.toString();
        if (path.isEmpty() || !QDir::isAbsolutePath(path)) return {};
        files.append(path);
        if (files.size() > maxFiles) return {};
    }
    return files;
}

bool SingleInstance::forward(const QString& name, const QStringList& files, int timeoutMs) {
    if (files.isEmpty()) return false;
    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(timeoutMs)) return false;
#ifdef Q_OS_WIN
    // Lets the receiving instance bring its window to the front (Windows only allows that to the
    // process that has the user's input, which is this one).
    AllowSetForegroundWindow(ASFW_ANY);
#endif
    socket.write(encode(files));
    if (!socket.waitForBytesWritten(timeoutMs)) return false;
    // The receiver answers once it has queued the files; no answer = open them here instead.
    while (!socket.canReadLine())
        if (!socket.waitForReadyRead(timeoutMs)) return false;
    return socket.readLine().trimmed() == "ok";
}

bool SingleInstance::listening() const { return server_ && server_->isListening(); }

bool SingleInstance::listen() {
    if (listening()) return true;
    if (!server_) {
        server_ = new QLocalServer(this);
        server_->setSocketOptions(QLocalServer::UserAccessOption);
        connect(server_, &QLocalServer::newConnection, this, [this] {
            while (auto* socket = server_->nextPendingConnection()) {
                connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QLocalSocket::readyRead, socket, [this, socket] {
                    if (socket->bytesAvailable() > maxMessageBytes) { socket->abort(); return; }
                    if (!socket->canReadLine()) return;
                    const auto files = decode(socket->readLine());
                    socket->write(files.isEmpty() ? "error\n" : "ok\n");
                    socket->flush();
                    socket->disconnectFromServer();
                    if (!files.isEmpty()) emit filesReceived(files);
                });
            }
        });
    }
    // Another live instance receives files already. (Windows lets a second process listen on the
    // same pipe name, so ask first rather than rely on listen() failing.)
    {
        QLocalSocket probe;
        probe.connectToServer(name_);
        if (probe.waitForConnected(100)) { probe.abort(); return false; }
    }
    if (server_->listen(name_)) return true;
    if (server_->serverError() != QAbstractSocket::AddressInUseError) return false;
    // Nobody answered, so the socket file is a crashed instance's leftover (Unix).
    QLocalServer::removeServer(name_);
    return server_->listen(name_);
}
