#include "icons.hpp"

#include <QDir>
#include <QFile>
#include <QIconEngine>
#include <QSaveFile>
#include <QStandardPaths>

#include <initializer_list>
#include <utility>

namespace icons {
namespace {

QIcon bundled(const QString& name, std::initializer_list<int> sizes) {
    QIcon icon;
    for (const int size : sizes) icon.addFile(QStringLiteral(":/icons/%1-%2.png").arg(name).arg(size), QSize(size, size));
    return icon;
}

QByteArray read(const QString& path) {
    QFile file(path);
    return file.open(QIODevice::ReadOnly) ? file.readAll() : QByteArray();
}

/// Pictures that also carry a theme name, which the panel prefers. Unlike
/// QIcon::fromTheme() it doesn't depend on Qt finding the name as well.
class NamedIcon : public QIconEngine {
public:
    NamedIcon(QString name, QIcon pictures) : name_(std::move(name)), pictures_(std::move(pictures)) {}

    QString iconName() override { return name_; }
    bool isNull() override { return false; }
    QIconEngine* clone() const override { return new NamedIcon(name_, pictures_); }
    QList<QSize> availableSizes(QIcon::Mode mode, QIcon::State state) override { return pictures_.availableSizes(mode, state); }
    QPixmap pixmap(const QSize& size, QIcon::Mode mode, QIcon::State state) override { return pictures_.pixmap(size, mode, state); }
    void paint(QPainter* painter, const QRect& area, QIcon::Mode mode, QIcon::State state) override {
        pictures_.paint(painter, area, Qt::AlignCenter, mode, state);
    }

private:
    QString name_;
    QIcon pictures_;
};

/// Where the desktop looks for it.
QString installed_path(const QString& name, const QString& kind) {
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
           QStringLiteral("/icons/hicolor/scalable/%1/%2.svg").arg(kind, name);
}

}  // namespace

QIcon app() { return bundled(QStringLiteral("captionear"), {16, 22, 24, 32, 48, 64, 128, 256}); }

QIcon tray(bool on) {
    const auto name = on ? QStringLiteral("captionear-symbolic") : QStringLiteral("captionear-off-symbolic");
    const auto pictures = bundled(name, {16, 22, 24, 32, 48});
    // A name is sent to the panel instead of a picture, so it has to exist.
    return QFile::exists(installed_path(name, QStringLiteral("status"))) ? QIcon(new NamedIcon(name, pictures)) : pictures;
}

bool install() {
    bool changed = false;
    for (const auto& [name, kind] : {std::pair{QStringLiteral("captionear"), QStringLiteral("apps")},
                                     std::pair{QStringLiteral("captionear-symbolic"), QStringLiteral("status")},
                                     std::pair{QStringLiteral("captionear-off-symbolic"), QStringLiteral("status")}}) {
        const auto path = installed_path(name, kind);
        const auto wanted = read(QStringLiteral(":/icons/%1.svg").arg(name));
        if (read(path) == wanted) continue;
        QSaveFile file(path);
        if (QDir().mkpath(QFileInfo(path).path()) && file.open(QIODevice::WriteOnly) && file.write(wanted) >= 0 && file.commit())
            changed = true;
    }
    return changed;
}

}  // namespace icons
