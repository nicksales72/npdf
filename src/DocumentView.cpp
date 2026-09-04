#include "DocumentView.h"

#include <QCoreApplication>
#include <QKeyEvent>
#include <QMouseEvent>
#include <QMutexLocker>
#include <QPainter>
#include <QPainterPath>
#include <QScrollBar>
#include <QThreadPool>
#include <QTimer>
#include <QWheelEvent>

#include <algorithm>
#include <cmath>
#include <utility>

namespace npdf {
namespace {

constexpr qreal kMinimumZoom = 0.2;
constexpr qreal kMaximumZoom = 5.0;
constexpr qreal kZoomStep = 1.15;
constexpr qreal kWheelScrollDistance = 72.0;
constexpr qreal kPageGap = 24.0;
constexpr qreal kCanvasMargin = 36.0;
constexpr qsizetype kActiveCacheLimit = 96 * 1024 * 1024;
constexpr qsizetype kInactiveCacheLimit = 12 * 1024 * 1024;
constexpr qreal kMaximumRenderDimension = 6000.0;
constexpr qreal kMaximumRenderArea = 24.0 * 1024.0 * 1024.0;
constexpr int kMaximumSearchResults = 5000;

class SearchResultEvent final : public QEvent {
public:
    static QEvent::Type eventType()
    {
        static const auto type =
            static_cast<QEvent::Type>(QEvent::registerEventType());
        return type;
    }

    SearchResultEvent(int generationValue, QVector<SearchHit> hitsValue,
                      bool truncatedValue, QString errorValue)
        : QEvent(eventType())
        , generation(generationValue)
        , hits(std::move(hitsValue))
        , truncated(truncatedValue)
        , error(std::move(errorValue))
    {
    }

