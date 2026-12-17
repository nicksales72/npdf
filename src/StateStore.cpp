#include "StateStore.h"
#include "ZoomLimits.h"

#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QStandardPaths>

#include <algorithm>

namespace npdf {
namespace {

constexpr int kStateVersion = 1;
constexpr int kMaximumLibraryEntries = 80;

QJsonObject readObject(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    return document.isObject() ? document.object() : QJsonObject();
}

bool writeObject(const QString &path, const QJsonObject &object, QString *error)
{
    const QFileInfo info(path);
    if (!QDir().mkpath(info.absolutePath())) {
        if (error != nullptr) {
            *error = QStringLiteral("Could not create %1").arg(info.absolutePath());
        }
        return false;
    }

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly)) {
        if (error != nullptr) {
            *error = file.errorString();
        }
        return false;
    }
    file.write(QJsonDocument(object).toJson(QJsonDocument::Compact));
    if (!file.commit()) {
        if (error != nullptr) {
            *error = file.errorString();
        }
        return false;
    }
    return true;
}

QString legacyFile(QStandardPaths::StandardLocation location,
                   const QString &name)
{
    return QDir(QStandardPaths::writableLocation(location))
        .filePath(QStringLiteral("Lithe/lithe/") + name);
}

QString readableFile(const QString &path, const QString &legacyPath)
{
    return !QFileInfo::exists(path) && QFileInfo::exists(legacyPath)
        ? legacyPath
        : path;
}

} // namespace

QString StateStore::configFile(const QString &name)
{
    return QDir(QStandardPaths::writableLocation(
                    QStandardPaths::AppConfigLocation))
        .filePath(name);
}

QString StateStore::dataFile(const QString &name)
{
    return QDir(QStandardPaths::writableLocation(
                    QStandardPaths::AppDataLocation))
        .filePath(name);
}

SessionState StateStore::loadSession() const
{
    SessionState result;
    const QString name = QStringLiteral("session.json");
    const QString primaryPath = configFile(name);
    const QString source = readableFile(
        primaryPath, legacyFile(QStandardPaths::GenericConfigLocation, name));
    const QJsonObject root = readObject(source);
    if (root.value(QStringLiteral("version")).toInt() != kStateVersion) {
        return result;
    }

    result.windowGeometry = QByteArray::fromBase64(
        root.value(QStringLiteral("windowGeometry")).toString().toLatin1());
    result.windowState = QByteArray::fromBase64(
        root.value(QStringLiteral("windowState")).toString().toLatin1());
    result.activeTab = root.value(QStringLiteral("activeTab")).toInt();
    result.sidebarVisible =
        root.value(QStringLiteral("sidebarVisible")).toBool(true);
    result.scrollFactor = std::clamp(
        root.value(QStringLiteral("scrollFactor")).toDouble(3.0), 1.0, 6.0);

    const QJsonArray tabs = root.value(QStringLiteral("tabs")).toArray();
    result.tabs.reserve(tabs.size());
    for (const QJsonValue &value : tabs) {
        const QJsonObject object = value.toObject();
        const QString path = object.value(QStringLiteral("path")).toString();
        if (path.isEmpty()) {
            continue;
        }
        SavedTab tab;
        tab.path = path;
        tab.page = std::max(0, object.value(QStringLiteral("page")).toInt());
        tab.offset = object.value(QStringLiteral("offset")).toDouble();
        tab.horizontal = std::clamp(
            object.value(QStringLiteral("horizontal")).toDouble(), 0.0, 1.0);
        tab.zoom = std::clamp(
            object.value(QStringLiteral("zoom")).toDouble(1.0),
            kMinimumZoom, kMaximumZoom);
        tab.fitWidth = object.value(QStringLiteral("fitWidth")).toBool(true);
        result.tabs.append(std::move(tab));
    }
    if (source != primaryPath) {
        (void)saveSession(result);
    }
    return result;
}

