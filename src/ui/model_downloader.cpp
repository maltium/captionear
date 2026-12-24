#include "model_downloader.hpp"

#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QLocale>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QStorageInfo>

#include <algorithm>
#include <utility>

namespace {

constexpr int kStallMs = 30'000;
constexpr int kAttempts = 6;
constexpr qint64 kChunk = 1 << 20;
constexpr qint64 kSpare = 200'000'000;  // disk space to leave alone

QString in_qt(std::string_view text) { return QString::fromUtf8(text.data(), static_cast<qsizetype>(text.size())); }

QString folder() { return QString::fromStdString(captionear::model_folder().string()); }
QString final_path(const captionear::ModelFile& file) { return folder() + QLatin1Char('/') + in_qt(file.name); }
QString part_path(const captionear::ModelFile& file) { return final_path(file) + QStringLiteral(".part"); }

/// $CAPTIONEAR_MODEL_SOURCE is for a mirror: a web folder with the same files.
QUrl source(const captionear::ModelFile& file) {
    const auto mirror = qEnvironmentVariable("CAPTIONEAR_MODEL_SOURCE");
    return QUrl(mirror.isEmpty() ? in_qt(file.url) : mirror + QLatin1Char('/') + in_qt(file.name));
}

}  // namespace

ModelDownloader::ModelDownloader(QObject* parent) : QObject(parent) {
    retry_.setSingleShot(true);
    connect(&retry_, &QTimer::timeout, this, &ModelDownloader::request);
    reporting_.setInterval(500);
    connect(&reporting_, &QTimer::timeout, this, &ModelDownloader::report);
}

ModelDownloader::~ModelDownloader() { stop(); }

qint64 ModelDownloader::present(const captionear::ModelFile& file) {
    const auto size = static_cast<qint64>(file.size);
    return file.installed() ? size : std::min(QFileInfo(part_path(file)).size(), size);
}

void ModelDownloader::start(const std::vector<captionear::ModelFile>& files) {
    stop();
    active_ = true;
    queue_.clear();
    finished_bytes_ = total_bytes_ = 0;
    qint64 missing = 0;
    for (const auto& file : files) {
        if (file.installed()) continue;
        queue_.push_back(file);
        total_bytes_ += static_cast<qint64>(file.size);
        missing += static_cast<qint64>(file.size) - present(file);
    }

    if (!QDir().mkpath(folder())) return fail(tr("Can't create the folder %1.").arg(folder()));
    const QStorageInfo disk(folder());
    if (disk.isValid() && disk.bytesAvailable() < missing + kSpare) {
        const QLocale locale;
        return fail(tr("There isn't enough disk space: this needs %1, and %2 is free.")
                        .arg(locale.formattedDataSize(missing + kSpare, 1, QLocale::DataSizeSIFormat),
                             locale.formattedDataSize(disk.bytesAvailable(), 1, QLocale::DataSizeSIFormat)));
    }
    speed_ = 0;
    next();
}

void ModelDownloader::stop() {
    active_ = false;
    ++run_;
    retry_.stop();
    reporting_.stop();
    if (reply_) {
        reply_->disconnect(this);
        reply_->abort();
        reply_->deleteLater();
        reply_.clear();
    }
    part_.close();
    checker_ = {};  // asks it to stop, and waits; it looks every megabyte
    Q_EMIT stopped();
}

void ModelDownloader::fail(const QString& reason) {
    stop();
    Q_EMIT failed(reason);
}

void ModelDownloader::next() {
    if (queue_.empty()) {
        stop();
        Q_EMIT finished();
        return;
    }
    attempts_ = 0;
    part_.setFileName(part_path(queue_.front()));
    if (!part_.open(QIODevice::WriteOnly | QIODevice::Append))
        return fail(tr("Can't write to %1: %2.").arg(folder(), part_.errorString()));
    if (part_.size() > static_cast<qint64>(queue_.front().size)) part_.resize(0);
    received_ = 0;
    since_report_.start();
    reporting_.start();
    report();
    request();
}

