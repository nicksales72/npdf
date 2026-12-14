#include "MainWindow.h"

#include "DocumentView.h"
#include "LibraryPage.h"
#include "MuDocument.h"

#include <QAction>
#include <QApplication>
#include <QCloseEvent>
#include <QComboBox>
#include <QDateTime>
#include <QDebug>
#include <QDesktopServices>
#include <QDir>
#include <QDockWidget>
#include <QDragEnterEvent>
#include <QDropEvent>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFrame>
#include <QHBoxLayout>
#include <QImage>
#include <QInputDialog>
#include <QIntValidator>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QMimeData>
#include <QMutexLocker>
#include <QPainter>
#include <QPointer>
#include <QPushButton>
#include <QSaveFile>
#include <QSignalBlocker>
#include <QShortcut>
#include <QStackedWidget>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <QUrl>
#include <QVBoxLayout>

#include <algorithm>
#include <memory>
#include <utility>

namespace npdf {

struct CoverControl {
    QMutex mutex;
    fz_cookie *cookie = nullptr;
    bool stopping = false;
};

namespace {

constexpr int kOutlinePageRole = Qt::UserRole;
constexpr int kOutlineUriRole = Qt::UserRole + 1;
constexpr int kOutlineXRole = Qt::UserRole + 2;
constexpr int kOutlineYRole = Qt::UserRole + 3;
constexpr int kLinkPageRole = Qt::UserRole;
constexpr int kLinkUriRole = Qt::UserRole + 1;
constexpr int kLinkExternalRole = Qt::UserRole + 2;
constexpr int kLinkXRole = Qt::UserRole + 3;
constexpr int kLinkYRole = Qt::UserRole + 4;

QString canonicalPath(const QString &path)
{
    const QFileInfo info(path);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}

QPushButton *makeTopButton(const QString &text, QWidget *parent)
{
    auto *button = new QPushButton(text, parent);
    button->setObjectName(QStringLiteral("topButton"));
    button->setCursor(Qt::PointingHandCursor);
    button->setFocusPolicy(Qt::NoFocus);
    return button;
}

} // namespace

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
    , startupSession_(store_.loadSession())
    , library_(store_.loadLibrary())
    , coverControl_(std::make_shared<CoverControl>())
{
    setObjectName(QStringLiteral("mainWindow"));
    setWindowTitle(QStringLiteral("npdf"));
    setAcceptDrops(true);
    coverPool_.setMaxThreadCount(1);
    coverPool_.setExpiryTimeout(15000);
    scrollFactor_ = startupSession_.scrollFactor;

    buildInterface();
    buildSidebar();
    showLibrary();
    installShortcuts();
    applyStyle();
    refreshLibrary();

    sidebarWanted_ = startupSession_.sidebarVisible;
    if (!startupSession_.windowGeometry.isEmpty()) {
        restoreGeometry(startupSession_.windowGeometry);
    } else {
        resize(1180, 780);
    }
    if (!startupSession_.windowState.isEmpty()) {
        restoreState(startupSession_.windowState);
    }
    sidebar_->hide();

    saveDelay_ = new QTimer(this);
    saveDelay_->setSingleShot(true);
    saveDelay_->setInterval(500);
    connect(saveDelay_, &QTimer::timeout, this,
            [this] { persistState(); });
}

MainWindow::~MainWindow()
{
    {
        QMutexLocker lock(&coverControl_->mutex);
        coverControl_->stopping = true;
        if (coverControl_->cookie != nullptr) {
            coverControl_->cookie->abort = 1;
        }
    }
    coverPool_.clear();
    coverPool_.waitForDone();
}

void MainWindow::buildInterface()
{
    auto *central = new QWidget(this);
    auto *root = new QVBoxLayout(central);
    root->setContentsMargins(0, 0, 0, 0);
    root->setSpacing(0);

    auto *topBar = new QFrame(central);
    topBar->setObjectName(QStringLiteral("topBar"));
    auto *topLayout = new QHBoxLayout(topBar);
    topLayout->setContentsMargins(18, 9, 16, 9);
    topLayout->setSpacing(7);

    auto *wordmark = new QLabel(QStringLiteral("NPDF"), topBar);
    wordmark->setObjectName(QStringLiteral("wordmark"));
    topLayout->addWidget(wordmark);
    topLayout->addSpacing(8);

    libraryButton_ = makeTopButton(QStringLiteral("LIBRARY"), topBar);
    libraryButton_->setCheckable(true);
    connect(libraryButton_, &QPushButton::clicked, this,
            [this] { showLibrary(); });
    topLayout->addWidget(libraryButton_);

    auto *openButton = makeTopButton(QStringLiteral("OPEN"), topBar);
    connect(openButton, &QPushButton::clicked, this,
            [this] { chooseFiles(); });
    topLayout->addWidget(openButton);
    topLayout->addStretch();

    auto *pageLabel = new QLabel(QStringLiteral("PAGE"), topBar);
    pageLabel->setObjectName(QStringLiteral("topMetaLabel"));
    topLayout->addWidget(pageLabel);
    documentControls_.append(pageLabel);
    pageEdit_ = new QLineEdit(topBar);
    pageEdit_->setObjectName(QStringLiteral("pageEdit"));
    pageEdit_->setValidator(new QIntValidator(1, 10000000, pageEdit_));
    pageEdit_->setAlignment(Qt::AlignCenter);
    pageEdit_->setFixedWidth(52);
    connect(pageEdit_, &QLineEdit::returnPressed, this, [this] {
        if (DocumentView *view = activeView()) {
            view->goToPage(pageEdit_->text().toInt() - 1);
            view->setFocus();
        }
    });
    topLayout->addWidget(pageEdit_);
    documentControls_.append(pageEdit_);
    pageTotal_ = new QLabel(QStringLiteral("/ 0"), topBar);
    pageTotal_->setObjectName(QStringLiteral("pageTotal"));
    topLayout->addWidget(pageTotal_);
    documentControls_.append(pageTotal_);
    topLayout->addSpacing(10);

    auto *zoomOut = makeTopButton(QStringLiteral("-"), topBar);
    zoomOut->setFixedWidth(34);
    connect(zoomOut, &QPushButton::clicked, this, [this] {
        if (DocumentView *view = activeView()) {
            view->zoomOut();
            updateDocumentControls();
        }
    });
    topLayout->addWidget(zoomOut);
    documentControls_.append(zoomOut);
    zoomLabel_ = new QLabel(QStringLiteral("100%"), topBar);
    zoomLabel_->setObjectName(QStringLiteral("zoomLabel"));
    zoomLabel_->setAlignment(Qt::AlignCenter);
    zoomLabel_->setFixedWidth(52);
    topLayout->addWidget(zoomLabel_);
    documentControls_.append(zoomLabel_);
    auto *zoomIn = makeTopButton(QStringLiteral("+"), topBar);
    zoomIn->setFixedWidth(34);
    connect(zoomIn, &QPushButton::clicked, this, [this] {
        if (DocumentView *view = activeView()) {
            view->zoomIn();
            updateDocumentControls();
        }
    });
    topLayout->addWidget(zoomIn);
    documentControls_.append(zoomIn);
    auto *fit = makeTopButton(QStringLiteral("FIT WIDTH"), topBar);
    connect(fit, &QPushButton::clicked, this, [this] {
        if (DocumentView *view = activeView()) {
            view->fitWidth();
            updateDocumentControls();
        }
    });
    topLayout->addWidget(fit);
    documentControls_.append(fit);

    auto *scrollLabel = new QLabel(QStringLiteral("SCROLL"), topBar);
    scrollLabel->setObjectName(QStringLiteral("topMetaLabel"));
    topLayout->addWidget(scrollLabel);
    scrollFactorBox_ = new QComboBox(topBar);
    scrollFactorBox_->setObjectName(QStringLiteral("scrollFactorBox"));
    scrollFactorBox_->setToolTip(QStringLiteral("Mouse wheel and touchpad scroll speed"));
    scrollFactorBox_->addItem(QStringLiteral("1X"), 1.0);
    scrollFactorBox_->addItem(QStringLiteral("2X"), 2.0);
    scrollFactorBox_->addItem(QStringLiteral("3X"), 3.0);
    scrollFactorBox_->addItem(QStringLiteral("4X"), 4.0);
    scrollFactorBox_->addItem(QStringLiteral("6X"), 6.0);
    scrollFactorBox_->setCurrentIndex(
        scrollFactorBox_->findData(scrollFactor_));
    scrollFactorBox_->setFixedWidth(58);
    connect(scrollFactorBox_, &QComboBox::currentIndexChanged, this,
            [this](int index) {
                scrollFactor_ = scrollFactorBox_->itemData(index).toDouble();
                for (int tab = 0; tab < tabs_->count(); ++tab) {
                    if (auto *view =
                            dynamic_cast<DocumentView *>(tabs_->widget(tab))) {
                        view->setScrollFactor(scrollFactor_);
                    }
                }
                scheduleSave();
            });
    topLayout->addWidget(scrollFactorBox_);

    sidebarButton_ = makeTopButton(QStringLiteral("CONTENTS"), topBar);
    sidebarButton_->setCheckable(true);
    connect(sidebarButton_, &QPushButton::clicked, this,
            [this](bool checked) {
                sidebarWanted_ = checked;
                sidebar_->setVisible(checked && activeView() != nullptr &&
                                     stack_->currentWidget() != libraryPage_);
                scheduleSave();
            });
    topLayout->addWidget(sidebarButton_);
    documentControls_.append(sidebarButton_);
    root->addWidget(topBar);

    searchBar_ = new QFrame(central);
    searchBar_->setObjectName(QStringLiteral("searchBar"));
    auto *searchLayout = new QHBoxLayout(searchBar_);
    searchLayout->setContentsMargins(18, 8, 18, 8);
    searchLayout->setSpacing(8);
    auto *searchLabel = new QLabel(QStringLiteral("FIND"), searchBar_);
    searchLabel->setObjectName(QStringLiteral("topMetaLabel"));
    searchLayout->addWidget(searchLabel);
    searchEdit_ = new QLineEdit(searchBar_);
    searchEdit_->setObjectName(QStringLiteral("searchEdit"));
    searchEdit_->setPlaceholderText(QStringLiteral("Search this document"));
    searchEdit_->setClearButtonEnabled(true);
    searchLayout->addWidget(searchEdit_, 1);
    searchResult_ = new QLabel(QStringLiteral("Type to search"), searchBar_);
    searchResult_->setObjectName(QStringLiteral("searchResult"));
    searchResult_->setMinimumWidth(90);
    searchResult_->setAlignment(Qt::AlignCenter);
    searchLayout->addWidget(searchResult_);
    auto *previous = makeTopButton(QStringLiteral("PREV"), searchBar_);
    connect(previous, &QPushButton::clicked, this, [this] {
        if (DocumentView *view = activeView()) {
            view->nextSearch(-1);
        }
    });
    searchLayout->addWidget(previous);
    auto *next = makeTopButton(QStringLiteral("NEXT"), searchBar_);
    connect(next, &QPushButton::clicked, this, [this] {
        if (DocumentView *view = activeView()) {
            view->nextSearch(1);
        }
    });
    searchLayout->addWidget(next);
    auto *closeSearch = makeTopButton(QStringLiteral("CLOSE"), searchBar_);
    connect(closeSearch, &QPushButton::clicked, this,
            [this] { hideSearch(); });
    searchLayout->addWidget(closeSearch);
    searchBar_->hide();
    root->addWidget(searchBar_);

    searchDelay_ = new QTimer(this);
    searchDelay_->setSingleShot(true);
    searchDelay_->setInterval(180);
    connect(searchDelay_, &QTimer::timeout, this, [this] { runSearch(); });
    connect(searchEdit_, &QLineEdit::textChanged, this,
            [this] { searchDelay_->start(); });
    connect(searchEdit_, &QLineEdit::returnPressed, this, [this] {
        if (searchDelay_->isActive()) {
            searchDelay_->stop();
            runSearch();
        } else if (DocumentView *view = activeView()) {
            view->nextSearch(1);
        }
    });

    stack_ = new QStackedWidget(central);
    libraryPage_ = new LibraryPage(stack_);
    libraryPage_->openRequested = [this] { chooseFiles(); };
    libraryPage_->documentRequested = [this](const QString &path) {
        openFiles({path});
    };
    libraryPage_->removeRequested = [this](const QString &path) {
        removeFromLibrary(path);
    };
    stack_->addWidget(libraryPage_);

    tabs_ = new QTabWidget(stack_);
    tabs_->setObjectName(QStringLiteral("documentTabs"));
    tabs_->setTabsClosable(true);
    tabs_->setMovable(true);
    tabs_->setDocumentMode(true);
    tabs_->tabBar()->setElideMode(Qt::ElideRight);
    tabs_->tabBar()->setUsesScrollButtons(true);
    connect(tabs_, &QTabWidget::tabCloseRequested, this,
            [this](int index) { closeTab(index); });
    connect(tabs_, &QTabWidget::currentChanged, this,
            [this](int index) { currentTabChanged(index); });
    stack_->addWidget(tabs_);
    root->addWidget(stack_, 1);
    setCentralWidget(central);
}

void MainWindow::buildSidebar()
{
    sidebar_ = new QDockWidget(QStringLiteral("Contents"), this);
    sidebar_->setObjectName(QStringLiteral("contentsDock"));
    sidebar_->setAllowedAreas(Qt::LeftDockWidgetArea | Qt::RightDockWidgetArea);
    sidebar_->setFeatures(QDockWidget::DockWidgetClosable |
                          QDockWidget::DockWidgetMovable);
    sidebar_->setMinimumWidth(230);

    auto *panel = new QWidget(sidebar_);
    auto *layout = new QVBoxLayout(panel);
    layout->setContentsMargins(12, 12, 12, 12);
    layout->setSpacing(10);
    sidebarTitle_ = new QLabel(QStringLiteral("DOCUMENT"), panel);
    sidebarTitle_->setObjectName(QStringLiteral("sidebarTitle"));
    sidebarTitle_->setWordWrap(true);
    layout->addWidget(sidebarTitle_);

    auto *sideTabs = new QTabWidget(panel);
    sideTabs->setObjectName(QStringLiteral("sideTabs"));
    outlineTree_ = new QTreeWidget(sideTabs);
    outlineTree_->setObjectName(QStringLiteral("outlineTree"));
    outlineTree_->setHeaderHidden(true);
    outlineTree_->setUniformRowHeights(true);
    outlineTree_->setIndentation(16);
    connect(outlineTree_, &QTreeWidget::itemActivated, this,
            [this](QTreeWidgetItem *item) { activateOutlineItem(item); });
    sideTabs->addTab(outlineTree_, QStringLiteral("OUTLINE"));

    linksList_ = new QListWidget(sideTabs);
    linksList_->setObjectName(QStringLiteral("linksList"));
    linksList_->setWordWrap(true);
    connect(linksList_, &QListWidget::itemActivated, this,
            [this](QListWidgetItem *item) {
                LinkInfo link;
                link.page = item->data(kLinkPageRole).toInt();
                link.uri = item->data(kLinkUriRole).toString();
                link.external = item->data(kLinkExternalRole).toBool();
                link.destinationX = item->data(kLinkXRole).toDouble();
                link.destinationY = item->data(kLinkYRole).toDouble();
                activateLink(link);
            });
    sideTabs->addTab(linksList_, QStringLiteral("PAGE LINKS"));
    layout->addWidget(sideTabs, 1);
    sidebar_->setWidget(panel);
    addDockWidget(Qt::LeftDockWidgetArea, sidebar_);
    resizeDocks({sidebar_}, {280}, Qt::Horizontal);

    connect(sidebar_, &QDockWidget::visibilityChanged, this,
            [this](bool visible) {
                if (stack_ != nullptr &&
                    stack_->currentWidget() != libraryPage_ && activeView()) {
                    sidebarWanted_ = visible;
                    sidebarButton_->setChecked(visible);
                    scheduleSave();
                }
            });
}

void MainWindow::installShortcuts()
{
    const auto add = [this](const QKeySequence &sequence,
                            std::function<void()> callback) {
        auto *action = new QAction(this);
        action->setShortcut(sequence);
        action->setShortcutContext(Qt::WindowShortcut);
        connect(action, &QAction::triggered, this,
                [callback = std::move(callback)] { callback(); });
        addAction(action);
    };

    add(QKeySequence::Open, [this] { chooseFiles(); });
    add(QKeySequence::Find, [this] { showSearch(); });
    add(QKeySequence::Close, [this] {
        if (stack_->currentWidget() == tabs_ && tabs_->currentIndex() >= 0) {
            closeTab(tabs_->currentIndex());
        }
    });
    add(QKeySequence::Quit, [] { QApplication::closeAllWindows(); });
    add(QKeySequence(Qt::CTRL | Qt::Key_Equal), [this] {
        if (DocumentView *view = stack_->currentWidget() == tabs_
                ? activeView()
                : nullptr) {
            view->zoomIn();
            updateDocumentControls();
        }
    });
    add(QKeySequence(Qt::CTRL | Qt::Key_Minus), [this] {
        if (DocumentView *view = stack_->currentWidget() == tabs_
                ? activeView()
                : nullptr) {
            view->zoomOut();
            updateDocumentControls();
        }
    });
    add(QKeySequence(Qt::CTRL | Qt::Key_0), [this] {
        if (DocumentView *view = stack_->currentWidget() == tabs_
                ? activeView()
                : nullptr) {
            view->actualSize();
            updateDocumentControls();
        }
    });
    add(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_0), [this] {
        if (DocumentView *view = stack_->currentWidget() == tabs_
                ? activeView()
                : nullptr) {
            view->fitWidth();
            updateDocumentControls();
        }
    });
    add(QKeySequence(Qt::Key_F9), [this] {
        if (stack_->currentWidget() == tabs_ && activeView() != nullptr) {
            sidebarButton_->click();
        }
    });
    add(QKeySequence(Qt::Key_Escape), [this] {
        if (searchBar_->isVisible()) {
            hideSearch();
        }
    });
    add(QKeySequence(Qt::SHIFT | Qt::Key_Return), [this] {
        if (searchBar_->isVisible()) {
            if (DocumentView *view = activeView()) {
                view->nextSearch(-1);
            }
        }
    });
    add(QKeySequence(Qt::CTRL | Qt::Key_Tab), [this] {
        if (stack_->currentWidget() == tabs_ && tabs_->count() > 1) {
            tabs_->setCurrentIndex((tabs_->currentIndex() + 1) % tabs_->count());
        }
    });
    add(QKeySequence(Qt::CTRL | Qt::SHIFT | Qt::Key_Tab), [this] {
        if (stack_->currentWidget() == tabs_ && tabs_->count() > 1) {
            tabs_->setCurrentIndex(
                (tabs_->currentIndex() - 1 + tabs_->count()) % tabs_->count());
        }
    });
}

