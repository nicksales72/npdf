#pragma once

#include "StateStore.h"

#include <QWidget>

#include <functional>

class QLabel;
class QLineEdit;
class QListWidget;
class QListWidgetItem;

namespace npdf {

class LibraryPage final : public QWidget {
public:
    explicit LibraryPage(QWidget *parent = nullptr);

    void setEntries(const QVector<LibraryEntry> &entries,
                    const StateStore &store);

    std::function<void()> openRequested;
    std::function<void(const QString &path)> documentRequested;
    std::function<void(const QString &path)> removeRequested;

private:
    void filter(const QString &text);
    void showContextMenu(const QPoint &position);
    static QPixmap placeholderCover(const QString &title, bool missing);

    QLineEdit *filterEdit_ = nullptr;
    QListWidget *grid_ = nullptr;
    QLabel *emptyLabel_ = nullptr;
};

} // namespace npdf
