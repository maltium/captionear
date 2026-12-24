// The model downloader against a small web server that misbehaves on request.
#include "model_downloader.hpp"

#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QEventLoop>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QThread>

#include <iostream>
#include <string>

namespace {

int failures = 0;

#define CHECK(condition)                                                          \
    do {                                                                          \
        if (!(condition)) {                                                       \
            std::cerr << __FILE__ << ':' << __LINE__ << ": " << #condition << '\n'; \
            ++failures;                                                           \
        }                                                                         \
    } while (false)

class Server : public QTcpServer {
public:
    QByteArray content;
    qint64 cut_after = -1;  // drop each connection after this many bytes
    bool ranges = true;
    int status = 0;  // answer with this error instead
    QList<QByteArray> requested;  // the Range header of each request

    Server() {
        listen(QHostAddress::LocalHost);
        connect(this, &QTcpServer::newConnection, this, [this] {
            auto* socket = nextPendingConnection();
            connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            connect(socket, &QTcpSocket::readyRead, socket, [this, socket] { answer(*socket); });
        });
    }

private:
    void answer(QTcpSocket& socket) {
        QByteArray range;
        while (socket.canReadLine()) {
            const auto line = socket.readLine().trimmed();
            if (line.toLower().startsWith("range: ")) range = line.mid(7);
            if (!line.isEmpty()) continue;
            requested.append(range);
            if (status != 0) {
                socket.write("HTTP/1.1 " + QByteArray::number(status) + " No\r\nContent-Length: 4\r\nConnection: close\r\n\r\nnope");
            } else {
                const qint64 from = ranges && !range.isEmpty() ? range.mid(6).chopped(1).toLongLong() : 0;
                auto body = content.mid(from);
                socket.write((from > 0 ? "HTTP/1.1 206 Partial Content\r\nContent-Length: " : "HTTP/1.1 200 OK\r\nContent-Length: ") +
                             QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n");
                if (cut_after >= 0) body.truncate(cut_after);
                socket.write(body);
            }
            socket.disconnectFromHost();
        }
    }
};

struct Fixture {
    QTemporaryDir folder;
    Server server;
    std::string sha256;
    ModelDownloader downloader;
    QString failure;
    bool finished = false;

    Fixture() {
        for (int i = 0; i < 3'000'000; ++i) server.content.append(static_cast<char>(i * 31 + i / 251));
        sha256 = QCryptographicHash::hash(server.content, QCryptographicHash::Sha256).toHex().toStdString();
        qputenv("CAPTIONEAR_MODELS", folder.filePath("models").toUtf8());
        qputenv("CAPTIONEAR_MODEL_SOURCE", "http://127.0.0.1:" + QByteArray::number(server.serverPort()));
    }
    captionear::ModelFile file() const { return {"test.bin", "", static_cast<std::uint64_t>(server.content.size()), sha256}; }
    QString path(const char* name) const { return folder.filePath(QStringLiteral("models/") + QLatin1String(name)); }
    void put_part(qint64 size) {
        QDir().mkpath(folder.filePath("models"));
        QFile part(path("test.bin.part"));
        CHECK(part.open(QIODevice::WriteOnly) && part.write(server.content.left(size)) == size);
    }
    void run(bool at_once = false) {
        QEventLoop loop;
        QObject::connect(&downloader, &ModelDownloader::finished, &loop, [&] { finished = true; loop.quit(); });
        QObject::connect(&downloader, &ModelDownloader::failed, &loop, [&](const QString& reason) { failure = reason; loop.quit(); });
        QTimer::singleShot(20'000, &loop, [&] { failure = "timed out"; loop.quit(); });
        // Usually queued, as it can fail straight away.
        if (at_once) downloader.start({file()});
        else QMetaObject::invokeMethod(&downloader, [this] { downloader.start({file()}); }, Qt::QueuedConnection);
        loop.exec();
    }
    bool good() const { return finished && failure.isEmpty() && file().installed() && !QFile::exists(path("test.bin.part")); }
};

void test_downloads() {
    { Fixture f; f.run(); CHECK(f.good()); CHECK(f.server.requested == QList<QByteArray>{""});
      f.finished = false; f.run(); CHECK(f.finished); CHECK(f.server.requested.size() == 1); }  // already there
    { Fixture f; f.server.cut_after = 1'400'000; f.run(); CHECK(f.good()); CHECK(f.server.requested.size() == 3); }
    { Fixture f; f.put_part(1000); f.run(); CHECK(f.good()); CHECK(f.server.requested == QList<QByteArray>{"bytes=1000-"}); }
    { Fixture f; f.put_part(1000); f.server.ranges = false; f.run(); CHECK(f.good()); }
    { Fixture f; f.put_part(3'000'000); f.run(); CHECK(f.good()); CHECK(f.server.requested.isEmpty()); }
}

void test_failures() {
    { Fixture f; f.sha256[0] = f.sha256[0] == 'a' ? 'b' : 'a'; f.run();
      CHECK(f.failure.contains("damaged")); CHECK(!f.file().installed()); CHECK(!QFile::exists(f.path("test.bin.part"))); }
    { Fixture f; f.server.status = 404; f.run(); CHECK(f.failure.contains("404")); CHECK(!f.file().installed()); CHECK(!f.downloader.active()); }
    { Fixture f; QDir().mkpath(f.folder.filePath("models")); QFile::setPermissions(f.folder.filePath("models"), QFile::ReadOwner | QFile::ExeOwner);
      f.run(); CHECK(f.failure.contains("write")); }
}

void test_stopping() {
    Fixture f;
    f.server.cut_after = 1'400'000;
    QEventLoop loop;
    f.downloader.start({f.file()});
    QTimer::singleShot(600, &loop, &QEventLoop::quit);  // now it's waiting to try again
    loop.exec();
    f.downloader.stop();
    CHECK(!f.downloader.active());
    CHECK(ModelDownloader::present(f.file()) == 1'400'000);
    f.run();
    CHECK(f.good());
    CHECK(f.server.requested.value(1) == "bytes=1400000-");
}

/// A checksum that is ready just as the user pauses mustn't be taken for that of
/// the file they download next.
void test_late_checksum() {
    Fixture f;
    f.put_part(1000);
    QFile other(f.path("other.bin.part"));
    CHECK(other.open(QIODevice::WriteOnly) && other.write("whole") == 5);
    other.close();
    f.downloader.start({{"other.bin", "", 5, "not this one's"}});
    QThread::msleep(300);  // the result is now waiting for the event loop
    f.downloader.stop();
    f.run(true);
    CHECK(f.good());
    CHECK(f.server.requested == QList<QByteArray>{"bytes=1000-"});
    CHECK(QFile::exists(f.path("other.bin.part")));
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication application(argc, argv);
    test_downloads();
    test_failures();
    test_stopping();
    test_late_checksum();
    if (failures == 0) std::cout << "all downloader tests passed\n";
    return failures == 0 ? 0 : 1;
}
