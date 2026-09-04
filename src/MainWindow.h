#pragma once

#include "StateStore.h"

#include <QMainWindow>
#include <QRectF>
#include <QStringList>
#include <QThreadPool>
#include <QVector>

#include <memory>

class QCloseEvent;
class QComboBox;
class QDockWidget;
class QDragEnterEvent;
class QDropEvent;
class QFrame;
class QLabel;
class QLineEdit;
class QListWidget;
class QPushButton;
class QStackedWidget;
class QTabWidget;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;
class QWidget;

namespace npdf {

class DocumentView;
class LibraryPage;
struct LinkInfo;
struct OutlineEntry;
struct CoverControl;

class MainWindow final : public QMainWindow {
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void initialize(const QStringList &initialPaths);
    void openFiles(const QStringList &paths);
    void activateFromExternalRequest();

protected:
    void closeEvent(QCloseEvent *event) override;
    void dragEnterEvent(QDragEnterEvent *event) override;
    void dropEvent(QDropEvent *event) override;

private:
    void buildInterface();
    void buildSidebar();
    void installShortcuts();
    void applyStyle();
    void chooseFiles();
    bool openFilesNow(const QStringList &paths);
    bool openOne(const QString &path, const SavedTab *saved, bool restoring);
    void closeTab(int index);
    void currentTabChanged(int index);
    [[nodiscard]] DocumentView *activeView() const;
    [[nodiscard]] int indexOfPath(const QString &path) const;
    void showLibrary();
    void showDocuments();
    void setDocumentControlsEnabled(bool enabled);
    void updateDocumentControls();
    void updateOutline();
    void appendOutlineItems(QTreeWidgetItem *parent,
                            const QVector<OutlineEntry> &entries);
    void updateLinks();
    void activateOutlineItem(QTreeWidgetItem *item);
    void activateLink(const LinkInfo &link);
    void openExternalUri(const QString &uri);
    void showSearch();
    void hideSearch();
    void runSearch();
    void updateSearchStatus(int current, int total, bool searching,
                            bool truncated, const QString &error);
    void touchLibrary(const QString &path, const QString &title);
    void removeFromLibrary(const QString &path);
    void refreshLibrary();
    void queueCover(const QString &path, const QString &password,
                    const QRectF &firstPageBounds);
    void scheduleSave();
    void persistState();

    StateStore store_;
    SessionState startupSession_;
    QVector<LibraryEntry> library_;
    std::shared_ptr<CoverControl> coverControl_;
    QThreadPool coverPool_;
    bool initialized_ = false;
    bool restoring_ = false;
    bool sidebarWanted_ = true;
    qreal scrollFactor_ = 3.0;
    bool pendingActivation_ = false;
    QStringList pendingPaths_;

    QStackedWidget *stack_ = nullptr;
    LibraryPage *libraryPage_ = nullptr;
    QTabWidget *tabs_ = nullptr;
    QDockWidget *sidebar_ = nullptr;
    QTreeWidget *outlineTree_ = nullptr;
    QListWidget *linksList_ = nullptr;
    QLabel *sidebarTitle_ = nullptr;

    QPushButton *libraryButton_ = nullptr;
    QLineEdit *pageEdit_ = nullptr;
    QLabel *pageTotal_ = nullptr;
    QLabel *zoomLabel_ = nullptr;
    QComboBox *scrollFactorBox_ = nullptr;
    QPushButton *sidebarButton_ = nullptr;
    QVector<QWidget *> documentControls_;

    QFrame *searchBar_ = nullptr;
    QLineEdit *searchEdit_ = nullptr;
    QLabel *searchResult_ = nullptr;
    QTimer *searchDelay_ = nullptr;
    QTimer *saveDelay_ = nullptr;
};

} // namespace npdf
