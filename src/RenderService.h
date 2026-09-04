#pragma once

#include <QEvent>
#include <QHash>
#include <QImage>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QThread>
#include <QVector>
#include <QWaitCondition>

#include <mupdf/fitz.h>

#include <memory>

namespace npdf {

struct RenderTarget {
    QMutex mutex;
    QObject *receiver = nullptr;
    fz_cookie *searchCookie = nullptr;
};

struct PageRenderRequest {
    int page = -1;
    qreal scale = 1.0;
};

class RenderResultEvent final : public QEvent {
public:
    static QEvent::Type eventType();

    RenderResultEvent(int page, int generation, qreal scale, QImage image,
                      QString error);

    int page;
    int generation;
    qreal scale;
    QImage image;
    QString error;
};

class RenderService final : public QThread {
public:
    static RenderService &instance();

    ~RenderService() override;

    void requestPages(const std::shared_ptr<RenderTarget> &target,
                      const QString &path, const QString &password,
                      const QVector<PageRenderRequest> &pages, int generation);
    void cancel(const std::shared_ptr<RenderTarget> &target);

protected:
    void run() override;

private:
    RenderService();

    struct Job {
        std::shared_ptr<RenderTarget> target;
        QString path;
        QString password;
        int page = -1;
        qreal scale = 1.0;
        int generation = 0;
    };

    QMutex mutex_;
    QWaitCondition available_;
    QVector<Job> jobs_;
    bool stopping_ = false;
    std::shared_ptr<RenderTarget> activeTarget_;
    fz_cookie *activeCookie_ = nullptr;
    int activeGeneration_ = 0;
    int activePage_ = -1;
    qreal activeScale_ = 0.0;
    QHash<RenderTarget *, int> targetGenerations_;
    QHash<RenderTarget *, QHash<int, qreal>> targetPages_;
};

} // namespace npdf