    int generation;
    QVector<SearchHit> hits;
    bool truncated;
    QString error;
};

class SearchThreadPool final : public QThreadPool {
public:
    SearchThreadPool()
    {
        setMaxThreadCount(1);
        setExpiryTimeout(15000);
    }
};

QThreadPool &searchThreadPool()
{
    static SearchThreadPool pool;
    return pool;
}

QColor canvasColor()
{
    return QColor(QStringLiteral("#151817"));
}

} // namespace

DocumentView::DocumentView(std::shared_ptr<MuDocument> document,
                           QString password, QWidget *parent)
    : QAbstractScrollArea(parent)
    , document_(std::move(document))
    , password_(std::move(password))
    , renderTarget_(std::make_shared<RenderTarget>())
    , searchGeneration_(std::make_shared<std::atomic_int>(0))
{
    renderTarget_->receiver = this;
    setFocusPolicy(Qt::StrongFocus);
    setFrameShape(QFrame::NoFrame);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    setVerticalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    viewport()->setAttribute(Qt::WA_OpaquePaintEvent);
    viewport()->setMouseTracking(true);
    viewport()->setCursor(Qt::ArrowCursor);

    connect(verticalScrollBar(), &QScrollBar::valueChanged, this,
            [this] {
                updateCurrentPage();
                if (stateChanged) {
                    stateChanged();
                }
            });
    connect(horizontalScrollBar(), &QScrollBar::valueChanged, this,
            [this] {
                if (stateChanged) {
                    stateChanged();
                }
            });

    rebuildLayout();
    updateFitZoom();
    rebuildLayout();
}

DocumentView::~DocumentView()
{
    searchGeneration_->fetch_add(1, std::memory_order_relaxed);
    RenderService::instance().cancel(renderTarget_);
    QMutexLocker lock(&renderTarget_->mutex);
    if (renderTarget_->searchCookie != nullptr) {
        renderTarget_->searchCookie->abort = 1;
    }
    renderTarget_->receiver = nullptr;
}

int DocumentView::zoomPercent() const
{
    return qRound(zoom_ * 100.0);
}

ViewPosition DocumentView::position() const
{
    ViewPosition result;
    result.page = std::clamp(currentPage_, 0, pageCount() - 1);
    result.zoom = zoom_;
    result.fitWidth = fitWidth_;
    result.horizontal = horizontalScrollBar()->maximum() > 0
        ? static_cast<qreal>(horizontalScrollBar()->value()) /
              horizontalScrollBar()->maximum()
        : 0.0;
    if (result.page >= 0 && result.page < pageRects_.size()) {
        const QRectF pageRect = pageRects_.at(result.page);
        result.offset = pageRect.height() > 0.0
            ? (static_cast<qreal>(verticalScrollBar()->value()) - pageRect.top()) /
                  pageRect.height()
            : 0.0;
    }
    return result;
}

void DocumentView::setPosition(const ViewPosition &newPosition)
{
    zoom_ = std::clamp(newPosition.zoom, kMinimumZoom, kMaximumZoom);
    fitWidth_ = newPosition.fitWidth;
    currentPage_ = std::clamp(newPosition.page, 0, pageCount() - 1);
    if (fitWidth_) {
        updateFitZoom();
    }
    ++generation_;
    cache_.clear();
    cacheBytes_ = 0;
    rebuildLayout();

    const int page = currentPage_;
    const qreal offset = newPosition.offset;
    const qreal horizontal = newPosition.horizontal;
    QTimer::singleShot(0, this, [this, page, offset, horizontal] {
        goToPage(page, offset);
        horizontalScrollBar()->setValue(
            qRound(horizontal * horizontalScrollBar()->maximum()));
    });
}

void DocumentView::setActive(bool active)
{
    if (active_ == active) {
        return;
    }
    active_ = active;
    if (!active_) {
        RenderService::instance().cancel(renderTarget_);
    }
    trimCache();
    if (active_) {
        viewport()->update();
    }
}

void DocumentView::goToPage(int page, qreal offset)
{
    if (pageRects_.isEmpty()) {
        return;
    }
    page = std::clamp(page, 0, static_cast<int>(pageRects_.size()) - 1);
    const QRectF rect = pageRects_.at(page);
    const qreal target = rect.top() + offset * rect.height();
    verticalScrollBar()->setValue(qRound(target));
    currentPage_ = page;
    if (pageChanged) {
        pageChanged(currentPage_, pageCount());
    }
    viewport()->update();
}

void DocumentView::goToDestination(int page, qreal x, qreal y)
{
    if (page < 0 || page >= pageRects_.size()) {
        return;
    }
    const QRectF bounds = document_->pageBounds(page);
    const qreal offset = y >= bounds.top()
        ? (y - bounds.top()) / std::max(1.0, bounds.height())
        : 0.0;
    goToPage(page, offset);
    if (x >= bounds.left()) {
        const qreal documentX = pageRects_.at(page).left() +
            (x - bounds.left()) * zoom_;
        horizontalScrollBar()->setValue(qRound(documentX - 18.0));
    }
}

void DocumentView::zoomIn()
{
    setZoom(zoom_ * kZoomStep, false);
}

void DocumentView::zoomOut()
{
    setZoom(zoom_ / kZoomStep, false);
}

void DocumentView::actualSize()
{
    setZoom(1.0, false);
}

void DocumentView::fitWidth()
{
    const ViewPosition anchor = position();
    fitWidth_ = true;
    updateFitZoom();
    ++generation_;
    cache_.clear();
    cacheBytes_ = 0;
    rebuildLayout();
    goToPage(anchor.page, anchor.offset);
    if (stateChanged) {
        stateChanged();
    }
}

void DocumentView::setScrollFactor(qreal factor)
{
    scrollFactor_ = std::clamp(factor, 1.0, 6.0);
}

void DocumentView::setZoom(qreal zoom, bool fit)
{
    zoom = std::clamp(zoom, kMinimumZoom, kMaximumZoom);
    if (qFuzzyCompare(zoom_, zoom) && fitWidth_ == fit) {
        return;
    }
    const ViewPosition anchor = position();
    zoom_ = zoom;
    fitWidth_ = fit;
    ++generation_;
    cache_.clear();
    cacheBytes_ = 0;
    RenderService::instance().cancel(renderTarget_);
    rebuildLayout();
    goToPage(anchor.page, anchor.offset);
    if (stateChanged) {
        stateChanged();
    }
}

void DocumentView::rebuildLayout()
{
    pageRects_.clear();
    pageRects_.reserve(pageCount());

    qreal widest = 0.0;
    for (int page = 0; page < pageCount(); ++page) {
        widest = std::max(widest, document_->pageBounds(page).width() * zoom_);
    }
    documentWidth_ = std::max(
        static_cast<qreal>(viewport()->width()), widest + 2.0 * kCanvasMargin);

    qreal y = kCanvasMargin;
    for (int page = 0; page < pageCount(); ++page) {
        const QSizeF size = document_->pageBounds(page).size() * zoom_;
        const qreal x = (documentWidth_ - size.width()) / 2.0;
        pageRects_.append(QRectF(QPointF(x, y), size));
        y += size.height() + kPageGap;
    }
    documentHeight_ = pageRects_.isEmpty()
        ? static_cast<qreal>(viewport()->height())
        : y - kPageGap + kCanvasMargin;

    horizontalScrollBar()->setPageStep(viewport()->width());
    horizontalScrollBar()->setRange(
        0, std::max(0, qCeil(documentWidth_) - viewport()->width()));
    verticalScrollBar()->setPageStep(viewport()->height());
    verticalScrollBar()->setRange(
        0, std::max(0, qCeil(documentHeight_) - viewport()->height()));
    viewport()->update();
}

void DocumentView::updateFitZoom()
{
    if (pageCount() <= 0 || viewport()->width() <= 0) {
        return;
    }
    const int page = std::clamp(currentPage_, 0, pageCount() - 1);
    const qreal pageWidth = document_->pageBounds(page).width();
    if (pageWidth <= 0.0) {
        return;
    }
    const qreal available =
        std::max(120.0, static_cast<qreal>(viewport()->width()) -
                            2.0 * kCanvasMargin);
    zoom_ = std::clamp(available / pageWidth, kMinimumZoom, kMaximumZoom);
}

int DocumentView::pageAtDocumentY(qreal y) const
{
    if (pageRects_.isEmpty()) {
        return -1;
    }
    int low = 0;
    int high = static_cast<int>(pageRects_.size());
    while (low < high) {
        const int middle = low + (high - low) / 2;
        if (pageRects_.at(middle).bottom() < y) {
            low = middle + 1;
        } else {
            high = middle;
        }
    }
    return std::clamp(low, 0, static_cast<int>(pageRects_.size()) - 1);
}

QVector<int> DocumentView::visiblePages(bool prefetch) const
{
    QVector<int> pages;
    if (pageRects_.isEmpty()) {
        return pages;
    }

    const qreal top = verticalScrollBar()->value();
    const qreal bottom = top + viewport()->height();
    int first = pageAtDocumentY(top);
    int last = first;
    while (last + 1 < pageRects_.size() &&
           pageRects_.at(last + 1).top() <= bottom) {
        ++last;
    }
    if (prefetch) {
        first = std::max(0, first - 1);
        last = std::min(static_cast<int>(pageRects_.size()) - 1, last + 1);
    }
    pages.reserve(last - first + 1);
    for (int page = first; page <= last; ++page) {
        pages.append(page);
    }
    return pages;
}

QRectF DocumentView::pageRectInViewport(int page) const
{
    if (page < 0 || page >= pageRects_.size()) {
        return {};
    }
    return pageRects_.at(page).translated(
        -horizontalScrollBar()->value(), -verticalScrollBar()->value());
}

QRectF DocumentView::pageSpaceToDocument(int page, const QRectF &rect) const
{
    if (page < 0 || page >= pageRects_.size()) {
        return {};
    }
    const QRectF bounds = document_->pageBounds(page);
    const QRectF pageRect = pageRects_.at(page);
    return QRectF(
        pageRect.left() + (rect.left() - bounds.left()) * zoom_,
        pageRect.top() + (rect.top() - bounds.top()) * zoom_,
        rect.width() * zoom_, rect.height() * zoom_);
}

void DocumentView::updateCurrentPage()
{
    if (pageRects_.isEmpty()) {
        return;
    }
    const qreal marker = verticalScrollBar()->value() +
                         static_cast<qreal>(viewport()->height()) * 0.35;
    const int page = pageAtDocumentY(marker);
    if (page != currentPage_) {
        currentPage_ = page;
        if (pageChanged) {
            pageChanged(currentPage_, pageCount());
        }
    }
}

void DocumentView::requestVisiblePages()
{
    if (!active_) {
        return;
    }
    QVector<PageRenderRequest> pages;
    for (int page : visiblePages(true)) {
        const qreal scale = renderScaleForPage(page);
        const auto cached = cache_.constFind(page);
        if (cached == cache_.cend() ||
            (!cached->image.isNull() && cached->scale < scale * 0.98)) {
            pages.append(PageRenderRequest{page, scale});
        }
    }

    const qreal viewportCenter = verticalScrollBar()->value() +
                                 viewport()->height() / 2.0;
    std::sort(pages.begin(), pages.end(),
              [this, viewportCenter](const PageRenderRequest &left,
                                     const PageRenderRequest &right) {
                  return std::abs(pageRects_.at(left.page).center().y() -
                                  viewportCenter) <
                         std::abs(pageRects_.at(right.page).center().y() -
                                  viewportCenter);
              });
    RenderService::instance().requestPages(
        renderTarget_, document_->path(), password_, pages, generation_);
}

qreal DocumentView::renderScaleForPage(int page) const
{
    qreal scale = zoom_ * devicePixelRatioF();
    const QSizeF size = document_->pageBounds(page).size();
    const qreal width = size.width() * scale;
    const qreal height = size.height() * scale;
    if (std::max(width, height) > kMaximumRenderDimension) {
        scale *= kMaximumRenderDimension / std::max(width, height);
    }
    const qreal area = size.width() * size.height() * scale * scale;
    if (area > kMaximumRenderArea) {
        scale *= std::sqrt(kMaximumRenderArea / area);
    }
    return scale;
}

void DocumentView::paintEvent(QPaintEvent *)
{
    QPainter painter(viewport());
    painter.fillRect(viewport()->rect(), canvasColor());
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);

