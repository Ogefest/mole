#pragma once

#include <QColor>
#include <QImage>
#include <QQuickItem>
#include <QRect>
#include <QString>

#include <cstdlib>

namespace mole::test {

/// The same colour, give or take the rounding of a renderer putting a frame
/// together: a busy machine has been seen one step out on one channel. What shows
/// through a popup with no ground is a dozen steps away and more.
inline bool isGround(const QColor& seen, const QColor& ground)
{
    constexpr int kRounding = 2;
    return std::abs(seen.red() - ground.red()) <= kRounding
        && std::abs(seen.green() - ground.green()) <= kRounding
        && std::abs(seen.blue() - ground.blue()) <= kRounding;
}

/// How far in from `edge` along row `y` the ground begins, walking by `step`; `limit`
/// when it does not begin before that.
///
/// Where it goes on, and not the first pixel that matches: on a smoothed corner the
/// hairline is mixed with whatever is behind the popup, and that can be the ground's
/// colour by chance. See MOLE-565.
inline int groundBegins(const QImage& shot, int edge, int step, int y, const QColor& ground, int limit)
{
    constexpr int kInARow = 3;
    int run = 0;
    for (int inset = 0; inset < limit; ++inset) {
        run = isGround(shot.pixelColor(edge + step * inset, y), ground) ? run + 1 : 0;
        if (run == kInARow)
            return inset - kInARow + 1;
    }
    return limit;
}

/// The rectangle a popup covers, in window coordinates. Taken from the item its
/// contents hang off, because a Popup is not an item and cannot be asked.
inline QRect popupFrame(const QObject* popup)
{
    const auto* content = popup ? popup->property("contentItem").value<QQuickItem*>() : nullptr;
    const QQuickItem* frame = content ? content->parentItem() : nullptr;
    if (!frame)
        return {};
    return QRectF(frame->mapToScene(QPointF(0, 0)), QSizeF(frame->width(), frame->height())).toRect();
}

/// Walks the inside of a popup's edge in a grabbed frame and says where its ground
/// is missing, in words; empty when it is there all the way round.
///
/// A few pixels in, which is inside the hairline and outside where any row begins
/// its text, and not round the corners, which are curved. A line a single pixel high
/// is the divider between two entries and not something showing through. `except` is a
/// row that is drawn lit from edge to edge.
inline QString gapInTheGround(
    const QImage& shot, const QRect& frame, const QColor& ground, const QRect& except = {})
{
    constexpr int kInset = 3;
    constexpr int kCorner = 8;
    const QRect ring = frame.adjusted(kInset, kInset, -kInset, -kInset);
    const auto gapAt = [&](int x, int y) {
        if (except.contains(x, y) || isGround(shot.pixelColor(x, y), ground))
            return QString();
        return QStringLiteral("at %1,%2 of %3x%4 it is %5 and not %6")
            .arg(x - frame.left())
            .arg(y - frame.top())
            .arg(frame.width())
            .arg(frame.height())
            .arg(shot.pixelColor(x, y).name(), ground.name());
    };
    for (int x = ring.left() + kCorner; x <= ring.right() - kCorner; ++x) {
        for (const int y : { ring.top(), ring.bottom() }) {
            if (const QString gap = gapAt(x, y); !gap.isEmpty())
                return gap;
        }
    }
    for (int y = ring.top() + kCorner; y <= ring.bottom() - kCorner; ++y) {
        for (const int x : { ring.left(), ring.right() }) {
            const QString gap = gapAt(x, y);
            if (!gap.isEmpty() && !gapAt(x, y + 1).isEmpty())
                return gap;
        }
    }
    return {};
}

} // namespace mole::test
