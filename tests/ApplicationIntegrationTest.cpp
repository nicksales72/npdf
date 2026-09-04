#include <QCoreApplication>
#include <QDateTime>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QProcessEnvironment>
#include <QTemporaryDir>
#include <QThread>
#include <QVector>

#include <cstdio>
#include <functional>

namespace {

QByteArray makeTestPdf(const QByteArray &text)
{
    const QByteArray content =
        "BT /F1 24 Tf 50 300 Td (" + text + ") Tj ET\n";
    const QVector<QByteArray> objects = {
        "<< /Type /Catalog /Pages 2 0 R >>",
        "<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
        "<< /Type /Page /Parent 2 0 R /MediaBox [0 0 400 400] "
        "/Resources << /Font << /F1 5 0 R >> >> /Contents 4 0 R >>",
        "<< /Length " + QByteArray::number(content.size()) +
            " >>\nstream\n" + content + "endstream",
        "<< /Type /Font /Subtype /Type1 /BaseFont /Helvetica >>",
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

bool writeFile(const QString &path, const QByteArray &contents)
{
    QFile file(path);
    return file.open(QIODevice::WriteOnly) &&
        file.write(contents) == contents.size();
}

QJsonObject readObject(const QString &path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    const QJsonDocument document = QJsonDocument::fromJson(file.readAll());
    return document.isObject() ? document.object() : QJsonObject();
}

QStringList tabPaths(const QString &sessionPath)
{
    QStringList paths;
    for (const QJsonValue &value :
         readObject(sessionPath).value(QStringLiteral("tabs")).toArray()) {
        paths.append(value.toObject().value(QStringLiteral("path")).toString());
    }
    return paths;
}

int librarySize(const QString &libraryPath)
{
    return static_cast<int>(readObject(libraryPath)
                                .value(QStringLiteral("entries"))
                                .toArray()
                                .size());
}

bool waitUntil(const std::function<bool()> &condition, int timeout = 10000)
{
    QElapsedTimer timer;
    timer.start();
    while (timer.elapsed() < timeout) {
        if (condition()) {
            return true;
        }
        QThread::msleep(25);
    }
    return condition();
}

void stopProcess(QProcess &process)
{
    if (process.state() == QProcess::NotRunning) {
        return;
    }
    process.terminate();
    if (!process.waitForFinished(3000)) {
        process.kill();
        process.waitForFinished(3000);
    }
}

bool check(bool condition, const char *message, QProcess *process = nullptr)
{
    if (condition) {
        return true;
    }
    std::fprintf(stderr, "application_integration_test: %s\n", message);
    if (process != nullptr) {
        const QByteArray output = process->readAll();
        if (!output.isEmpty()) {
            std::fwrite(output.constData(), 1,
                        static_cast<std::size_t>(output.size()), stderr);
        }
    }
    return false;
}

void configureProcess(QProcess &process, const QString &program,
                      const QProcessEnvironment &environment,
                      const QStringList &arguments)
{
    process.setProgram(program);
    process.setArguments(arguments);
    process.setProcessEnvironment(environment);
    process.setProcessChannelMode(QProcess::MergedChannels);
}

} // namespace

int main(int argc, char **argv)
{
    QCoreApplication application(argc, argv);
    if (!check(argc == 2, "expected the path to the npdf executable")) {
        return 1;
    }

    QTemporaryDir directory;
    if (!check(directory.isValid(), "could not create a temporary directory")) {
        return 1;
    }

    const QString config = directory.filePath(QStringLiteral("config"));
    const QString data = directory.filePath(QStringLiteral("data"));
    const QString cache = directory.filePath(QStringLiteral("cache"));
    const QString runtime = directory.filePath(QStringLiteral("runtime"));
    const QString home = directory.filePath(QStringLiteral("home"));
    if (!check(QDir().mkpath(config) && QDir().mkpath(data) &&
                   QDir().mkpath(cache) && QDir().mkpath(runtime) &&
                   QDir().mkpath(home),
               "could not create isolated XDG directories") ||
        !check(QFile::setPermissions(
                   runtime, QFileDevice::ReadOwner | QFileDevice::WriteOwner |
                                QFileDevice::ExeOwner),
               "could not secure the runtime directory")) {
        return 1;
    }

    const QString first = directory.filePath(QStringLiteral("first.pdf"));
    const QString second = directory.filePath(QStringLiteral("second.pdf"));
    const QString third = directory.filePath(QStringLiteral("third.pdf"));
    if (!check(writeFile(first, makeTestPdf("First document")) &&
                   writeFile(second, makeTestPdf("Second document")) &&
                   writeFile(third, makeTestPdf("Third document")),
               "could not create PDF fixtures")) {
        return 1;
    }

    QProcessEnvironment environment = QProcessEnvironment::systemEnvironment();
    environment.insert(QStringLiteral("QT_QPA_PLATFORM"),
                       QStringLiteral("offscreen"));
    environment.insert(QStringLiteral("HOME"), home);
    environment.insert(QStringLiteral("XDG_CONFIG_HOME"), config);
    environment.insert(QStringLiteral("XDG_DATA_HOME"), data);
    environment.insert(QStringLiteral("XDG_CACHE_HOME"), cache);
    environment.insert(QStringLiteral("XDG_RUNTIME_DIR"), runtime);

    const QString program = QFileInfo(QString::fromLocal8Bit(argv[1])).absoluteFilePath();
    const QString sessionPath =
        QDir(config).filePath(QStringLiteral("npdf/npdf/session.json"));
    const QString libraryPath =
        QDir(data).filePath(QStringLiteral("npdf/npdf/library.json"));
    const QString coverDirectory =
        QDir(cache).filePath(QStringLiteral("npdf/npdf/covers"));

    QProcess primary;
    configureProcess(primary, program, environment, {first});
    primary.start();
    if (!check(primary.waitForStarted(5000), "primary instance did not start",
               &primary) ||
        !check(waitUntil([&] { return tabPaths(sessionPath) == QStringList{first}; }),
               "primary instance did not persist its first tab", &primary)) {
        stopProcess(primary);
        return 1;
    }

    QProcess secondary;
    configureProcess(secondary, program, environment, {second});
    secondary.start();
    if (!check(secondary.waitForFinished(10000),
               "secondary instance did not forward and exit", &secondary) ||
        !check(secondary.exitStatus() == QProcess::NormalExit &&
                   secondary.exitCode() == 0,
               "secondary instance reported a forwarding failure", &secondary) ||
        !check(primary.state() == QProcess::Running,
               "primary instance exited while forwarding", &primary) ||
        !check(waitUntil([&] {
                   return tabPaths(sessionPath) == QStringList{first, second};
               }),
               "forwarded document was not added as a second tab", &primary) ||
        !check(readObject(sessionPath)
                       .value(QStringLiteral("activeTab"))
                       .toInt() == 1,
               "forwarded tab was not activated", &primary) ||
        !check(waitUntil([&] { return librarySize(libraryPath) == 2; }),
               "library did not record both documents", &primary) ||
        !check(waitUntil([&] {
                   return QDir(coverDirectory)
                              .entryList({QStringLiteral("*.png")}, QDir::Files)
                              .size() == 2;
               }, 15000),
               "library covers were not generated", &primary)) {
        stopProcess(primary);
        return 1;
    }
    const qint64 savedAt = QFileInfo(sessionPath).lastModified().toMSecsSinceEpoch();
    stopProcess(primary);

    QProcess restored;
    configureProcess(restored, program, environment, {});
    restored.start();
    if (!check(restored.waitForStarted(5000), "restored instance did not start",
               &restored) ||
        !check(waitUntil([&] {
                   const QJsonObject session = readObject(sessionPath);
                   return QFileInfo(sessionPath)
                                  .lastModified()
                                  .toMSecsSinceEpoch() > savedAt &&
                       session.value(QStringLiteral("activeTab")).toInt() == 1 &&
                       tabPaths(sessionPath) == QStringList{first, second};
               }),
               "restored instance did not restore its tabs and active tab",
               &restored)) {
        stopProcess(restored);
        return 1;
    }

    QProcess afterRestore;
    configureProcess(afterRestore, program, environment, {third});
    afterRestore.start();
    if (!check(afterRestore.waitForFinished(10000),
               "post-restore instance did not forward and exit", &afterRestore) ||
        !check(afterRestore.exitStatus() == QProcess::NormalExit &&
                   afterRestore.exitCode() == 0,
               "post-restore forwarding failed", &afterRestore) ||
        !check(waitUntil([&] {
                   const QJsonObject session = readObject(sessionPath);
                   return tabPaths(sessionPath) ==
                           QStringList{first, second, third} &&
                       session.value(QStringLiteral("activeTab")).toInt() == 2;
               }),
               "restored tabs were not retained when a third tab was forwarded",
               &restored)) {
        stopProcess(restored);
        return 1;
    }

    stopProcess(restored);
    return 0;
}