bool StateStore::saveSession(const SessionState &session, QString *error) const
{
    QJsonArray tabs;
    for (const SavedTab &tab : session.tabs) {
        QJsonObject object;
        object.insert(QStringLiteral("path"), tab.path);
        object.insert(QStringLiteral("page"), tab.page);
        object.insert(QStringLiteral("offset"), tab.offset);
        object.insert(QStringLiteral("horizontal"), tab.horizontal);
        object.insert(QStringLiteral("zoom"), tab.zoom);
        object.insert(QStringLiteral("fitWidth"), tab.fitWidth);
        tabs.append(object);
    }

    QJsonObject root;
    root.insert(QStringLiteral("version"), kStateVersion);
    root.insert(QStringLiteral("windowGeometry"),
                QString::fromLatin1(session.windowGeometry.toBase64()));
    root.insert(QStringLiteral("windowState"),
                QString::fromLatin1(session.windowState.toBase64()));
    root.insert(QStringLiteral("activeTab"), session.activeTab);
    root.insert(QStringLiteral("sidebarVisible"), session.sidebarVisible);
    root.insert(QStringLiteral("scrollFactor"), session.scrollFactor);
    root.insert(QStringLiteral("tabs"), tabs);
    return writeObject(configFile(QStringLiteral("session.json")), root, error);
}

QVector<LibraryEntry> StateStore::loadLibrary() const
{
    QVector<LibraryEntry> result;
    const QString name = QStringLiteral("library.json");
    const QString primaryPath = dataFile(name);
    const QString source = readableFile(
        primaryPath, legacyFile(QStandardPaths::GenericDataLocation, name));
    const QJsonObject root = readObject(source);
    if (root.value(QStringLiteral("version")).toInt() != kStateVersion) {
        return result;
    }
    const QJsonArray entries = root.value(QStringLiteral("entries")).toArray();
    result.reserve(entries.size());
    for (const QJsonValue &value : entries) {
        const QJsonObject object = value.toObject();
        LibraryEntry entry;
        entry.path = object.value(QStringLiteral("path")).toString();
        entry.title = object.value(QStringLiteral("title")).toString();
        entry.lastOpened = static_cast<qint64>(
            object.value(QStringLiteral("lastOpened")).toDouble());
        if (!entry.path.isEmpty()) {
            result.append(std::move(entry));
        }
    }
    std::sort(result.begin(), result.end(),
              [](const LibraryEntry &left, const LibraryEntry &right) {
                  return left.lastOpened > right.lastOpened;
              });
    if (result.size() > kMaximumLibraryEntries) {
        result.resize(kMaximumLibraryEntries);
    }
    if (source != primaryPath) {
        (void)saveLibrary(result);
    }
    return result;
}

bool StateStore::saveLibrary(const QVector<LibraryEntry> &entries,
                             QString *error) const
{
    QJsonArray values;
    const int count = std::min(static_cast<int>(entries.size()),
                               kMaximumLibraryEntries);
    for (int index = 0; index < count; ++index) {
        const LibraryEntry &entry = entries.at(index);
        QJsonObject object;
        object.insert(QStringLiteral("path"), entry.path);
        object.insert(QStringLiteral("title"), entry.title);
        object.insert(QStringLiteral("lastOpened"),
                      static_cast<double>(entry.lastOpened));
        values.append(object);
    }
    QJsonObject root;
    root.insert(QStringLiteral("version"), kStateVersion);
    root.insert(QStringLiteral("entries"), values);
    return writeObject(dataFile(QStringLiteral("library.json")), root, error);
}

QString StateStore::coverPath(const QString &documentPath) const
{
    const QFileInfo file(documentPath);
    QByteArray identity = file.absoluteFilePath().toUtf8();
    identity += '\0';
    identity += QByteArray::number(file.size());
    identity += '\0';
    identity += QByteArray::number(file.lastModified().toMSecsSinceEpoch());
    const QByteArray hash = QCryptographicHash::hash(
        identity, QCryptographicHash::Sha256).toHex().left(24);
    const QString fileName = QString::fromLatin1(hash) + QStringLiteral(".png");
    const QString directory = QDir(
        QStandardPaths::writableLocation(QStandardPaths::CacheLocation))
                                  .filePath(QStringLiteral("covers"));
    const QString path = QDir(directory).filePath(fileName);
    return readableFile(
        path,
        QDir(legacyFile(QStandardPaths::GenericCacheLocation,
                        QStringLiteral("covers")))
            .filePath(fileName));
}

} // namespace npdf