    const QVector<int> pages = visiblePages(false);
    for (int page : pages) {
        const QRectF pageRect = pageRectInViewport(page);
        const QRectF shadowRect = pageRect.translated(0.0, 4.0).adjusted(
            -3.0, -2.0, 3.0, 4.0);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0, 0, 0, 75));
        painter.drawRoundedRect(shadowRect, 3.0, 3.0);

        const auto cached = cache_.find(page);
        if (cached != cache_.end() && !cached->image.isNull()) {
            cached->touched = ++cacheClock_;
            painter.drawImage(pageRect, cached->image);
        } else if (cached != cache_.end()) {
            cached->touched = ++cacheClock_;
            painter.fillRect(pageRect, QColor(QStringLiteral("#eee9df")));
            painter.setPen(QColor(QStringLiteral("#9b4b35")));
            const QString message = cached->error.isEmpty()
                ? QStringLiteral("Could not render page %1").arg(page + 1)
                : QStringLiteral("Could not render page %1\n%2")
                      .arg(page + 1)
                      .arg(cached->error);
            painter.drawText(pageRect.adjusted(28.0, 28.0, -28.0, -28.0),
                             Qt::AlignCenter | Qt::TextWordWrap, message);
        } else {
            painter.fillRect(pageRect, QColor(QStringLiteral("#f2f0e9")));
            painter.setPen(QColor(QStringLiteral("#8c8d87")));
            painter.drawText(pageRect, Qt::AlignCenter,
                             QStringLiteral("Rendering page %1").arg(page + 1));
        }

        const QVector<int> hitIndices = searchHitsByPage_.value(page);
        for (int hitIndex : hitIndices) {
            if (hitIndex < 0 || hitIndex >= searchHits_.size()) {
                continue;
            }
            const bool current = hitIndex == currentSearchHit_;
            painter.setPen(current
                ? QPen(QColor(QStringLiteral("#d5653d")), 1.5)
                : Qt::NoPen);
            painter.setBrush(current
                ? QColor(213, 101, 61, 105)
                : QColor(232, 190, 72, 90));
            for (const QRectF &hitRect : searchHits_.at(hitIndex).rects) {
                const QRectF documentRect = pageSpaceToDocument(page, hitRect);
                painter.drawRoundedRect(
                    documentRect.translated(-horizontalScrollBar()->value(),
                                            -verticalScrollBar()->value()),
                    2.0, 2.0);
            }
        }
    }
    requestVisiblePages();
}