void MainWindow::applyStyle()
{
    setStyleSheet(QStringLiteral(R"CSS(
        * {
            font-family: "Inter", "Noto Sans", sans-serif;
            font-size: 13px;
        }
        QMainWindow, QWidget#libraryPage { background: palette(window); color: palette(window-text); }
        QFrame#topBar { background: palette(button); border-bottom: 1px solid #393939; }
        QLabel#wordmark {
            color: #ff7eb6; font-size: 17px; font-weight: 800;
            letter-spacing: 3px; padding-right: 7px;
        }
        QPushButton#topButton {
            color: #dde1e6; background: transparent; border: 1px solid transparent;
            border-radius: 4px; padding: 6px 9px; font-size: 11px;
            font-weight: 700; letter-spacing: 0.7px;
        }
        QPushButton#topButton:hover { color: palette(text); background: #393939; }
        QPushButton#topButton:pressed, QPushButton#topButton:checked {
            color: palette(highlight); background: #393939; border-color: #525252;
        }
        QPushButton#topButton:focus { border-color: palette(highlight); }
        QPushButton#topButton:disabled { color: #808080; }
        QLabel#topMetaLabel { color: #a8a8a8; font-size: 10px; font-weight: 700; letter-spacing: 1px; }
        QLineEdit#pageEdit, QLineEdit#searchEdit {
            color: palette(text); background: palette(base); border: 1px solid #525252;
            border-radius: 4px; padding: 6px 8px;
        }
        QLineEdit#pageEdit:focus, QLineEdit#searchEdit:focus { border-color: palette(highlight); }
        QLabel#pageTotal, QLabel#zoomLabel, QLabel#searchResult { color: #dde1e6; }
        QComboBox#scrollFactorBox {
            color: palette(text); background: palette(base); border: 1px solid #525252;
            border-radius: 4px; padding: 5px 7px;
        }
        QComboBox#scrollFactorBox:hover, QComboBox#scrollFactorBox:focus { border-color: palette(highlight); }
        QComboBox#scrollFactorBox::drop-down { border: 0; width: 16px; }
        QComboBox#scrollFactorBox QAbstractItemView {
            color: palette(text); background: palette(button); border: 1px solid #525252;
        }
        QFrame#searchBar { background: palette(button); border-bottom: 1px solid #393939; }
        QTabWidget#documentTabs::pane { border: 0; background: palette(window); }
        QTabWidget#documentTabs QTabBar::tab {
            color: #a8a8a8; background: palette(button); border: 0;
            border-right: 1px solid #393939; padding: 9px 22px 9px 13px;
            min-width: 120px; max-width: 240px;
        }
        QTabWidget#documentTabs QTabBar::tab:selected {
            color: palette(text); background: #393939; border-top: 2px solid #ff7eb6;
        }
        QTabWidget#documentTabs QTabBar::tab:hover:!selected { background: #393939; }
        QTabBar::close-button { subcontrol-position: right; }
        QDockWidget { color: #dde1e6; background: palette(button); titlebar-close-icon: none; }
        QDockWidget::title {
            background: palette(button); padding: 10px 12px; border-bottom: 1px solid #393939;
            font-size: 11px; font-weight: 700; letter-spacing: 1px;
        }
        QDockWidget > QWidget { background: palette(button); }
        QLabel#sidebarTitle { color: palette(text); font-size: 14px; font-weight: 700; padding: 3px; }
        QTabWidget#sideTabs::pane { border: 0; }
        QTabWidget#sideTabs QTabBar::tab {
            color: #a8a8a8; background: transparent; padding: 8px 10px;
            border: 0; border-bottom: 2px solid transparent; font-size: 10px;
            font-weight: 700; letter-spacing: 0.7px;
        }
        QTabWidget#sideTabs QTabBar::tab:selected { color: palette(text); border-bottom-color: #ff7eb6; }
        QTreeWidget#outlineTree, QListWidget#linksList {
            color: #dde1e6; background: palette(button); border: 0; outline: 0;
        }
        QTreeWidget#outlineTree::item, QListWidget#linksList::item {
            padding: 7px 5px; border-radius: 3px;
        }
        QTreeWidget#outlineTree::item:hover, QListWidget#linksList::item:hover { background: #393939; }
        QTreeWidget#outlineTree::item:selected, QListWidget#linksList::item:selected { background: #393939; color: palette(highlight); }
        QScrollBar:vertical { background: transparent; width: 10px; margin: 1px; }
        QScrollBar::handle:vertical { background: #525252; border-radius: 4px; min-height: 35px; }
        QScrollBar::add-line:vertical, QScrollBar::sub-line:vertical { height: 0; }
        QScrollBar:horizontal { background: transparent; height: 10px; margin: 1px; }
        QScrollBar::handle:horizontal { background: #525252; border-radius: 4px; min-width: 35px; }
        QScrollBar::add-line:horizontal, QScrollBar::sub-line:horizontal { width: 0; }
        QLabel#eyebrow, QLabel#sectionLabel {
            color: #ff7eb6; font-size: 10px; font-weight: 800; letter-spacing: 2px;
        }
        QLabel#libraryTitle { color: palette(text); font-size: 31px; font-weight: 750; }
        QLabel#librarySubtitle { color: #a8a8a8; font-size: 14px; }
        QPushButton#primaryButton {
            color: palette(highlighted-text); background: palette(highlight); border: 1px solid transparent; border-radius: 4px;
            padding: 11px 17px; font-size: 11px; font-weight: 800; letter-spacing: 1px;
        }
        QPushButton#primaryButton:hover { background: #82cfff; }
        QPushButton#primaryButton:focus { border-color: palette(text); }
        QFrame#libraryRule { color: #393939; }
        QLineEdit#libraryFilter {
            color: palette(text); background: palette(button); border: 1px solid #525252;
            border-radius: 4px; padding: 7px 10px;
        }
        QLineEdit#libraryFilter:focus { border-color: palette(highlight); }
        QListWidget#libraryGrid { background: transparent; border: 0; outline: 0; }
        QListWidget#libraryGrid::item {
            padding: 6px; border: 1px solid transparent;
            border-radius: 5px;
        }
        QListWidget#libraryGrid::item:hover { background: palette(button); border-color: #525252; }
        QListWidget#libraryGrid::item:selected { color: palette(text); background: #393939; border-color: palette(highlight); }
        QLabel#emptyLibrary { color: #a8a8a8; font-size: 15px; }
        QToolTip { color: palette(tool-tip-text); background: palette(tool-tip-base); border: 1px solid #525252; padding: 5px; }
    )CSS"));
}

