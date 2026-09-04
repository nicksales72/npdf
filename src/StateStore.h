#pragma once

#include <QByteArray>
#include <QString>
#include <QVector>

namespace npdf {

struct SavedTab {
    QString path;
    int page = 0;
    qreal offset = 0.0;
    qreal horizontal = 0.0;
    qreal zoom = 1.0;
    bool fitWidth = true;
};

struct SessionState {
    QByteArray windowGeometry;
    QByteArray windowState;
    QVector<SavedTab> tabs;
    int activeTab = 0;
    bool sidebarVisible = true;
    qreal scrollFactor = 3.0;
};

struct LibraryEntry {
    QString path;
    QString title;
    qint64 lastOpened = 0;
};

class StateStore final {
public:
    [[nodiscard]] SessionState loadSession() const;
    [[nodiscard]] QVector<LibraryEntry> loadLibrary() const;

    bool saveSession(const SessionState &session, QString *error = nullptr) const;
    bool saveLibrary(const QVector<LibraryEntry> &entries,
                     QString *error = nullptr) const;

    [[nodiscard]] QString coverPath(const QString &documentPath) const;

private:
    [[nodiscard]] static QString configFile(const QString &name);
    [[nodiscard]] static QString dataFile(const QString &name);
};

} // namespace npdf
