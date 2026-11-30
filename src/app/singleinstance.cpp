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

QByteArray SingleInstance::encode(const Request& request) {
    QJsonObject message{{QStringLiteral("open"), QJsonArray::fromStringList(request.files)}};
    if (request.newWindow) message.insert(QStringLiteral("window"), true);
    return QJsonDocument(message).toJson(QJsonDocument::Compact) + '\n';
}

SingleInstance::Request SingleInstance::decode(const QByteArray& message) {
    if (message.size() > maxMessageBytes) return {};
    QJsonParseError error{};
    const auto document = QJsonDocument::fromJson(message.trimmed(), &error);
    if (error.error != QJsonParseError::NoError || !document.isObject()) return {};
    const auto object = document.object();
    const auto list = object.value(QStringLiteral("open"));
    const auto window = object.value(QStringLiteral("window"));
    if (!list.isArray() || !(window.isUndefined() || window.isBool())) return {};
    Request request;
    request.newWindow = window.toBool(false);
    for (const auto& item : list.toArray()) {
        if (!item.isString()) return {};
        const auto path = item.toString();
        if (path.isEmpty() || !QDir::isAbsolutePath(path)) return {};
        request.files.append(path);
        if (request.files.size() > maxFiles) return {};
    }
    return request;
}

bool SingleInstance::forward(const QString& name, const Request& request, int timeoutMs) {
    if (request.isEmpty()) return false;
    QLocalSocket socket;
    socket.connectToServer(name);
    if (!socket.waitForConnected(timeoutMs)) return false;
#ifdef Q_OS_WIN
    // Lets the receiving instance bring its window to the front (Windows only allows that to the
    // process that has the user's input, which is this one).
    AllowSetForegroundWindow(ASFW_ANY);
#endif
    socket.write(encode(request));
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
                    const auto request = decode(socket->readLine());
                    socket->write(request.isEmpty() ? "error\n" : "ok\n");
                    socket->flush();
                    socket->disconnectFromServer();
                    if (request.newWindow) emit newWindowRequested();
                    if (!request.files.isEmpty()) emit filesReceived(request.files);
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