void MainWindow::initialize(const QStringList &initialPaths)
{
    if (initialized_) {
        openFiles(initialPaths);
        return;
    }
    QString savedActivePath;
    if (startupSession_.activeTab >= 0 &&
        startupSession_.activeTab < startupSession_.tabs.size()) {
        savedActivePath = canonicalPath(
            startupSession_.tabs.at(startupSession_.activeTab).path);
    }

    restoring_ = true;
    for (const SavedTab &tab : startupSession_.tabs) {
        openOne(tab.path, &tab, true);
    }
    restoring_ = false;

    const bool selectedInitial = !initialPaths.isEmpty() &&
        openFilesNow(initialPaths);
    if (!selectedInitial && tabs_->count() > 0) {
        const int savedIndex = indexOfPath(savedActivePath);
        tabs_->setCurrentIndex(savedIndex >= 0 ? savedIndex : 0);
        showDocuments();
    } else if (tabs_->count() == 0) {
        showLibrary();
    }
    sidebarWanted_ = startupSession_.sidebarVisible;
    sidebarButton_->setChecked(sidebarWanted_);
    if (stack_->currentWidget() == tabs_) {
        sidebar_->setVisible(sidebarWanted_);
    }
    initialized_ = true;
    if (!pendingPaths_.isEmpty()) {
        const QStringList pending = std::exchange(pendingPaths_, {});
        openFiles(pending);
    }
    if (std::exchange(pendingActivation_, false)) {
        activateFromExternalRequest();
    }
    updateDocumentControls();
    scheduleSave();
}

