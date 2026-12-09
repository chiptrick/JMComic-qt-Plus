#include "cover_art.h"

#include <QColor>
#include <QFont>
#include <QLinearGradient>
#include <QPainter>
#include <QPen>

namespace CoverArt {

QPixmap Render(const QString &title, const QSize &size, int seed)
{
    const int w = qMax(40, size.width());
    const int h = qMax(40, size.height());
    QPixmap pm(w, h);
    QPainter p(&pm);
    p.setRenderHint(QPainter::Antialiasing, true);

    const int hue = (qAbs(seed) * 47 + qAbs(qHash(title)) % 360) % 360;
    QColor a = QColor::fromHsv(hue, 58, 152);
    QColor b = QColor::fromHsv((hue + 26) % 360, 96, 74);
    QLinearGradient g(0, 0, w * 0.85, h);
    g.setColorAt(0.0, a);
    g.setColorAt(1.0, b);
    p.fillRect(QRect(0, 0, w, h), g);

    p.setPen(QPen(QColor(255, 255, 255, 10), 1.0));
    for (int x = -h; x < w; x += 16)
        p.drawLine(x, 0, x + h, h);

    QFont f = p.font();
    f.setPixelSize(int(h * 0.44));
    f.setWeight(QFont::DemiBold);
    p.setFont(f);
    p.setPen(QColor(255, 255, 255, 30));
    p.drawText(QRect(0, 0, w, h), Qt::AlignCenter, title.left(1));

    QLinearGradient scrim(0, h * 0.62, 0, h);
    scrim.setColorAt(0.0, QColor(0, 0, 0, 0));
    scrim.setColorAt(1.0, QColor(0, 0, 0, 120));
    p.fillRect(QRect(0, int(h * 0.6), w, h - int(h * 0.6)), scrim);
    return pm;
}

}  // namespace CoverArt
