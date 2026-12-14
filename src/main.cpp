#include "MainWindow.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QIcon>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QLockFile>
#include <QLocalServer>
#include <QLocalSocket>
#include <QPainter>
#include <QPalette>
#include <QPixmap>
#include <QStandardPaths>
#include <QTimer>
#include <QThread>
#include <QUrl>
#include <QVariant>

#include <memory>

namespace {

QString serverName()
{
    const QByteArray identity = QCryptographicHash::hash(
        QDir::homePath().toUtf8(), QCryptographicHash::Sha256).toHex().left(16);
    return QStringLiteral("npdf-") + QString::fromLatin1(identity);
}

QString lockFilePath()
{
    QString runtime =
        QStandardPaths::writableLocation(QStandardPaths::RuntimeLocation);
    if (runtime.isEmpty()) {
        runtime = QDir::tempPath();
    }
    return QDir(runtime).filePath(serverName() + QStringLiteral(".lock"));
}

QByteArray commandPayload(const QStringList &paths)
{
    QJsonArray values;
    for (const QString &path : paths) {
        values.append(path);
    }
    QJsonObject command;
    command.insert(QStringLiteral("paths"), values);
    command.insert(QStringLiteral("activate"), true);
    return QJsonDocument(command).toJson(QJsonDocument::Compact) + '\n';
}

bool forwardToRunningInstance(const QString &name, const QStringList &paths,
                              int timeout = 250)
{
    QLocalSocket socket;
    socket.connectToServer(name, QIODevice::WriteOnly);
    if (!socket.waitForConnected(timeout)) {
        return false;
    }
    if (socket.write(commandPayload(paths)) < 0) {
        return false;
    }
    while (socket.bytesToWrite() > 0) {
        if (!socket.waitForBytesWritten(timeout)) {
            return false;
        }
    }
    socket.disconnectFromServer();
    return true;
}

std::unique_ptr<QLocalServer> startServer(const QString &name)
{
    auto server = std::make_unique<QLocalServer>();
    server->setSocketOptions(QLocalServer::UserAccessOption);
    // The caller owns the process lock, so any remaining endpoint is stale.
    QLocalServer::removeServer(name);
    if (!server->listen(name)) {
        qWarning("npdf could not create its local single-instance socket");
    }
    return server;
}

void attachServer(QLocalServer *server, npdf::MainWindow *window)
{
    if (server == nullptr || !server->isListening()) {
        return;
    }
    QObject::connect(server, &QLocalServer::newConnection, server,
                     [server, window] {
        while (server->hasPendingConnections()) {
            QLocalSocket *socket = server->nextPendingConnection();
            socket->setProperty("npdfBuffer", QByteArray());
            const auto consume = [socket, window] {
                constexpr qsizetype kMaximumCommandSize = 1024 * 1024;
                QByteArray buffer =
                    socket->property("npdfBuffer").toByteArray();
                buffer += socket->readAll();
                if (buffer.size() > kMaximumCommandSize) {
                    socket->abort();
                    return;
                }
                qsizetype newline = -1;
                while ((newline = buffer.indexOf('\n')) >= 0) {
                    const QByteArray line = buffer.first(newline);
                    buffer.remove(0, newline + 1);
                    const QJsonDocument payload = QJsonDocument::fromJson(line);
                    if (!payload.isObject()) {
                        continue;
                    }
                    QStringList paths;
                    const QJsonArray values = payload.object()
                                                  .value(QStringLiteral("paths"))
                                                  .toArray();
                    for (const QJsonValue &value : values) {
                        paths.append(value.toString());
                    }
                    if (!paths.isEmpty()) {
                        window->openFiles(paths);
                    }
                    window->activateFromExternalRequest();
                }
                socket->setProperty("npdfBuffer", buffer);
            };
            QObject::connect(socket, &QLocalSocket::readyRead, socket, consume);
            QObject::connect(socket, &QLocalSocket::disconnected, socket,
                             &QObject::deleteLater);
            consume();
        }
    });
}

QStringList normalizeArguments(const QStringList &arguments)
{
    QStringList result;
    for (const QString &argument : arguments) {
        const QUrl url(argument);
        const QString path = url.isLocalFile() ? url.toLocalFile() : argument;
        result.append(QFileInfo(path).absoluteFilePath());
    }
    return result;
}

QPalette readerPalette()
{
    const QColor canvas(QStringLiteral("#161616"));
    const QColor surface(QStringLiteral("#262626"));
    const QColor text(QStringLiteral("#f2f4f8"));
    const QColor muted(QStringLiteral("#a8a8a8"));
    const QColor cyan(QStringLiteral("#3ddbd9"));
    QPalette palette(surface);
    palette.setColor(QPalette::Window, canvas);
    palette.setColor(QPalette::Base, canvas);
    palette.setColor(QPalette::AlternateBase, surface);
    palette.setColor(QPalette::ToolTipBase, surface);
    palette.setColor(QPalette::ToolTipText, text);
    palette.setColor(QPalette::WindowText, text);
    palette.setColor(QPalette::Text, text);
    palette.setColor(QPalette::ButtonText, text);
    palette.setColor(QPalette::PlaceholderText, muted);
    palette.setColor(QPalette::Highlight, cyan);
    palette.setColor(QPalette::HighlightedText, canvas);
    palette.setColor(QPalette::Link, cyan);
    palette.setColor(QPalette::LinkVisited, QColor(QStringLiteral("#be95ff")));
    for (const auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText}) {
        palette.setColor(QPalette::Disabled, role, muted);
    }
    return palette;
}