void MainWindow::chooseFiles()
{
    const QStringList paths = QFileDialog::getOpenFileNames(
        this, QStringLiteral("Open documents"), QString(),
        QStringLiteral("Documents (*.pdf *.epub);;PDF documents (*.pdf);;EPUB books (*.epub)"));
    if (!paths.isEmpty()) {
        openFiles(paths);
    }
}

void MainWindow::openFiles(const QStringList &paths)
{
    if (!initialized_) {
        pendingPaths_.append(paths);
        return;
    }
    (void)openFilesNow(paths);
}

bool MainWindow::openFilesNow(const QStringList &paths)
{
    int lastOpened = -1;
    for (const QString &path : paths) {
        const QString normalized = canonicalPath(path);
        const int existing = indexOfPath(normalized);
        if (existing >= 0) {
            if (const auto *view =
                    dynamic_cast<DocumentView *>(tabs_->widget(existing))) {
                touchLibrary(normalized, view->document()->title());
            }
            lastOpened = existing;
            continue;
        }
        if (openOne(normalized, nullptr, false)) {
            lastOpened = tabs_->count() - 1;
        }
    }
    if (lastOpened >= 0) {
        tabs_->setCurrentIndex(lastOpened);
        showDocuments();
        activateFromExternalRequest();
    }
    return lastOpened >= 0;
}