void DocumentView::acceptRenderedPage(RenderResultEvent *renderEvent)
{
    if (renderEvent->generation != generation_) {
        return;
    }
    CacheEntry entry;
    entry.bytes = renderEvent->image.sizeInBytes();
    entry.image = std::move(renderEvent->image);
    entry.error = std::move(renderEvent->error);
    entry.touched = ++cacheClock_;
    entry.scale = renderEvent->scale;

    const auto existing = cache_.find(renderEvent->page);
    if (existing != cache_.end()) {
        cacheBytes_ -= existing->bytes;
    }
    cache_.insert(renderEvent->page, std::move(entry));
    cacheBytes_ += cache_.value(renderEvent->page).bytes;
    trimCache();
    viewport()->update(pageRectInViewport(renderEvent->page).toAlignedRect());
}

void DocumentView::trimCache()
{
    const qsizetype limit = active_ ? kActiveCacheLimit : kInactiveCacheLimit;
    while (cacheBytes_ > limit && !cache_.isEmpty()) {
        auto oldest = cache_.end();
        for (auto it = cache_.begin(); it != cache_.end(); ++it) {
            if (active_ && cache_.size() > 1 && it.key() == currentPage_) {
                continue;
            }
            if (oldest == cache_.end() || it->touched < oldest->touched) {
                oldest = it;
            }
        }
        if (oldest == cache_.end()) {
            break;
        }
        cacheBytes_ -= oldest->bytes;
        cache_.erase(oldest);
    }
}

