#pragma once

#include "MuDocument.h"
#include "RenderService.h"

#include <QAbstractScrollArea>
#include <QHash>
#include <QImage>
#include <QPoint>
#include <QRectF>
#include <QString>
#include <QVector>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

namespace npdf {

struct ViewPosition {
    int page = 0;
    qreal offset = 0.0;
    qreal horizontal = 0.0;
    qreal zoom = 1.0;
    bool fitWidth = true;
};

class DocumentView final : public QAbstractScrollArea {
public:
    DocumentView(std::shared_ptr<MuDocument> document, QString password,
                 QWidget *parent = nullptr);
    ~DocumentView() override;

    DocumentView(const DocumentView &) = delete;
    DocumentView &operator=(const DocumentView &) = delete;

    [[nodiscard]] const std::shared_ptr<MuDocument> &document() const
    {
        return document_;
    }
    [[nodiscard]] const QString &password() const { return password_; }
    [[nodiscard]] int currentPage() const { return currentPage_; }
    [[nodiscard]] int pageCount() const { return document_->pageCount(); }
    [[nodiscard]] int zoomPercent() const;
    [[nodiscard]] bool isFitWidth() const { return fitWidth_; }
    [[nodiscard]] ViewPosition position() const;
    [[nodiscard]] QVector<LinkInfo> linksForCurrentPage();

    void setPosition(const ViewPosition &position);
    void setActive(bool active);
    void goToPage(int page, qreal offset = 0.0);
    void goToDestination(int page, qreal x, qreal y);
    void zoomIn();
    void zoomOut();
    void actualSize();
    void fitWidth();
    void setScrollFactor(qreal factor);

    void startSearch(const QString &needle);
    void clearSearch();
    void nextSearch(int direction);

    std::function<void(int page, int total)> pageChanged;
    std::function<void()> stateChanged;
    std::function<void(int current, int total, bool searching, bool truncated,
                       const QString &error)> searchChanged;
    std::function<void(const LinkInfo &link)> linkActivated;

protected:
    bool event(QEvent *event) override;
    void paintEvent(QPaintEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    void keyPressEvent(QKeyEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    void scrollContentsBy(int dx, int dy) override;

private:
    struct CacheEntry {
        QImage image;
        QString error;
        qsizetype bytes = 0;
        quint64 touched = 0;
        qreal scale = 0.0;
    };

    void rebuildLayout();
    void updateFitZoom();
    void setZoom(qreal zoom, bool fit);
    void updateCurrentPage();
    void requestVisiblePages();
    [[nodiscard]] qreal renderScaleForPage(int page) const;
    QVector<int> visiblePages(bool prefetch) const;
    int pageAtDocumentY(qreal y) const;
    QRectF pageRectInViewport(int page) const;
    QRectF pageSpaceToDocument(int page, const QRectF &rect) const;
    std::optional<LinkInfo> linkAt(const QPoint &viewportPoint);
    void acceptRenderedPage(RenderResultEvent *event);
    void trimCache();
    void navigateToSearchHit();
    void notifySearchState(bool searching);

    std::shared_ptr<MuDocument> document_;
    QString password_;
    std::shared_ptr<RenderTarget> renderTarget_;
    std::shared_ptr<std::atomic_int> searchGeneration_;

    QVector<QRectF> pageRects_;
    qreal documentWidth_ = 0.0;
    qreal documentHeight_ = 0.0;
    qreal zoom_ = 1.0;
    qreal scrollFactor_ = 3.0;
    bool fitWidth_ = true;
    bool active_ = true;
    int generation_ = 1;
    int currentPage_ = 0;

    QHash<int, CacheEntry> cache_;
    qsizetype cacheBytes_ = 0;
    quint64 cacheClock_ = 0;
    QHash<int, QVector<LinkInfo>> linkCache_;

    QString searchNeedle_;
    QVector<SearchHit> searchHits_;
    QHash<int, QVector<int>> searchHitsByPage_;
    int currentSearchHit_ = -1;
    bool searchTruncated_ = false;
    QString searchError_;

    bool panning_ = false;
    QPoint panOrigin_;
    int panHorizontalOrigin_ = 0;
    int panVerticalOrigin_ = 0;
};

} // namespace npdf