bool MainWindow::openOne(const QString &inputPath, const SavedTab *saved,
                         bool restoring)
{
    const QString path = canonicalPath(inputPath);
    const QFileInfo file(path);
    if (!file.exists() || !file.isFile() || !MuDocument::isSupportedPath(path)) {
        if (!restoring) {
            QMessageBox::warning(
                this, QStringLiteral("Could not open document"),
                !file.exists()
                    ? QStringLiteral("The file does not exist:\n%1").arg(path)
                    : QStringLiteral("npdf opens PDF and EPUB files:\n%1").arg(path));
        }
        return false;
    }

    QString password;
    std::unique_ptr<MuDocument> opened;
    for (;;) {
        OpenFailure failure = OpenFailure::None;
        QString error;
        opened = MuDocument::open(path, password, &failure, &error);
        if (opened != nullptr) {
            break;
        }
        if (failure == OpenFailure::PasswordRequired ||
            failure == OpenFailure::InvalidPassword) {
            bool accepted = false;
            password = QInputDialog::getText(
                this, QStringLiteral("Protected document"),
                failure == OpenFailure::InvalidPassword
                    ? QStringLiteral("Incorrect password. Try again:")
                    : QStringLiteral("Password for %1:").arg(file.fileName()),
                QLineEdit::Password, QString(), &accepted);
            if (!accepted) {
                return false;
            }
            continue;
        }
        if (!restoring) {
            QMessageBox::critical(
                this, QStringLiteral("Could not open document"),
                QStringLiteral("%1\n\n%2").arg(path, error));
        }
        return false;
    }

    auto document = std::shared_ptr<MuDocument>(std::move(opened));
    auto *view = new DocumentView(document, password, tabs_);
    view->setScrollFactor(scrollFactor_);
    view->pageChanged = [this, view](int, int) {
        if (activeView() == view) {
            updateDocumentControls();
            updateLinks();
        }
        scheduleSave();
    };
    view->stateChanged = [this, view] {
        if (activeView() == view) {
            updateDocumentControls();
        }
        scheduleSave();
    };
    view->searchChanged =
        [this, view](int current, int total, bool searching, bool truncated,
                     const QString &error) {
            if (activeView() == view) {
                updateSearchStatus(current, total, searching, truncated, error);
            }
        };
    view->linkActivated = [this](const LinkInfo &link) {
        activateLink(link);
    };

    const int index = tabs_->addTab(view, document->title());
    tabs_->setTabToolTip(index, path);
    if (saved != nullptr) {
        ViewPosition position;
        position.page = saved->page;
        position.offset = saved->offset;
        position.horizontal = saved->horizontal;
        position.zoom = saved->zoom;
        position.fitWidth = saved->fitWidth;
        view->setPosition(position);
    }
    if (!restoring) {
        touchLibrary(path, document->title());
    }
    queueCover(path, password, document->pageBounds(0));
    return true;
}

