#include "RenderService.h"

#include "MuDocument.h"

#include <QCoreApplication>
#include <QMutexLocker>

#include <algorithm>
#include <utility>

namespace npdf {
namespace {

bool sameScale(qreal left, qreal right)
{
    return qFuzzyCompare(left + 1.0, right + 1.0);
}

bool containsRequest(const QHash<int, qreal> &requests, int page, qreal scale)
{
    const auto requested = requests.constFind(page);
    return requested != requests.cend() && sameScale(*requested, scale);
}

} // namespace

QEvent::Type RenderResultEvent::eventType()
{
    static const auto type = static_cast<QEvent::Type>(QEvent::registerEventType());
    return type;
}

RenderResultEvent::RenderResultEvent(int pageValue, int generationValue,
                                     qreal scaleValue, QImage imageValue,
                                     QString errorValue)
    : QEvent(eventType())
    , page(pageValue)
    , generation(generationValue)
    , scale(scaleValue)
    , image(std::move(imageValue))
    , error(std::move(errorValue))
{
}

RenderService &RenderService::instance()
{
    static RenderService service;
    return service;
}

RenderService::RenderService()
{
    setObjectName(QStringLiteral("npdf-renderer"));
    start(QThread::LowPriority);
}

RenderService::~RenderService()
{
    {
        QMutexLocker lock(&mutex_);
        stopping_ = true;
        if (activeCookie_ != nullptr) {
            activeCookie_->abort = 1;
        }
        jobs_.clear();
        available_.wakeOne();
    }
    wait();
}

void RenderService::requestPages(
    const std::shared_ptr<RenderTarget> &target, const QString &path,
    const QString &password, const QVector<PageRenderRequest> &pages,
    int generation)
{
    QMutexLocker lock(&mutex_);
    targetGenerations_.insert(target.get(), generation);
    QHash<int, qreal> requestedPages;
    requestedPages.reserve(pages.size());
    for (const PageRenderRequest &page : pages) {
        requestedPages.insert(page.page, page.scale);
    }
    targetPages_.insert(target.get(), requestedPages);

    const bool activeStillWanted = activeTarget_ == target &&
        activeGeneration_ == generation &&
        containsRequest(requestedPages, activePage_, activeScale_);
    if (activeTarget_ == target && !activeStillWanted &&
        activeCookie_ != nullptr) {
        activeCookie_->abort = 1;
    }
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
                               [&target](const Job &job) {
                                   return job.target == target;
                               }),
                jobs_.end());

    QVector<Job> incoming;
    incoming.reserve(pages.size());
    for (const PageRenderRequest &page : pages) {
        if (activeStillWanted && page.page == activePage_ &&
            sameScale(page.scale, activeScale_)) {
            continue;
        }
        incoming.append(Job{target, path, password, page.page, page.scale,
                            generation});
    }
    jobs_ = incoming + jobs_;
    available_.wakeOne();
}

void RenderService::cancel(const std::shared_ptr<RenderTarget> &target)
{
    QMutexLocker lock(&mutex_);
    targetGenerations_.remove(target.get());
    targetPages_.remove(target.get());
    if (activeTarget_ == target && activeCookie_ != nullptr) {
        activeCookie_->abort = 1;
    }
    jobs_.erase(std::remove_if(jobs_.begin(), jobs_.end(),
                               [&target](const Job &job) {
                                   return job.target == target;
                               }),
                jobs_.end());
    jobs_.prepend(Job{target, QString(), QString(), -1, 1.0, 0});
    available_.wakeOne();
}

void RenderService::run()
{
    std::unique_ptr<MuDocument> document;
    QString loadedPath;
    QString loadedPassword;
    std::shared_ptr<RenderTarget> loadedTarget;

    for (;;) {
        Job job;
        bool stale = false;
        {
            QMutexLocker lock(&mutex_);
            while (!stopping_ && jobs_.isEmpty()) {
                available_.wait(&mutex_);
            }
            if (stopping_) {
                return;
            }
            job = std::move(jobs_.front());
            jobs_.removeFirst();
            if (job.page >= 0) {
                stale = targetGenerations_.value(job.target.get(), -1) !=
                        job.generation ||
                    !containsRequest(targetPages_.value(job.target.get()),
                                     job.page, job.scale);
                if (!stale) {
                    activeTarget_ = job.target;
                    activeGeneration_ = job.generation;
                    activePage_ = job.page;
                    activeScale_ = job.scale;
                }
            }
        }

        if (stale) {
            continue;
        }

        if (job.page < 0) {
            if (loadedTarget == job.target) {
                document.reset();
                loadedPath.clear();
                loadedPassword.clear();
                loadedTarget.reset();
            }
            continue;
        }

        QString error;
        if (document == nullptr || loadedPath != job.path ||
            loadedPassword != job.password) {
            OpenFailure failure = OpenFailure::None;
            document = MuDocument::open(job.path, job.password, &failure, &error,
                                        48U << 20U, false);
            if (document != nullptr) {
                loadedPath = job.path;
                loadedPassword = job.password;
                loadedTarget = job.target;
            } else {
                loadedPath.clear();
                loadedPassword.clear();
            }
        }

        fz_cookie cookie{};
        {
            QMutexLocker lock(&mutex_);
            stale = stopping_ ||
                targetGenerations_.value(job.target.get(), -1) != job.generation ||
                !containsRequest(targetPages_.value(job.target.get()),
                                 job.page, job.scale);
            if (stale) {
                activeTarget_.reset();
                activeGeneration_ = 0;
                activePage_ = -1;
                activeScale_ = 0.0;
            } else {
                activeCookie_ = &cookie;
            }
        }
        if (stale) {
            document.reset();
            loadedPath.clear();
            loadedPassword.clear();
            loadedTarget.reset();
            continue;
        }

        QImage image;
        bool aborted = false;
        if (document != nullptr) {
            loadedTarget = job.target;
            image = document->renderPage(job.page, job.scale, &error, &cookie);
            aborted = cookie.abort != 0;
        }
        {
            QMutexLocker lock(&mutex_);
            activeCookie_ = nullptr;
            activeTarget_.reset();
            activeGeneration_ = 0;
            activePage_ = -1;
            activeScale_ = 0.0;
        }

        if (aborted) {
            continue;
        }

        {
            QMutexLocker lock(&mutex_);
            stale = stopping_ ||
                targetGenerations_.value(job.target.get(), -1) != job.generation ||
                !containsRequest(targetPages_.value(job.target.get()),
                                 job.page, job.scale);
        }
        if (stale) {
            continue;
        }

        QMutexLocker targetLock(&job.target->mutex);
        if (job.target->receiver != nullptr) {
            QCoreApplication::postEvent(
                job.target->receiver,
                new RenderResultEvent(job.page, job.generation, job.scale,
                                      std::move(image), std::move(error)));
        }
    }
}

} // namespace npdf
