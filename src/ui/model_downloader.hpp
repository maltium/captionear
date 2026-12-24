#pragma once

#include "models.hpp"

#include <QElapsedTimer>
#include <QFile>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>
#include <QTimer>

#include <deque>
#include <thread>

class QNetworkReply;

/// Fetches model files one after another. What has arrived is kept in a .part
/// file, so a download that is stopped, or whose connection drops, carries on
/// where it was. A file only gets its real name once its checksum is right.
/// Can be moved to a thread of its own, so a slow disk never holds up the rest.
class ModelDownloader : public QObject {
    Q_OBJECT
public:
    explicit ModelDownloader(QObject* parent = nullptr);
    ~ModelDownloader() override;

    /// Files that are already there are skipped.
    void start(const std::vector<captionear::ModelFile>& files);
    void stop();
    [[nodiscard]] bool active() const { return active_; }

    /// How much of a file is here already.
    [[nodiscard]] static qint64 present(const captionear::ModelFile& file);

Q_SIGNALS:
    void progress(qint64 done, qint64 total, double bytes_per_second);
    void checking();
    void stopped();
    void finished();
    void failed(const QString& reason);

private:
    void next();
    void request();
    void receive();
    void reply_finished();
    void verify();
    void verified(const QByteArray& sha256);
    void fail(const QString& reason);
    void report();

    // Children, so that they move to another thread along with this.
    QNetworkAccessManager network_{this};
    QPointer<QNetworkReply> reply_;
    std::deque<captionear::ModelFile> queue_;  // the first is in progress
    QFile part_{this};
    bool active_ = false;
    int attempts_ = 0;  // since anything last arrived
    qint64 finished_bytes_ = 0;
    qint64 total_bytes_ = 0;
    QTimer retry_{this};

    QTimer reporting_{this};
    QElapsedTimer since_report_;
    qint64 received_ = 0;  // since the last report
    double speed_ = 0;

    int run_ = 0;  // goes up at every stop, so that a late checksum isn't taken for another file's
    std::jthread checker_;
};