void MainWindow::closeTab(int index)
{
    QWidget *widget = tabs_->widget(index);
    if (widget == nullptr) {
        return;
    }
    tabs_->removeTab(index);
    widget->deleteLater();
    if (tabs_->count() == 0) {
        hideSearch();
        showLibrary();
    }
    scheduleSave();
}

DocumentView *MainWindow::activeView() const
{
    return dynamic_cast<DocumentView *>(tabs_->currentWidget());
}

int MainWindow::indexOfPath(const QString &path) const
{
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto *view = dynamic_cast<DocumentView *>(tabs_->widget(index));
        if (view != nullptr && canonicalPath(view->document()->path()) == path) {
            return index;
        }
    }
    return -1;
}

void MainWindow::currentTabChanged(int)
{
    for (int index = 0; index < tabs_->count(); ++index) {
        if (auto *view = dynamic_cast<DocumentView *>(tabs_->widget(index))) {
            view->setActive(view == activeView() &&
                            stack_->currentWidget() == tabs_);
        }
    }
    updateDocumentControls();
    updateOutline();
    updateLinks();
    if (DocumentView *view = activeView()) {
        setWindowTitle(QStringLiteral("%1 - npdf").arg(view->document()->title()));
        if (searchBar_->isVisible()) {
            for (int index = 0; index < tabs_->count(); ++index) {
                if (auto *other =
                        dynamic_cast<DocumentView *>(tabs_->widget(index));
                    other != nullptr && other != view) {
                    other->clearSearch();
                }
            }
            view->startSearch(searchEdit_->text());
        }
    } else {
        setWindowTitle(QStringLiteral("npdf"));
    }
    scheduleSave();
}

void MainWindow::showLibrary()
{
    if (searchBar_->isVisible()) {
        hideSearch();
    }
    if (DocumentView *view = activeView()) {
        view->setActive(false);
    }
    stack_->setCurrentWidget(libraryPage_);
    sidebar_->hide();
    setDocumentControlsEnabled(false);
    libraryButton_->setChecked(true);
    setWindowTitle(QStringLiteral("npdf"));
    refreshLibrary();
}

void MainWindow::showDocuments()
{
    if (tabs_->count() == 0) {
        showLibrary();
        return;
    }
    stack_->setCurrentWidget(tabs_);
    for (int index = 0; index < tabs_->count(); ++index) {
        if (auto *view = dynamic_cast<DocumentView *>(tabs_->widget(index))) {
            view->setActive(view == activeView());
        }
    }
    setDocumentControlsEnabled(true);
    libraryButton_->setChecked(false);
    sidebarButton_->setChecked(sidebarWanted_);
    sidebar_->setVisible(sidebarWanted_);
    updateDocumentControls();
    if (DocumentView *view = activeView()) {
        view->setFocus();
    }
}

void MainWindow::setDocumentControlsEnabled(bool enabled)
{
    for (QWidget *widget : std::as_const(documentControls_)) {
        widget->setEnabled(enabled);
    }
    if (!enabled) {
        searchBar_->hide();
    }
}

void MainWindow::updateDocumentControls()
{
    DocumentView *view = activeView();
    const bool enabled = view != nullptr && stack_->currentWidget() == tabs_;
    setDocumentControlsEnabled(enabled);
    if (!enabled) {
        pageEdit_->clear();
        pageTotal_->setText(QStringLiteral("/ 0"));
        zoomLabel_->setText(QStringLiteral("--"));
        return;
    }
    if (!pageEdit_->hasFocus()) {
        pageEdit_->setText(QString::number(view->currentPage() + 1));
    }
    pageTotal_->setText(QStringLiteral("/ %1").arg(view->pageCount()));
    zoomLabel_->setText(QStringLiteral("%1%").arg(view->zoomPercent()));
    sidebarButton_->setChecked(sidebar_->isVisible());
}

void MainWindow::updateOutline()
{
    outlineTree_->clear();
    DocumentView *view = activeView();
    if (view == nullptr) {
        sidebarTitle_->setText(QStringLiteral("DOCUMENT"));
        return;
    }
    sidebarTitle_->setText(view->document()->title());
    const QVector<OutlineEntry> &outline = view->document()->outline();
    if (outline.isEmpty()) {
        auto *item = new QTreeWidgetItem(outlineTree_);
        item->setText(0, QStringLiteral("No document outline"));
        item->setDisabled(true);
        return;
    }
    appendOutlineItems(nullptr, outline);
}

void MainWindow::appendOutlineItems(
    QTreeWidgetItem *parent, const QVector<OutlineEntry> &entries)
{
    for (const OutlineEntry &entry : entries) {
        auto *item = parent != nullptr
            ? new QTreeWidgetItem(parent)
            : new QTreeWidgetItem(outlineTree_);
        item->setText(0, entry.title);
        item->setData(0, kOutlinePageRole, entry.page);
        item->setData(0, kOutlineUriRole, entry.uri);
        item->setData(0, kOutlineXRole, entry.destinationX);
        item->setData(0, kOutlineYRole, entry.destinationY);
        item->setToolTip(0, entry.page >= 0
            ? QStringLiteral("Page %1").arg(entry.page + 1)
            : entry.uri);
        if (entry.page < 0 && entry.uri.isEmpty()) {
            item->setDisabled(true);
        }
        if (!entry.children.isEmpty()) {
            appendOutlineItems(item, entry.children);
            item->setExpanded(entry.open);
        }
    }
}

