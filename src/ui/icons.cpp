#include "icons.hpp"

namespace icons {

QIcon bundled(const QString& name, std::initializer_list<int> sizes) {
    QIcon icon;
    for (const int size : sizes) icon.addFile(QStringLiteral(":/icons/%1-%2.png").arg(name).arg(size), QSize(size, size));
    return icon;
}

QIcon app() { return bundled(QStringLiteral("captionear"), {16, 22, 24, 32, 48, 64, 128, 256}); }

}  // namespace icons
