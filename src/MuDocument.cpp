#include "MuDocument.h"

#include <mupdf/fitz.h>

#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <utility>

namespace npdf {
namespace {

constexpr int kMaxHitsPerPage = 256;
constexpr int kMaxQuadsPerPage = 2048;

struct SearchAccumulator {
    int hitCount = 0;
    int quadCount = 0;
    bool truncated = false;
    fz_cookie *cookie = nullptr;
    std::array<int, kMaxHitsPerPage> offsets{};
    std::array<int, kMaxHitsPerPage> counts{};
    std::array<fz_quad, kMaxQuadsPerPage> quads{};
};

int collectSearchHit(fz_context *, void *opaque, int count, fz_quad *quads)
{
    auto *accumulator = static_cast<SearchAccumulator *>(opaque);
    if (accumulator->cookie != nullptr && accumulator->cookie->abort != 0) {
        return 1;
    }
    if (accumulator->hitCount >= kMaxHitsPerPage ||
        accumulator->quadCount >= kMaxQuadsPerPage) {
        accumulator->truncated = true;
        return 1;
    }

    const int available = kMaxQuadsPerPage - accumulator->quadCount;
    const int copied = std::min(count, available);
    const int hit = accumulator->hitCount++;
    accumulator->offsets[static_cast<std::size_t>(hit)] = accumulator->quadCount;
    accumulator->counts[static_cast<std::size_t>(hit)] = copied;
    std::copy_n(quads, copied,
                accumulator->quads.begin() + accumulator->quadCount);
    accumulator->quadCount += copied;
    if (copied < count) {
        accumulator->truncated = true;
        return 1;
    }
    return 0;
}

QString caughtMessage(fz_context *context)
{
    const char *message = fz_caught_message(context);
    return message != nullptr
        ? QString::fromUtf8(message)
        : QStringLiteral("Unknown MuPDF error");
}

bool boundPage(fz_context *context, fz_document *document, int number,
               fz_rect *bounds)
{
    fz_page *page = nullptr;
    bool success = true;
    fz_var(page);
    fz_var(success);
    fz_try(context) {
        page = fz_load_page(context, document, number);
        *bounds = fz_bound_page(context, page);
    }
    fz_always(context) {
        fz_drop_page(context, page);
    }
    fz_catch(context) {
        success = false;
    }
    return success;
}

fz_pixmap *renderPixmap(fz_context *context, fz_document *document,
                        int number, float scale, fz_cookie *cookie,
                        QString *error)
{
    fz_page *page = nullptr;
    fz_pixmap *pixmap = nullptr;
    fz_device *device = nullptr;
    fz_var(page);
    fz_var(pixmap);
    fz_var(device);
    fz_try(context) {
        page = fz_load_page(context, document, number);
        const fz_matrix transform = fz_scale(scale, scale);
        const fz_irect bounds = fz_round_rect(
            fz_transform_rect(fz_bound_page(context, page), transform));
        pixmap = fz_new_pixmap_with_bbox(
            context, fz_device_rgb(context), bounds, nullptr, 0);
        fz_clear_pixmap_with_value(context, pixmap, 255);
        device = fz_new_draw_device(context, fz_identity, pixmap);
        fz_run_page(context, page, device, transform, cookie);
        fz_close_device(context, device);
    }
    fz_always(context) {
        fz_drop_device(context, device);
        fz_drop_page(context, page);
    }
    fz_catch(context) {
        if (error != nullptr) {
            *error = caughtMessage(context);
        }
        fz_drop_pixmap(context, pixmap);
        pixmap = nullptr;
    }
    return pixmap;
}

} // namespace

MuDocument::MuDocument(QString path)
    : path_(std::move(path))
{
}

MuDocument::~MuDocument()
{
    if (context_ != nullptr) {
        fz_drop_document(context_, document_);
        fz_drop_context(context_);
    }
}

std::unique_ptr<MuDocument> MuDocument::open(
    const QString &path, const QString &password, OpenFailure *failure,
    QString *error, std::size_t storeSize, bool loadDetails)
{
    if (failure != nullptr) {
        *failure = OpenFailure::None;
    }
    if (error != nullptr) {
        error->clear();
    }

    auto result = std::unique_ptr<MuDocument>(new MuDocument(path));
    if (!result->initialize(password, storeSize, loadDetails, failure, error)) {
        return nullptr;
    }
    return result;
}

bool MuDocument::initialize(const QString &password, std::size_t storeSize,
                            bool loadDetails, OpenFailure *failure,
                            QString *error)
{
    context_ = fz_new_context(nullptr, nullptr, storeSize);
    if (context_ == nullptr) {
        if (failure != nullptr) {
            *failure = OpenFailure::Error;
        }
        if (error != nullptr) {
            *error = QStringLiteral("Could not create the MuPDF context");
        }
        return false;
    }

    bool registered = true;
    fz_var(registered);
    fz_try(context_) {
        fz_register_document_handlers(context_);
    }
    fz_catch(context_) {
        registered = false;
        if (error != nullptr) {
            *error = caughtMessage(context_);
        }
    }
    if (!registered) {
        if (failure != nullptr) {
            *failure = OpenFailure::Error;
        }
        return false;
    }

    const QByteArray encodedPath = QFile::encodeName(path_);
    fz_document *opened = nullptr;
    fz_var(opened);
    fz_try(context_) {
        opened = fz_open_document(context_, encodedPath.constData());
    }
    fz_catch(context_) {
        if (error != nullptr) {
            *error = caughtMessage(context_);
        }
    }
    document_ = opened;
    if (document_ == nullptr) {
        if (failure != nullptr) {
            *failure = OpenFailure::Error;
        }
        return false;
    }

    int needsPassword = 0;
    bool passwordCheckOk = true;
    fz_var(needsPassword);
    fz_var(passwordCheckOk);
    fz_try(context_) {
        needsPassword = fz_needs_password(context_, document_);
    }
    fz_catch(context_) {
        passwordCheckOk = false;
        if (error != nullptr) {
            *error = caughtMessage(context_);
        }
    }
    if (!passwordCheckOk) {
        if (failure != nullptr) {
            *failure = OpenFailure::Error;
        }
        return false;
    }

    if (needsPassword != 0) {
        if (password.isEmpty()) {
            if (failure != nullptr) {
                *failure = OpenFailure::PasswordRequired;
            }
            return false;
        }
        const QByteArray encodedPassword = password.toUtf8();
        int authenticated = 0;
        bool authenticationCallOk = true;
        fz_var(authenticated);
        fz_var(authenticationCallOk);
        fz_try(context_) {
            authenticated = fz_authenticate_password(
                context_, document_, encodedPassword.constData());
        }
        fz_catch(context_) {
            authenticated = 0;
            authenticationCallOk = false;
            if (error != nullptr) {
                *error = caughtMessage(context_);
            }
        }
        if (!authenticationCallOk) {
            if (failure != nullptr) {
                *failure = OpenFailure::Error;
            }
            return false;
        }
        if (authenticated == 0) {
            if (failure != nullptr) {
                *failure = OpenFailure::InvalidPassword;
            }
            return false;
        }
    }

    int reflowable = 0;
    bool documentReady = true;
    int pages = 0;
    fz_var(reflowable);
    fz_var(documentReady);
    fz_var(pages);
    fz_try(context_) {
        reflowable = fz_is_document_reflowable(context_, document_);
        if (reflowable != 0) {
            fz_layout_document(context_, document_, kEpubLayoutWidth,
                               kEpubLayoutHeight, kEpubFontSize);
        }
        pages = fz_count_pages(context_, document_);
    }
    fz_catch(context_) {
        documentReady = false;
        if (error != nullptr) {
            *error = caughtMessage(context_);
        }
    }
    if (!documentReady || pages <= 0) {
        if (failure != nullptr) {
            *failure = OpenFailure::Error;
        }
        if (documentReady && error != nullptr) {
            *error = QStringLiteral("The document contains no pages");
        }
        return false;
    }
    reflowable_ = reflowable != 0;

    if (!loadDetails) {
        pageBounds_.fill(QRectF(0.0, 0.0, 612.0, 792.0), pages);
        title_ = QFileInfo(path_).completeBaseName();
        return true;
    }

    pageBounds_.reserve(pages);
    for (int page = 0; page < pages; ++page) {
        fz_rect bounds = fz_make_rect(0.0F, 0.0F, 612.0F, 792.0F);
        if (!boundPage(context_, document_, page, &bounds) ||
            !std::isfinite(bounds.x0) || !std::isfinite(bounds.y0) ||
            !std::isfinite(bounds.x1) || !std::isfinite(bounds.y1) ||
            bounds.x1 <= bounds.x0 || bounds.y1 <= bounds.y0) {
            bounds = fz_make_rect(0.0F, 0.0F, 612.0F, 792.0F);
        }
        pageBounds_.append(QRectF(
            static_cast<qreal>(bounds.x0), static_cast<qreal>(bounds.y0),
            static_cast<qreal>(bounds.x1 - bounds.x0),
            static_cast<qreal>(bounds.y1 - bounds.y0)));
    }

    std::array<char, 1024> metadata{};
    int metadataResult = -1;
    fz_var(metadataResult);
    fz_try(context_) {
        metadataResult = fz_lookup_metadata(
            context_, document_, FZ_META_INFO_TITLE, metadata.data(),
            metadata.size());
    }
    fz_catch(context_) {
        metadataResult = -1;
    }
    if (metadataResult > 0 && metadata.front() != '\0') {
        title_ = QString::fromUtf8(metadata.data()).trimmed();
    }
    if (title_.isEmpty()) {
        title_ = QFileInfo(path_).completeBaseName();
    }

    fz_outline *outline = nullptr;
    fz_var(outline);
    fz_try(context_) {
        outline = fz_load_outline(context_, document_);
    }
    fz_catch(context_) {
        outline = nullptr;
    }
    if (outline != nullptr) {
        outline_ = copyOutline(outline);
        fz_drop_outline(context_, outline);
    }
    return true;
}

QRectF MuDocument::pageBounds(int page) const
{
    if (page < 0 || page >= pageBounds_.size()) {
        return QRectF(0.0, 0.0, 612.0, 792.0);
    }
    return pageBounds_.at(page);
}

int MuDocument::pageNumberFromLocation(int chapter, int page) const
{
    if (chapter < 0 || page < 0) {
        return -1;
    }
    int number = -1;
    fz_var(number);
    fz_try(context_) {
        number = fz_page_number_from_location(
            context_, document_, fz_make_location(chapter, page));
    }
    fz_catch(context_) {
        number = -1;
    }
    return number >= 0 && number < pageCount() ? number : -1;
}

int MuDocument::pageNumberFromUri(const char *uri, qreal *x, qreal *y) const
{
    if (uri == nullptr || *uri == '\0') {
        return -1;
    }
    fz_location location = fz_make_location(-1, -1);
    float destinationX = -1.0F;
    float destinationY = -1.0F;
    fz_var(location);
    fz_var(destinationX);
    fz_var(destinationY);
    fz_try(context_) {
        location = fz_resolve_link(context_, document_, uri, &destinationX,
                                   &destinationY);
    }
    fz_catch(context_) {
        location = fz_make_location(-1, -1);
    }
    if (x != nullptr) {
        *x = static_cast<qreal>(destinationX);
    }
    if (y != nullptr) {
        *y = static_cast<qreal>(destinationY);
    }
    return pageNumberFromLocation(location.chapter, location.page);
}

QVector<OutlineEntry> MuDocument::copyOutline(void *root) const
{
    QVector<OutlineEntry> result;
    const auto *node = static_cast<const fz_outline *>(root);
    for (; node != nullptr; node = node->next) {
        OutlineEntry entry;
        entry.title = node->title != nullptr
            ? QString::fromUtf8(node->title).trimmed()
            : QStringLiteral("Untitled section");
        entry.uri = node->uri != nullptr
            ? QString::fromUtf8(node->uri)
            : QString();
        entry.page = pageNumberFromLocation(node->page.chapter, node->page.page);
        entry.destinationX = static_cast<qreal>(node->x);
        entry.destinationY = static_cast<qreal>(node->y);
        if (entry.page < 0 && node->uri != nullptr &&
            fz_is_external_link(context_, node->uri) == 0) {
            entry.page = pageNumberFromUri(
                node->uri, &entry.destinationX, &entry.destinationY);
        }
        entry.open = node->is_open != 0U;
        if (node->down != nullptr) {
            entry.children = copyOutline(node->down);
        }
        result.append(std::move(entry));
    }
    return result;
}

QVector<LinkInfo> MuDocument::links(int pageNumber)
{
    QVector<LinkInfo> result;
    if (pageNumber < 0 || pageNumber >= pageCount()) {
        return result;
    }

    fz_page *page = nullptr;
    fz_link *links = nullptr;
    fz_var(page);
    fz_var(links);
    fz_try(context_) {
        page = fz_load_page(context_, document_, pageNumber);
        links = fz_load_links(context_, page);
    }
    fz_always(context_) {
        fz_drop_page(context_, page);
    }
    fz_catch(context_) {
        fz_drop_link(context_, links);
        links = nullptr;
    }

    for (const fz_link *link = links; link != nullptr; link = link->next) {
        if (link->uri == nullptr) {
            continue;
        }
        LinkInfo info;
        info.rect = QRectF(
            static_cast<qreal>(link->rect.x0),
            static_cast<qreal>(link->rect.y0),
            static_cast<qreal>(link->rect.x1 - link->rect.x0),
            static_cast<qreal>(link->rect.y1 - link->rect.y0));
        info.uri = QString::fromUtf8(link->uri);
        info.external = fz_is_external_link(context_, link->uri) != 0;
        if (!info.external) {
            info.page = pageNumberFromUri(
                link->uri, &info.destinationX, &info.destinationY);
        }
        result.append(std::move(info));
    }
    fz_drop_link(context_, links);
    return result;
}

bool MuDocument::resolveLinkDestination(const QString &uri, int *page, qreal *x,
                                        qreal *y) const
{
    const QByteArray encoded = uri.toUtf8();
    const int resolved = pageNumberFromUri(encoded.constData(), x, y);
    if (page != nullptr) {
        *page = resolved;
    }
    return resolved >= 0;
}

QVector<SearchHit> MuDocument::searchPage(int pageNumber, const QString &needle,
                                          QString *error, bool *truncated,
                                          fz_cookie *cookie)
{
    QVector<SearchHit> result;
    if (error != nullptr) {
        error->clear();
    }
    if (truncated != nullptr) {
        *truncated = false;
    }
    if (pageNumber < 0 || pageNumber >= pageCount() || needle.isEmpty()) {
        return result;
    }

    const QByteArray encodedNeedle = needle.toUtf8();
    SearchAccumulator accumulator;
    accumulator.cookie = cookie;
    fz_page *page = nullptr;
    fz_stext_page *text = nullptr;
    fz_device *device = nullptr;
    fz_stext_options options{};
    fz_var(page);
    fz_var(text);
    fz_var(device);
    fz_try(context_) {
        page = fz_load_page(context_, document_, pageNumber);
        text = fz_new_stext_page(context_, fz_bound_page(context_, page));
        device = fz_new_stext_device(context_, text, &options);
        fz_run_page(context_, page, device, fz_identity, cookie);
        fz_close_device(context_, device);
        if (cookie == nullptr || cookie->abort == 0) {
            (void)fz_search_stext_page_cb(
                context_, text, encodedNeedle.constData(), collectSearchHit,
                &accumulator);
        }
    }
    fz_always(context_) {
        fz_drop_device(context_, device);
        fz_drop_stext_page(context_, text);
        fz_drop_page(context_, page);
    }
    fz_catch(context_) {
        accumulator.hitCount = 0;
        if (error != nullptr) {
            *error = caughtMessage(context_);
        }
    }

    if (truncated != nullptr) {
        *truncated = accumulator.truncated;
    }

    result.reserve(accumulator.hitCount);
    for (int hitIndex = 0; hitIndex < accumulator.hitCount; ++hitIndex) {
        SearchHit hit;
        hit.page = pageNumber;
        const int offset = accumulator.offsets[static_cast<std::size_t>(hitIndex)];
        const int count = accumulator.counts[static_cast<std::size_t>(hitIndex)];
        hit.rects.reserve(count);
        for (int quadIndex = 0; quadIndex < count; ++quadIndex) {
            const fz_rect rect = fz_rect_from_quad(
                accumulator.quads[static_cast<std::size_t>(offset + quadIndex)]);
            hit.rects.append(QRectF(
                static_cast<qreal>(rect.x0), static_cast<qreal>(rect.y0),
                static_cast<qreal>(rect.x1 - rect.x0),
                static_cast<qreal>(rect.y1 - rect.y0)));
        }
        result.append(std::move(hit));
    }
    return result;
}

QImage MuDocument::renderPage(int pageNumber, qreal scale, QString *error,
                              fz_cookie *cookie)
{
    if (error != nullptr) {
        error->clear();
    }
    if (pageNumber < 0 || pageNumber >= pageCount() || !std::isfinite(scale) ||
        scale <= 0.0) {
        if (error != nullptr) {
            *error = QStringLiteral("Invalid render request");
        }
        return {};
    }

    fz_pixmap *pixmap = renderPixmap(
        context_, document_, pageNumber, static_cast<float>(scale), cookie,
        error);
    if (pixmap == nullptr) {
        return {};
    }
    if (cookie != nullptr && cookie->abort != 0) {
        fz_drop_pixmap(context_, pixmap);
        if (error != nullptr) {
            *error = QStringLiteral("Rendering cancelled");
        }
        return {};
    }

    const int width = fz_pixmap_width(context_, pixmap);
    const int height = fz_pixmap_height(context_, pixmap);
    const int components = fz_pixmap_components(context_, pixmap);
    const int stride = fz_pixmap_stride(context_, pixmap);
    const unsigned char *samples = fz_pixmap_samples(context_, pixmap);

    QImage image;
    if (width > 0 && height > 0 && components == 3 && samples != nullptr) {
        image = QImage(width, height, QImage::Format_RGB888);
        if (!image.isNull()) {
            for (int row = 0; row < height; ++row) {
                std::memcpy(image.scanLine(row),
                            samples + static_cast<std::ptrdiff_t>(row) * stride,
                            static_cast<std::size_t>(width) * 3U);
            }
        }
    } else if (error != nullptr) {
        *error = QStringLiteral("MuPDF returned an unsupported pixel format");
    }
    fz_drop_pixmap(context_, pixmap);
    return image;
}

bool MuDocument::isSupportedPath(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    return suffix == QStringLiteral("pdf") || suffix == QStringLiteral("epub");
}

} // namespace npdf