void MainWindow::updateLinks()
{
    linksList_->clear();
    DocumentView *view = activeView();
    if (view == nullptr) {
        return;
    }
    const QVector<LinkInfo> links = view->linksForCurrentPage();
    if (links.isEmpty()) {
        auto *item = new QListWidgetItem(QStringLiteral("No links on this page"),
                                         linksList_);
        item->setFlags(Qt::NoItemFlags);
        return;
    }
    int number = 1;
    for (const LinkInfo &link : links) {
        QString text;
        if (!link.external && link.page >= 0) {
            text = QStringLiteral("Page %1").arg(link.page + 1);
        } else if (!link.uri.isEmpty()) {
            text = link.uri;
        } else {
            text = QStringLiteral("Link %1").arg(number);
        }
        auto *item = new QListWidgetItem(text, linksList_);
        item->setData(kLinkPageRole, link.page);
        item->setData(kLinkUriRole, link.uri);
        item->setData(kLinkExternalRole, link.external);
        item->setData(kLinkXRole, link.destinationX);
        item->setData(kLinkYRole, link.destinationY);
        item->setToolTip(link.uri);
        ++number;
    }
}

void MainWindow::activateOutlineItem(QTreeWidgetItem *item)
{
    const int page = item->data(0, kOutlinePageRole).toInt();
    const QString uri = item->data(0, kOutlineUriRole).toString();
    if (page >= 0) {
        if (DocumentView *view = activeView()) {
            view->goToDestination(page,
                                  item->data(0, kOutlineXRole).toDouble(),
                                  item->data(0, kOutlineYRole).toDouble());
        }
    } else if (!uri.isEmpty()) {
        openExternalUri(uri);
    }
}

void MainWindow::activateLink(const LinkInfo &link)
{
    if (!link.external && link.page >= 0) {
        if (DocumentView *view = activeView()) {
            view->goToDestination(link.page, link.destinationX,
                                  link.destinationY);
        }
        return;
    }
    if (!link.uri.isEmpty()) {
        openExternalUri(link.uri);
    }
}

void MainWindow::openExternalUri(const QString &uri)
{
    QUrl url(uri);
    if (url.scheme().isEmpty() || url.isLocalFile() ||
        url.scheme() == QStringLiteral("file")) {
        QString baseDirectory;
        if (DocumentView *view = activeView()) {
            baseDirectory = QFileInfo(view->document()->path()).absolutePath();
        }
        QString localPart;
        if (url.isLocalFile() || url.scheme() == QStringLiteral("file")) {
            localPart = url.toLocalFile();
        } else {
            localPart = url.path(QUrl::FullyDecoded);
        }
        if (localPart.isEmpty()) {
            if (DocumentView *view = activeView()) {
                int page = -1;
                qreal x = -1.0;
                qreal y = -1.0;
                if (view->document()->resolveLinkDestination(uri, &page, &x, &y)) {
                    view->goToDestination(page, x, y);
                }
            }
            return;
        }
        const QString localPath = canonicalPath(QFileInfo(localPart).isAbsolute()
            ? localPart
            : QDir(baseDirectory).filePath(localPart));
        if (QFileInfo::exists(localPath) && MuDocument::isSupportedPath(localPath)) {
            openFiles({localPath});
            const QString fragment = url.fragment(QUrl::FullyDecoded);
            const int targetIndex = indexOfPath(localPath);
            auto *view = targetIndex >= 0
                ? dynamic_cast<DocumentView *>(tabs_->widget(targetIndex))
                : nullptr;
            if (view != nullptr && !fragment.isEmpty()) {
                int page = -1;
                qreal x = -1.0;
                qreal y = -1.0;
                if (view->document()->resolveLinkDestination(
                        QStringLiteral("#") + fragment, &page, &x, &y)) {
                    view->goToDestination(page, x, y);
                } else if (fragment.startsWith(QStringLiteral("page="))) {
                    bool validPage = false;
                    const int pageNumber = fragment.mid(5)
                                               .section(QLatin1Char('&'), 0, 0)
                                               .toInt(&validPage);
                    if (validPage) {
                        view->goToPage(pageNumber - 1);
                    }
                }
            }
            return;
        }
        url = QUrl::fromLocalFile(localPath);
    }
    QDesktopServices::openUrl(url);
}

void MainWindow::showSearch()
{
    if (activeView() == nullptr) {
        return;
    }
    if (stack_->currentWidget() != tabs_) {
        showDocuments();
    }
    searchBar_->show();
    searchEdit_->setFocus();
    searchEdit_->selectAll();
}

void MainWindow::hideSearch()
{
    searchDelay_->stop();
    searchBar_->hide();
    if (DocumentView *view = activeView()) {
        view->clearSearch();
        view->setFocus();
    }
    const QSignalBlocker blocker(searchEdit_);
    searchEdit_->clear();
    searchResult_->setText(QStringLiteral("Type to search"));
    searchResult_->setToolTip(QString());
}

void MainWindow::runSearch()
{
    if (DocumentView *view = activeView()) {
        view->startSearch(searchEdit_->text());
    }
}

void MainWindow::updateSearchStatus(int current, int total, bool searching,
                                    bool truncated, const QString &error)
{
    searchResult_->setToolTip(error);
    if (searching) {
        searchResult_->setText(QStringLiteral("Searching..."));
    } else if (!error.isEmpty()) {
        searchResult_->setText(QStringLiteral("Search failed"));
    } else if (total == 0) {
        searchResult_->setText(searchEdit_->text().trimmed().isEmpty()
            ? QStringLiteral("Type to search")
            : QStringLiteral("No matches"));
    } else {
        searchResult_->setText(
            truncated
                ? QStringLiteral("%1 / %2+").arg(current).arg(total)
                : QStringLiteral("%1 / %2").arg(current).arg(total));
    }
}