QVector<LinkInfo> DocumentView::linksForCurrentPage()
{
    if (!linkCache_.contains(currentPage_)) {
        linkCache_.insert(currentPage_, document_->links(currentPage_));
    }
    return linkCache_.value(currentPage_);
}

std::optional<LinkInfo> DocumentView::linkAt(const QPoint &viewportPoint)
{
    const QPointF documentPoint(
        viewportPoint.x() + horizontalScrollBar()->value(),
        viewportPoint.y() + verticalScrollBar()->value());
    const int page = pageAtDocumentY(documentPoint.y());
    if (page < 0 || !pageRects_.at(page).contains(documentPoint)) {
        return std::nullopt;
    }
    if (!linkCache_.contains(page)) {
        linkCache_.insert(page, document_->links(page));
    }
    for (const LinkInfo &link : linkCache_.value(page)) {
        if (pageSpaceToDocument(page, link.rect).contains(documentPoint)) {
            return link;
        }
    }
    return std::nullopt;
}

void DocumentView::startSearch(const QString &needle)
{
    const int generation =
        searchGeneration_->fetch_add(1, std::memory_order_relaxed) + 1;
    {
        QMutexLocker lock(&renderTarget_->mutex);
        if (renderTarget_->searchCookie != nullptr) {
            renderTarget_->searchCookie->abort = 1;
        }
    }
    searchNeedle_ = needle.trimmed();
    searchHits_.clear();
    searchHitsByPage_.clear();
    currentSearchHit_ = -1;
    searchTruncated_ = false;
    searchError_.clear();
    viewport()->update();

    if (searchNeedle_.isEmpty()) {
        notifySearchState(false);
        return;
    }
    notifySearchState(true);

    const QString path = document_->path();
    const QString password = password_;
    const QString query = searchNeedle_;
    const auto token = searchGeneration_;
    const auto target = renderTarget_;
    searchThreadPool().start(
        [path, password, query, generation, token, target] {
            QVector<SearchHit> hits;
            bool truncated = false;
            QString error;
            if (token->load(std::memory_order_relaxed) != generation) {
                return;
            }
            OpenFailure failure = OpenFailure::None;
            auto document = MuDocument::open(path, password, &failure, &error,
                                             24U << 20U, false);
            if (document != nullptr) {
                for (int page = 0; page < document->pageCount(); ++page) {
                    if (token->load(std::memory_order_relaxed) != generation) {
                        return;
                    }
                    bool pageTruncated = false;
                    QString pageError;
                    fz_cookie cookie{};
                    {
                        QMutexLocker targetLock(&target->mutex);
                        if (token->load(std::memory_order_relaxed) != generation) {
                            return;
                        }
                        target->searchCookie = &cookie;
                    }
                    QVector<SearchHit> pageHits = document->searchPage(
                        page, query, &pageError, &pageTruncated, &cookie);
                    {
                        QMutexLocker targetLock(&target->mutex);
                        if (target->searchCookie == &cookie) {
                            target->searchCookie = nullptr;
                        }
                    }
                    if (cookie.abort != 0) {
                        return;
                    }
                    truncated = truncated || pageTruncated;
                    if (!pageError.isEmpty()) {
                        error = pageError;
                        break;
                    }
                    bool resultLimitReached = false;
                    if (hits.size() + pageHits.size() > kMaximumSearchResults) {
                        pageHits.resize(kMaximumSearchResults - hits.size());
                        truncated = true;
                        resultLimitReached = true;
                    }
                    hits += pageHits;
                    if (resultLimitReached) {
                        break;
                    }
                }
            }

            if (token->load(std::memory_order_relaxed) != generation) {
                return;
            }
            QMutexLocker targetLock(&target->mutex);
            if (target->receiver != nullptr) {
                QCoreApplication::postEvent(
                    target->receiver,
                    new SearchResultEvent(generation, std::move(hits), truncated,
                                          std::move(error)));
            }
        });
}

