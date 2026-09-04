#include "LibraryPage.h"

#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMenu>
#include <QPainter>
#include <QPushButton>
#include <QVBoxLayout>

namespace npdf {

LibraryPage::LibraryPage(QWidget *parent)
    : QWidget(parent)
{
    setObjectName(QStringLiteral("libraryPage"));

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(54, 42, 54, 32);
    root->setSpacing(20);

    auto *eyebrow = new QLabel(QStringLiteral("YOUR READING DESK"), this);
    eyebrow->setObjectName(QStringLiteral("eyebrow"));
    root->addWidget(eyebrow);

    auto *headingRow = new QHBoxLayout();
    headingRow->setSpacing(20);
    auto *titles = new QVBoxLayout();
    titles->setSpacing(4);
    auto *title = new QLabel(QStringLiteral("Pick up where you left off."), this);
    title->setObjectName(QStringLiteral("libraryTitle"));
    auto *subtitle = new QLabel(
        QStringLiteral("PDF and EPUB, kept local and ready."), this);
    subtitle->setObjectName(QStringLiteral("librarySubtitle"));
    titles->addWidget(title);
    titles->addWidget(subtitle);
    headingRow->addLayout(titles, 1);

    auto *openButton = new QPushButton(QStringLiteral("OPEN DOCUMENT"), this);
    openButton->setObjectName(QStringLiteral("primaryButton"));
    openButton->setCursor(Qt::PointingHandCursor);
    connect(openButton, &QPushButton::clicked, this, [this] {
        if (openRequested) {
            openRequested();
        }
    });
    headingRow->addWidget(openButton, 0, Qt::AlignBottom);
    root->addLayout(headingRow);

    auto *rule = new QFrame(this);
    rule->setObjectName(QStringLiteral("libraryRule"));
    rule->setFrameShape(QFrame::HLine);
    root->addWidget(rule);

    auto *recentRow = new QHBoxLayout();
    auto *recent = new QLabel(QStringLiteral("RECENTLY OPENED"), this);
    recent->setObjectName(QStringLiteral("sectionLabel"));
    recentRow->addWidget(recent);
    recentRow->addStretch();
    filterEdit_ = new QLineEdit(this);
    filterEdit_->setObjectName(QStringLiteral("libraryFilter"));
    filterEdit_->setPlaceholderText(QStringLiteral("Filter library"));
    filterEdit_->setClearButtonEnabled(true);
    filterEdit_->setFixedWidth(230);
    connect(filterEdit_, &QLineEdit::textChanged, this,
            [this](const QString &text) { filter(text); });
    recentRow->addWidget(filterEdit_);
    root->addLayout(recentRow);

    grid_ = new QListWidget(this);
    grid_->setObjectName(QStringLiteral("libraryGrid"));
    grid_->setViewMode(QListView::IconMode);
    grid_->setResizeMode(QListView::Adjust);
    grid_->setMovement(QListView::Static);
    grid_->setIconSize(QSize(148, 205));
    grid_->setGridSize(QSize(190, 262));
    grid_->setSpacing(8);
    grid_->setWordWrap(true);
    grid_->setUniformItemSizes(true);
    grid_->setContextMenuPolicy(Qt::CustomContextMenu);
    connect(grid_, &QListWidget::itemActivated, this,
            [this](QListWidgetItem *item) {
                if (documentRequested) {
                    documentRequested(item->data(Qt::UserRole).toString());
                }
            });
    connect(grid_, &QListWidget::customContextMenuRequested, this,
            [this](const QPoint &position) { showContextMenu(position); });
    root->addWidget(grid_, 1);

    emptyLabel_ = new QLabel(
        QStringLiteral("Your recent documents will appear here."), this);
    emptyLabel_->setObjectName(QStringLiteral("emptyLibrary"));
    emptyLabel_->setAlignment(Qt::AlignCenter);
    root->addWidget(emptyLabel_, 1);
}

void LibraryPage::setEntries(const QVector<LibraryEntry> &entries,
                             const StateStore &store)
{
    grid_->clear();
    for (const LibraryEntry &entry : entries) {
        const QFileInfo file(entry.path);
        const bool missing = !file.exists();
        const QString title = entry.title.isEmpty()
            ? file.completeBaseName()
            : entry.title;
        const QString coverPath = store.coverPath(entry.path);
        const QPixmap cover = QFileInfo::exists(coverPath)
            ? QPixmap(coverPath)
            : placeholderCover(title, missing);

        auto *item = new QListWidgetItem(QIcon(cover), title, grid_);
        item->setData(Qt::UserRole, entry.path);
        item->setData(Qt::UserRole + 1, title);
        item->setToolTip(missing
            ? QStringLiteral("Missing: %1").arg(entry.path)
            : entry.path);
        if (missing) {
            item->setForeground(QColor(QStringLiteral("#777b78")));
        }
    }
    if (entries.isEmpty()) {
        emptyLabel_->setText(
            QStringLiteral("Your recent documents will appear here."));
        emptyLabel_->show();
        grid_->hide();
    } else {
        filter(filterEdit_->text());
    }
}

void LibraryPage::filter(const QString &text)
{
    const QString needle = text.trimmed();
    int visible = 0;
    for (int index = 0; index < grid_->count(); ++index) {
        QListWidgetItem *item = grid_->item(index);
        const bool matches = needle.isEmpty() ||
            item->text().contains(needle, Qt::CaseInsensitive) ||
            item->data(Qt::UserRole).toString().contains(
                needle, Qt::CaseInsensitive);
        item->setHidden(!matches);
        visible += matches ? 1 : 0;
    }
    if (grid_->count() > 0) {
        emptyLabel_->setText(visible == 0
            ? QStringLiteral("No documents match that filter.")
            : QStringLiteral("Your recent documents will appear here."));
        emptyLabel_->setVisible(visible == 0);
        grid_->setVisible(visible != 0);
    }
}

void LibraryPage::showContextMenu(const QPoint &position)
{
    QListWidgetItem *item = grid_->itemAt(position);
    if (item == nullptr) {
        return;
    }
    QMenu menu(this);
    QAction *remove = menu.addAction(QStringLiteral("Remove from library"));
    if (menu.exec(grid_->viewport()->mapToGlobal(position)) == remove &&
        removeRequested) {
        removeRequested(item->data(Qt::UserRole).toString());
    }
}

QPixmap LibraryPage::placeholderCover(const QString &title, bool missing)
{
    QPixmap cover(296, 410);
    cover.fill(QColor(QStringLiteral("#e9e4d8")));
    QPainter painter(&cover);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.fillRect(QRect(0, 0, 18, cover.height()),
                     missing ? QColor(QStringLiteral("#777b78"))
                             : QColor(QStringLiteral("#d5653d")));
    painter.setPen(QColor(QStringLiteral("#242826")));
    QFont titleFont = painter.font();
    titleFont.setBold(true);
    titleFont.setPixelSize(24);
    painter.setFont(titleFont);
    painter.drawText(QRect(42, 48, 218, 220),
                     Qt::AlignLeft | Qt::AlignTop | Qt::TextWordWrap, title);
    painter.setPen(QColor(QStringLiteral("#70736f")));
    QFont labelFont = painter.font();
    labelFont.setBold(true);
    labelFont.setPixelSize(13);
    labelFont.setLetterSpacing(QFont::AbsoluteSpacing, 2.0);
    painter.setFont(labelFont);
    painter.drawText(QRect(42, 350, 218, 24), Qt::AlignLeft,
                     missing ? QStringLiteral("FILE MISSING")
                             : QStringLiteral("NPDF READER"));
    return cover;
}

} // namespace npdf