void MainWindow::touchLibrary(const QString &path, const QString &title)
{
    const QString normalized = canonicalPath(path);
    library_.erase(std::remove_if(library_.begin(), library_.end(),
                                  [&normalized](const LibraryEntry &entry) {
                                      return canonicalPath(entry.path) == normalized;
                                  }),
                   library_.end());
    library_.prepend(LibraryEntry{
        normalized, title, QDateTime::currentMSecsSinceEpoch()});
    if (library_.size() > 80) {
        library_.resize(80);
    }
    QString error;
    if (!store_.saveLibrary(library_, &error)) {
        qWarning().noquote() << QStringLiteral("Could not save npdf library: %1")
                                    .arg(error);
    }
    refreshLibrary();
}

void MainWindow::removeFromLibrary(const QString &path)
{
    const QString normalized = canonicalPath(path);
    library_.erase(std::remove_if(library_.begin(), library_.end(),
                                  [&normalized](const LibraryEntry &entry) {
                                      return canonicalPath(entry.path) == normalized;
                                  }),
                   library_.end());
    QFile::remove(store_.coverPath(path));
    QString error;
    if (!store_.saveLibrary(library_, &error)) {
        qWarning().noquote() << QStringLiteral("Could not save npdf library: %1")
                                    .arg(error);
    }
    refreshLibrary();
}

void MainWindow::refreshLibrary()
{
    libraryPage_->setEntries(library_, store_);
}

void MainWindow::queueCover(const QString &path, const QString &password,
                            const QRectF &firstPageBounds)
{
    const QString output = store_.coverPath(path);
    if (QFileInfo::exists(output)) {
        return;
    }
    const qreal sourceWidth = std::max(1.0, firstPageBounds.width());
    const qreal sourceHeight = std::max(1.0, firstPageBounds.height());
    QPointer<MainWindow> guard(this);
    const auto control = coverControl_;
    const QColor coverBackground = palette().color(QPalette::Button);
    coverPool_.start([path, password, output, sourceWidth, sourceHeight, guard,
                      control, coverBackground] {
        {
            QMutexLocker lock(&control->mutex);
            if (control->stopping) {
                return;
            }
        }
        QString error;
        OpenFailure failure = OpenFailure::None;
        auto document = MuDocument::open(path, password, &failure, &error,
                                         16U << 20U, false);
        if (document == nullptr) {
            return;
        }
        const qreal scale = std::min(360.0 / sourceWidth,
                                     520.0 / sourceHeight);
        fz_cookie cookie{};
        {
            QMutexLocker lock(&control->mutex);
            if (control->stopping) {
                return;
            }
            control->cookie = &cookie;
        }
        QImage image = document->renderPage(0, scale, &error, &cookie);
        {
            QMutexLocker lock(&control->mutex);
            if (control->cookie == &cookie) {
                control->cookie = nullptr;
            }
            if (control->stopping || cookie.abort != 0) {
                return;
            }
        }
        if (image.isNull()) {
            return;
        }
        image = image.scaled(QSize(296, 410), Qt::KeepAspectRatio,
                             Qt::SmoothTransformation);
        QImage cover(QSize(296, 410), QImage::Format_RGB888);
        cover.fill(coverBackground);
        QPainter painter(&cover);
        painter.drawImage(QPoint((cover.width() - image.width()) / 2,
                                 (cover.height() - image.height()) / 2), image);
        painter.end();

        const QFileInfo outputInfo(output);
        if (!QDir().mkpath(outputInfo.absolutePath())) {
            return;
        }
        QSaveFile file(output);
        if (!file.open(QIODevice::WriteOnly) || !cover.save(&file, "PNG") ||
            !file.commit()) {
            return;
        }
        if (guard != nullptr) {
            QMetaObject::invokeMethod(
                guard.data(), [guard] {
                    if (guard != nullptr) {
                        guard->refreshLibrary();
                    }
                },
                Qt::QueuedConnection);
        }
    });
}

void MainWindow::scheduleSave()
{
    if (initialized_ && !restoring_ && saveDelay_ != nullptr) {
        saveDelay_->start();
    }
}

void MainWindow::persistState()
{
    if (!initialized_) {
        return;
    }
    SessionState session;
    session.windowGeometry = saveGeometry();
    session.windowState = saveState();
    session.activeTab = std::max(0, tabs_->currentIndex());
    session.sidebarVisible = sidebarWanted_;
    session.scrollFactor = scrollFactor_;
    session.tabs.reserve(tabs_->count());
    for (int index = 0; index < tabs_->count(); ++index) {
        const auto *view = dynamic_cast<DocumentView *>(tabs_->widget(index));
        if (view == nullptr) {
            continue;
        }
        const ViewPosition position = view->position();
        SavedTab tab;
        tab.path = view->document()->path();
        tab.page = position.page;
        tab.offset = position.offset;
        tab.horizontal = position.horizontal;
        tab.zoom = position.zoom;
        tab.fitWidth = position.fitWidth;
        session.tabs.append(std::move(tab));
    }
    QString error;
    if (!store_.saveSession(session, &error)) {
        qWarning().noquote() << QStringLiteral("Could not save npdf session: %1")
                                    .arg(error);
    }
}

void MainWindow::activateFromExternalRequest()
{
    if (!initialized_) {
        pendingActivation_ = true;
        return;
    }
    if (isMinimized()) {
        showNormal();
    }
    show();
    raise();
    activateWindow();
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    if (saveDelay_ != nullptr) {
        saveDelay_->stop();
    }
    persistState();
    QMainWindow::closeEvent(event);
}

void MainWindow::dragEnterEvent(QDragEnterEvent *event)
{
    if (event->mimeData()->hasUrls()) {
        for (const QUrl &url : event->mimeData()->urls()) {
            if (url.isLocalFile() && MuDocument::isSupportedPath(url.toLocalFile())) {
                event->acceptProposedAction();
                return;
            }
        }
    }
}

void MainWindow::dropEvent(QDropEvent *event)
{
    QStringList paths;
    for (const QUrl &url : event->mimeData()->urls()) {
        if (url.isLocalFile() && MuDocument::isSupportedPath(url.toLocalFile())) {
            paths.append(url.toLocalFile());
        }
    }
    if (!paths.isEmpty()) {
        openFiles(paths);
        event->acceptProposedAction();
    }
}

} // namespace npdf