void DocumentView::clearSearch()
{
    searchGeneration_->fetch_add(1, std::memory_order_relaxed);
    {
        QMutexLocker lock(&renderTarget_->mutex);
        if (renderTarget_->searchCookie != nullptr) {
            renderTarget_->searchCookie->abort = 1;
        }
    }
    searchNeedle_.clear();
    searchHits_.clear();
    searchHitsByPage_.clear();
    currentSearchHit_ = -1;
    searchTruncated_ = false;
    searchError_.clear();
    viewport()->update();
    notifySearchState(false);
}

void DocumentView::nextSearch(int direction)
{
    if (searchHits_.isEmpty()) {
        return;
    }
    if (currentSearchHit_ < 0) {
        currentSearchHit_ = direction >= 0
            ? 0
            : static_cast<int>(searchHits_.size()) - 1;
    } else {
        const int hitCount = static_cast<int>(searchHits_.size());
        currentSearchHit_ =
            (currentSearchHit_ + (direction >= 0 ? 1 : -1) + hitCount) %
            hitCount;
    }
    navigateToSearchHit();
    notifySearchState(false);
}

void DocumentView::navigateToSearchHit()
{
    if (currentSearchHit_ < 0 || currentSearchHit_ >= searchHits_.size()) {
        return;
    }
    const SearchHit &hit = searchHits_.at(currentSearchHit_);
    if (hit.page < 0 || hit.page >= pageRects_.size()) {
        return;
    }
    qreal top = pageRects_.at(hit.page).top();
    if (!hit.rects.isEmpty()) {
        top = pageSpaceToDocument(hit.page, hit.rects.front()).top();
    }
    verticalScrollBar()->setValue(
        qRound(top - static_cast<qreal>(viewport()->height()) * 0.3));
    currentPage_ = hit.page;
    if (pageChanged) {
        pageChanged(currentPage_, pageCount());
    }
    viewport()->update();
}

void DocumentView::notifySearchState(bool searching)
{
    if (searchChanged) {
        searchChanged(currentSearchHit_ >= 0 ? currentSearchHit_ + 1 : 0,
                      static_cast<int>(searchHits_.size()), searching,
                      searchTruncated_, searchError_);
    }
}

bool DocumentView::event(QEvent *event)
{
    if (event->type() == RenderResultEvent::eventType()) {
        acceptRenderedPage(static_cast<RenderResultEvent *>(event));
        return true;
    }
    if (event->type() == SearchResultEvent::eventType()) {
        auto *result = static_cast<SearchResultEvent *>(event);
        if (result->generation ==
            searchGeneration_->load(std::memory_order_relaxed)) {
            searchHits_ = std::move(result->hits);
            searchTruncated_ = result->truncated;
            searchError_ = std::move(result->error);
            searchHitsByPage_.clear();
            for (int index = 0; index < searchHits_.size(); ++index) {
                searchHitsByPage_[searchHits_.at(index).page].append(index);
            }
            currentSearchHit_ = searchHits_.isEmpty() ? -1 : 0;
            if (currentSearchHit_ >= 0) {
                navigateToSearchHit();
            }
            notifySearchState(false);
            viewport()->update();
        }
        return true;
    }
    return QAbstractScrollArea::event(event);
}

void DocumentView::resizeEvent(QResizeEvent *event)
{
    const ViewPosition anchor = position();
    QAbstractScrollArea::resizeEvent(event);
    if (fitWidth_) {
        updateFitZoom();
        ++generation_;
        cache_.clear();
        cacheBytes_ = 0;
    }
    rebuildLayout();
    goToPage(anchor.page, anchor.offset);
}