void ModelDownloader::request() {
    if (part_.size() == static_cast<qint64>(queue_.front().size)) return verify();
    QNetworkRequest request(source(queue_.front()));
    request.setTransferTimeout(kStallMs);
    request.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);  // one big file gains nothing from it
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral(APP_NAME));
    request.setRawHeader("Accept-Encoding", "identity");
    if (part_.size() > 0) request.setRawHeader("Range", "bytes=" + QByteArray::number(part_.size()) + '-');
    reply_ = network_.get(request);
    reply_->setReadBufferSize(8 * kChunk);  // a slow disk slows the download, instead of filling memory
    connect(reply_, &QNetworkReply::readyRead, this, &ModelDownloader::receive);
    connect(reply_, &QNetworkReply::finished, this, &ModelDownloader::reply_finished);
}

void ModelDownloader::receive() {
    const int status = reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    if (status != 200 && status != 206) return;  // an error page, not the file
    // Without support for ranges, a server sends it all again from the start.
    // (Emptying a file, even an empty one, makes ext4 write it all out on closing.)
    if (status == 200 && !reply_->property("begun").toBool() && part_.size() > 0) part_.resize(0);
    reply_->setProperty("begun", true);

    while (reply_->bytesAvailable() > 0) {
        const auto data = reply_->read(kChunk);
        if (data.isEmpty()) break;
        if (part_.write(data) != data.size()) return fail(tr("Can't save the download: %1.").arg(part_.errorString()));
        received_ += data.size();
        attempts_ = 0;
        if (part_.size() > static_cast<qint64>(queue_.front().size)) {
            part_.resize(0);
            return fail(tr("The server sent a different file than expected."));
        }
    }
}

void ModelDownloader::reply_finished() {
    if (reply_->bytesAvailable() > 0) receive();
    if (!reply_) return;  // receive() gave up
    const int status = reply_->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const auto problem = reply_->errorString();
    reply_->deleteLater();
    reply_.clear();
    if (!part_.flush()) return fail(tr("Can't save the download: %1.").arg(part_.errorString()));

    if (part_.size() == static_cast<qint64>(queue_.front().size)) return verify();
    if (status >= 400 && status < 500 && status != 408 && status != 429)  // asking again won't help
        return fail(tr("The server refused the download (%1).").arg(status));
    if (++attempts_ >= kAttempts) return fail(tr("The download keeps failing: %1.").arg(problem));
    retry_.start(1000 * attempts_);
}

void ModelDownloader::verify() {
    part_.close();
    reporting_.stop();
    Q_EMIT checking();
    // Reading gigabytes back takes a while, so not on the interface's thread.
    checker_ = std::jthread([this, run = run_, path = part_.fileName()](const std::stop_token& stop) {
        QFile file(path);
        QCryptographicHash hash(QCryptographicHash::Sha256);
        if (file.open(QIODevice::ReadOnly)) {
            while (!file.atEnd() && !stop.stop_requested()) hash.addData(file.read(kChunk));
        }
        if (stop.stop_requested()) return;
        QMetaObject::invokeMethod(this, [this, run, result = hash.result().toHex()] {
            if (run == run_) verified(result);  // else it was stopped just as it finished
        }, Qt::QueuedConnection);
    });
}

void ModelDownloader::verified(const QByteArray& sha256) {
    const auto file = queue_.front();
    const auto part = part_path(file);
    if (sha256 != QByteArray(file.sha256.data(), static_cast<qsizetype>(file.sha256.size()))) {
        QFile::remove(part);
        return fail(tr("The download was damaged. Please try again."));
    }
    QFile::remove(final_path(file));  // one of the wrong size, or it would count as installed
    if (!QFile::rename(part, final_path(file))) return fail(tr("Can't write to %1.").arg(folder()));
    finished_bytes_ += static_cast<qint64>(file.size);
    queue_.pop_front();
    next();
}

void ModelDownloader::report() {
    const double seconds = static_cast<double>(since_report_.restart()) / 1000;
    if (seconds > 0.1) {
        const double now = static_cast<double>(std::exchange(received_, 0)) / seconds;
        speed_ = speed_ == 0 ? now : 0.85 * speed_ + 0.15 * now;
    }
    Q_EMIT progress(finished_bytes_ + (part_.isOpen() ? part_.size() : 0), total_bytes_, speed_);
}