QIcon applicationIcon()
{
    QPixmap pixmap(64, 64);
    pixmap.fill(Qt::transparent);
    QPainter painter(&pixmap);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(QStringLiteral("#262626")));
    painter.drawRoundedRect(QRectF(3.0, 3.0, 58.0, 58.0), 13.0, 13.0);
    painter.setBrush(QColor(QStringLiteral("#dde1e6")));
    painter.drawRoundedRect(QRectF(17.0, 12.0, 31.0, 40.0), 3.0, 3.0);
    painter.setBrush(QColor(QStringLiteral("#ff7eb6")));
    painter.drawRect(QRectF(17.0, 12.0, 7.0, 40.0));
    painter.end();
    return QIcon(pixmap);
}

} // namespace

int main(int argc, char *argv[])
{
    QApplication application(argc, argv);
    QApplication::setApplicationName(QStringLiteral("npdf"));
    QApplication::setApplicationDisplayName(QStringLiteral("npdf"));
    QApplication::setApplicationVersion(QString::fromLatin1(NPDF_VERSION));
    QApplication::setOrganizationName(QStringLiteral("npdf"));
    QApplication::setDesktopFileName(QStringLiteral("io.github.npdf.Reader"));
    QApplication::setWindowIcon(applicationIcon());
    QApplication::setStyle(QStringLiteral("Fusion"));
    QApplication::setPalette(readerPalette());

    QCommandLineParser parser;
    parser.setApplicationDescription(
        QStringLiteral("A lightweight PDF and EPUB reader."));
    parser.addHelpOption();
    parser.addVersionOption();
    parser.addPositionalArgument(
        QStringLiteral("documents"),
        QStringLiteral("PDF or EPUB files to open."),
        QStringLiteral("[documents...]"));
    parser.process(application);

    const QStringList paths = normalizeArguments(parser.positionalArguments());
    const QString instanceName = serverName();
    if (forwardToRunningInstance(instanceName, paths)) {
        return 0;
    }

    QLockFile instanceLock(lockFilePath());
    instanceLock.setStaleLockTime(5000);
    bool ownsInstance = instanceLock.tryLock();
    if (!ownsInstance) {
        QElapsedTimer retryWindow;
        retryWindow.start();
        while (retryWindow.elapsed() < 5000) {
            if (forwardToRunningInstance(instanceName, paths, 250)) {
                return 0;
            }
            if (instanceLock.tryLock()) {
                ownsInstance = true;
                break;
            }
            QThread::msleep(50);
        }
    }
    if (!ownsInstance) {
        qWarning("Another npdf process owns the instance lock but is not responding");
        return 1;
    }

    std::unique_ptr<QLocalServer> server = startServer(instanceName);
    if (!server->isListening()) {
        return 1;
    }

    npdf::MainWindow window;
    attachServer(server.get(), &window);
    window.show();
    QTimer::singleShot(0, &window,
                       [&window, paths] { window.initialize(paths); });
    return application.exec();
}