void DocumentView::wheelEvent(QWheelEvent *event)
{
    if ((event->modifiers() & Qt::ControlModifier) != 0) {
        if (event->angleDelta().y() > 0) {
            zoomIn();
        } else if (event->angleDelta().y() < 0) {
            zoomOut();
        }
        event->accept();
        return;
    }

    QPointF delta;
    if (!event->pixelDelta().isNull()) {
        delta = QPointF(event->pixelDelta()) * scrollFactor_;
    } else {
        delta = QPointF(event->angleDelta()) *
            (kWheelScrollDistance * scrollFactor_ / 120.0);
    }
    if ((event->modifiers() & Qt::ShiftModifier) != 0 &&
        qFuzzyIsNull(delta.x())) {
        delta.setX(delta.y());
        delta.setY(0.0);
    }

    bool handled = false;
    if (!qFuzzyIsNull(delta.y()) && verticalScrollBar()->maximum() > 0) {
        verticalScrollBar()->setValue(
            verticalScrollBar()->value() - qRound(delta.y()));
        handled = true;
    }
    if (!qFuzzyIsNull(delta.x()) && horizontalScrollBar()->maximum() > 0) {
        horizontalScrollBar()->setValue(
            horizontalScrollBar()->value() - qRound(delta.x()));
        handled = true;
    }
    if (handled) {
        event->accept();
    } else {
        event->ignore();
    }
}

void DocumentView::keyPressEvent(QKeyEvent *event)
{
    switch (event->key()) {
    case Qt::Key_J:
    case Qt::Key_Down:
        verticalScrollBar()->setValue(verticalScrollBar()->value() + 72);
        event->accept();
        return;
    case Qt::Key_K:
    case Qt::Key_Up:
        verticalScrollBar()->setValue(verticalScrollBar()->value() - 72);
        event->accept();
        return;
    case Qt::Key_Space:
    case Qt::Key_PageDown:
        verticalScrollBar()->setValue(
            verticalScrollBar()->value() +
            qRound(viewport()->height() * 0.88));
        event->accept();
        return;
    case Qt::Key_PageUp:
        verticalScrollBar()->setValue(
            verticalScrollBar()->value() -
            qRound(viewport()->height() * 0.88));
        event->accept();
        return;
    case Qt::Key_Home:
        goToPage(0);
        event->accept();
        return;
    case Qt::Key_End:
        goToPage(pageCount() - 1);
        event->accept();
        return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (!searchNeedle_.isEmpty()) {
            nextSearch((event->modifiers() & Qt::ShiftModifier) != 0 ? -1 : 1);
            event->accept();
            return;
        }
        break;
    default:
        break;
    }
    QAbstractScrollArea::keyPressEvent(event);
}

void DocumentView::mousePressEvent(QMouseEvent *event)
{
    if (event->button() == Qt::MiddleButton) {
        panning_ = true;
        panOrigin_ = event->position().toPoint();
        panHorizontalOrigin_ = horizontalScrollBar()->value();
        panVerticalOrigin_ = verticalScrollBar()->value();
        viewport()->setCursor(Qt::ClosedHandCursor);
        event->accept();
        return;
    }
    QAbstractScrollArea::mousePressEvent(event);
}

void DocumentView::mouseMoveEvent(QMouseEvent *event)
{
    if (panning_) {
        const QPoint delta = event->position().toPoint() - panOrigin_;
        horizontalScrollBar()->setValue(panHorizontalOrigin_ - delta.x());
        verticalScrollBar()->setValue(panVerticalOrigin_ - delta.y());
        event->accept();
        return;
    }
    viewport()->setCursor(linkAt(event->position().toPoint()).has_value()
                              ? Qt::PointingHandCursor
                              : Qt::ArrowCursor);
    QAbstractScrollArea::mouseMoveEvent(event);
}

void DocumentView::mouseReleaseEvent(QMouseEvent *event)
{
    if (event->button() == Qt::MiddleButton && panning_) {
        panning_ = false;
        viewport()->setCursor(Qt::ArrowCursor);
        event->accept();
        return;
    }
    if (event->button() == Qt::LeftButton) {
        const std::optional<LinkInfo> link = linkAt(event->position().toPoint());
        if (link.has_value()) {
            if (linkActivated) {
                linkActivated(*link);
            } else if (link->page >= 0) {
                goToDestination(link->page, link->destinationX,
                                link->destinationY);
            }
            event->accept();
            return;
        }
    }
    QAbstractScrollArea::mouseReleaseEvent(event);
}

void DocumentView::scrollContentsBy(int, int)
{
    viewport()->update();
    updateCurrentPage();
}

} // namespace npdf
