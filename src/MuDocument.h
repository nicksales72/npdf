#pragma once

#include <QImage>
#include <QRectF>
#include <QString>
#include <QVector>

#include <mupdf/fitz.h>

#include <cstddef>
#include <memory>

namespace npdf {

inline constexpr float kEpubLayoutWidth = 600.0F;
inline constexpr float kEpubLayoutHeight = 800.0F;
inline constexpr float kEpubFontSize = 12.0F;

enum class OpenFailure {
    None,
    PasswordRequired,
    InvalidPassword,
    Error,
};

struct OutlineEntry {
    QString title;
    QString uri;
    int page = -1;
    qreal destinationX = -1.0;
    qreal destinationY = -1.0;
    bool open = false;
    QVector<OutlineEntry> children;
};

struct LinkInfo {
    QRectF rect;
    QString uri;
    int page = -1;
    qreal destinationX = -1.0;
    qreal destinationY = -1.0;
    bool external = false;
};

struct SearchHit {
    int page = -1;
    QVector<QRectF> rects;
};

class MuDocument final {
public:
    static std::unique_ptr<MuDocument> open(
        const QString &path,
        const QString &password,
        OpenFailure *failure,
        QString *error,
        std::size_t storeSize = 8U << 20U,
        bool loadDetails = true);

    ~MuDocument();

    MuDocument(const MuDocument &) = delete;
    MuDocument &operator=(const MuDocument &) = delete;

    [[nodiscard]] const QString &path() const { return path_; }
    [[nodiscard]] const QString &title() const { return title_; }
    [[nodiscard]] int pageCount() const
    {
        return static_cast<int>(pageBounds_.size());
    }
    [[nodiscard]] bool isReflowable() const { return reflowable_; }
    [[nodiscard]] QRectF pageBounds(int page) const;
    [[nodiscard]] const QVector<OutlineEntry> &outline() const { return outline_; }

    [[nodiscard]] QVector<LinkInfo> links(int page);
    [[nodiscard]] bool resolveLinkDestination(const QString &uri, int *page,
                                              qreal *x, qreal *y) const;
    [[nodiscard]] QVector<SearchHit> searchPage(
        int page, const QString &needle, QString *error = nullptr,
        bool *truncated = nullptr, fz_cookie *cookie = nullptr);
    [[nodiscard]] QImage renderPage(int page, qreal scale,
                                    QString *error = nullptr,
                                    fz_cookie *cookie = nullptr);

    [[nodiscard]] static bool isSupportedPath(const QString &path);

private:
    explicit MuDocument(QString path);

    bool initialize(const QString &password, std::size_t storeSize,
                    bool loadDetails, OpenFailure *failure, QString *error);
    int pageNumberFromLocation(int chapter, int page) const;
    int pageNumberFromUri(const char *uri, qreal *x = nullptr,
                          qreal *y = nullptr) const;
    QVector<OutlineEntry> copyOutline(void *root) const;

    QString path_;
    QString title_;
    fz_context *context_ = nullptr;
    fz_document *document_ = nullptr;
    bool reflowable_ = false;
    QVector<QRectF> pageBounds_;
    QVector<OutlineEntry> outline_;
};

} // namespace npdf
