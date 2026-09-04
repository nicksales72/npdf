#include "MuDocument.h"

#include <QCoreApplication>
#include <QFile>
#include <QTemporaryDir>
#include <QVector>

#include <array>

namespace {

QByteArray makeTestPdf()
{
    const QByteArray content =
        "BT /F1 24 Tf 50 300 Td (Hello npdf search) Tj ET\n";
    const QVector<QByteArray> objects = {
        "<< /Type /Catalog /Pages 2 0 R /Outlines 6 0 R >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] "
        "/Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R "
        "/Annots [8 0 R] >>",
        "<< /Length " + QByteArray::number(content.size()) +
            " >>\nstream\n" + content + "endstream",
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
        "<< /Type /Outlines /First 7 0 R /Last 7 0 R /Count 1 >>",
        "<< /Title (Start) /Parent 6 0 R /Dest [3 0 R /XYZ 0 400 0] >>",
        "<< /Type /Annot /Subtype /Link /Rect [45 275 230 325] "
        "/Border [0 0 0] /A << /S /URI /URI (https://example.com) >> >>",
    };

    QByteArray pdf("%PDF-1.4\n");
    QVector<qsizetype> offsets;
    offsets.reserve(objects.size());
    for (qsizetype index = 0; index < objects.size(); ++index) {
        offsets.append(pdf.size());
        pdf += QByteArray::number(index + 1) + " 0 obj\n" + objects.at(index) +
               "\nendobj\n";
    }
    const qsizetype xref = pdf.size();
    pdf += "xref\n0 " + QByteArray::number(objects.size() + 1) + "\n";
    pdf += "0000000000 65535 f \n";
    for (qsizetype offset : offsets) {
        pdf += QByteArray::number(offset).rightJustified(10, '0') +
               " 00000 n \n";
    }
    pdf += "trailer\n<< /Size " + QByteArray::number(objects.size() + 1) +
           " /Root 1 0 R >>\nstartxref\n" + QByteArray::number(xref) +
           "\n%%EOF\n";
    return pdf;
}

bool check(bool condition, const char *message)
{
    if (!condition) {
        qCritical("document_engine_test: %s", message);
    }
    return condition;
}

quint32 crc32(const QByteArray &data)
{
    quint32 crc = 0xffffffffU;
    for (const char value : data) {
        crc ^= static_cast<quint8>(value);
        for (int bit = 0; bit < 8; ++bit) {
            const quint32 mask = 0U - (crc & 1U);
            crc = (crc >> 1U) ^ (0xedb88320U & mask);
        }
    }
    return ~crc;
}

void append16(QByteArray &output, quint16 value)
{
    output.append(static_cast<char>(value & 0xffU));
    output.append(static_cast<char>((value >> 8U) & 0xffU));
}

void append32(QByteArray &output, quint32 value)
{
    append16(output, static_cast<quint16>(value & 0xffffU));
    append16(output, static_cast<quint16>((value >> 16U) & 0xffffU));
}

QByteArray makeTestEpub()
{
    struct Entry {
        QByteArray name;
        QByteArray data;
        quint32 checksum = 0;
        quint32 offset = 0;
    };
    std::array<Entry, 4> entries{{
        {"mimetype", "application/epub+zip"},
        {"META-INF/container.xml",
         "<?xml version=\"1.0\"?>"
         "<container version=\"1.0\" "
         "xmlns=\"urn:oasis:names:tc:opendocument:xmlns:container\">"
         "<rootfiles><rootfile full-path=\"OEBPS/content.opf\" "
         "media-type=\"application/oebps-package+xml\"/>"
         "</rootfiles></container>"},
        {"OEBPS/content.opf",
         "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
         "<package version=\"3.0\" unique-identifier=\"book-id\" "
         "xmlns=\"http://www.idpf.org/2007/opf\">"
         "<metadata xmlns:dc=\"http://purl.org/dc/elements/1.1/\">"
         "<dc:identifier id=\"book-id\">npdf-test</dc:identifier>"
         "<dc:title>Fixture EPUB</dc:title><dc:language>en</dc:language>"
         "<meta property=\"dcterms:modified\">2026-01-01T00:00:00Z</meta>"
         "</metadata><manifest><item id=\"chapter\" href=\"chapter.xhtml\" "
         "media-type=\"application/xhtml+xml\"/></manifest>"
         "<spine><itemref idref=\"chapter\"/></spine></package>"},
        {"OEBPS/chapter.xhtml",
         "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
         "<html xmlns=\"http://www.w3.org/1999/xhtml\"><head>"
         "<title>Test chapter</title></head><body><h1>Hello EPUB</h1>"
         "<p>npdf can search reflowable books.</p></body></html>"},
    }};

    QByteArray archive;
    for (Entry &entry : entries) {
        entry.checksum = crc32(entry.data);
        entry.offset = static_cast<quint32>(archive.size());
        append32(archive, 0x04034b50U);
        append16(archive, 20U);
        append16(archive, 0U);
        append16(archive, 0U);
        append16(archive, 0U);
        append16(archive, 0U);
        append32(archive, entry.checksum);
        append32(archive, static_cast<quint32>(entry.data.size()));
        append32(archive, static_cast<quint32>(entry.data.size()));
        append16(archive, static_cast<quint16>(entry.name.size()));
        append16(archive, 0U);
        archive += entry.name;
        archive += entry.data;
    }

    const quint32 centralOffset = static_cast<quint32>(archive.size());
    for (const Entry &entry : entries) {
        append32(archive, 0x02014b50U);
        append16(archive, 20U);
        append16(archive, 20U);
        append16(archive, 0U);
        append16(archive, 0U);
        append16(archive, 0U);
        append16(archive, 0U);
        append32(archive, entry.checksum);
        append32(archive, static_cast<quint32>(entry.data.size()));
        append32(archive, static_cast<quint32>(entry.data.size()));
        append16(archive, static_cast<quint16>(entry.name.size()));
        append16(archive, 0U);
        append16(archive, 0U);
        append16(archive, 0U);
        append16(archive, 0U);
        append32(archive, 0U);
        append32(archive, entry.offset);
        archive += entry.name;
    }
    const quint32 centralSize =
        static_cast<quint32>(archive.size()) - centralOffset;
    append32(archive, 0x06054b50U);
    append16(archive, 0U);
    append16(archive, 0U);
    append16(archive, static_cast<quint16>(entries.size()));
    append16(archive, static_cast<quint16>(entries.size()));
    append32(archive, centralSize);
    append32(archive, centralOffset);
    append16(archive, 0U);
    return archive;
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    QTemporaryDir directory;
    if (!check(directory.isValid(), "could not create a temporary directory")) {
        return 1;
    }

    const QString path = directory.filePath(QStringLiteral("fixture.pdf"));
    QFile fixture(path);
    if (!check(fixture.open(QIODevice::WriteOnly), "could not create fixture")) {
        return 1;
    }
    fixture.write(makeTestPdf());
    fixture.close();

    npdf::OpenFailure failure = npdf::OpenFailure::None;
    QString error;
    auto document = npdf::MuDocument::open(path, QString(), &failure, &error);
    if (!check(document != nullptr, "MuPDF could not open the fixture")) {
        qCritical("MuPDF error: %s", qPrintable(error));
        return 1;
    }
    if (!check(document->pageCount() == 1, "wrong page count") ||
        !check(!document->outline().isEmpty(), "outline was not loaded") ||
        !check(document->outline().front().page == 0,
               "outline destination was not resolved")) {
        return 1;
    }

    const QVector<npdf::LinkInfo> links = document->links(0);
    if (!check(links.size() == 1, "page link was not loaded") ||
        !check(links.front().external, "external link was misclassified")) {
        return 1;
    }

    const QVector<npdf::SearchHit> hits =
        document->searchPage(0, QStringLiteral("npdf"));
    if (!check(!hits.isEmpty(), "text search returned no matches") ||
        !check(!hits.front().rects.isEmpty(), "search match has no geometry")) {
        return 1;
    }

    const QImage image = document->renderPage(0, 1.0, &error);
    if (!check(!image.isNull(), "page render failed") ||
        !check(image.width() == 400 && image.height() == 400,
               "page render has unexpected dimensions")) {
        qCritical("MuPDF error: %s", qPrintable(error));
        return 1;
    }
    bool containsInk = false;
    for (int y = 0; y < image.height() && !containsInk; y += 2) {
        for (int x = 0; x < image.width(); x += 2) {
            if (qGray(image.pixel(x, y)) < 240) {
                containsInk = true;
                break;
            }
        }
    }
    if (!check(containsInk, "rendered PDF page contains no visible content")) {
        return 1;
    }

    const QString epubPath =
        directory.filePath(QStringLiteral("fixture.epub"));
    QFile epubFixture(epubPath);
    if (!check(epubFixture.open(QIODevice::WriteOnly),
               "could not create EPUB fixture")) {
        return 1;
    }
    epubFixture.write(makeTestEpub());
    epubFixture.close();

    auto epub = npdf::MuDocument::open(epubPath, QString(), &failure, &error);
    if (!check(epub != nullptr, "MuPDF could not open the EPUB fixture")) {
        qCritical("MuPDF error: %s", qPrintable(error));
        return 1;
    }
    if (!check(epub->isReflowable(), "EPUB was not treated as reflowable") ||
        !check(epub->pageCount() > 0, "EPUB has no laid-out pages")) {
        return 1;
    }
    bool epubMatch = false;
    for (int page = 0; page < epub->pageCount(); ++page) {
        if (!epub->searchPage(page, QStringLiteral("reflowable")).isEmpty()) {
            epubMatch = true;
            break;
        }
    }
    if (!check(epubMatch, "EPUB text search returned no matches") ||
        !check(!epub->renderPage(0, 0.5, &error).isNull(),
               "EPUB page render failed")) {
        return 1;
    }
    return 0;
}
