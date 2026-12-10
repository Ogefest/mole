#include "OcrGeometry.h"

#include <QHash>

#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace mole::vision {

QList<QPointF> OrientedBox::corners() const
{
    // u along the text, v = (-uy, ux) down across it.
    const double vx = -uy;
    const double vy = ux;
    const auto at = [&](double a, double b) { return QPointF(cx + a * ux + b * vx, cy + a * uy + b * vy); };
    return { at(-halfWidth, -halfHeight), at(halfWidth, -halfHeight), at(halfWidth, halfHeight),
        at(-halfWidth, halfHeight) };
}

QRectF OrientedBox::bounds() const
{
    const double ex = std::abs(ux) * halfWidth + std::abs(uy) * halfHeight;
    const double ey = std::abs(uy) * halfWidth + std::abs(ux) * halfHeight;
    return QRectF(QPointF(cx - ex, cy - ey), QPointF(cx + ex, cy + ey));
}

QList<OrientedBox> boxesFromMap(const float* prob, int width, int height, const DetectionParameters& parameters)
{
    QList<OrientedBox> out;
    if (!prob || width <= 0 || height <= 0)
        return out;

    // Labels, 8-connected, by flood fill with an explicit stack: a map can be
    // 4000 pixels on a side, and recursion would not survive a paragraph.
    std::vector<int> label(size_t(width) * size_t(height), 0);
    struct Moments
    {
        double count = 0, sx = 0, sy = 0, sxx = 0, syy = 0, sxy = 0, score = 0;
    };
    std::vector<Moments> moments(1);
    std::vector<int> stack;
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const size_t start = size_t(y) * width + x;
            if (label[start] != 0 || !(prob[start] > parameters.binaryThreshold))
                continue;
            const int id = int(moments.size());
            moments.emplace_back();
            Moments& m = moments.back();
            label[start] = id;
            stack.assign(1, int(start));
            while (!stack.empty()) {
                const int at = stack.back();
                stack.pop_back();
                const int px = at % width;
                const int py = at / width;
                // Pixel centres, as the measurement takes them.
                const double cx = px + 0.5;
                const double cy = py + 0.5;
                m.count += 1;
                m.sx += cx;
                m.sy += cy;
                m.sxx += cx * cx;
                m.syy += cy * cy;
                m.sxy += cx * cy;
                m.score += prob[at];
                for (int dy = -1; dy <= 1; ++dy) {
                    const int ny = py + dy;
                    if (ny < 0 || ny >= height)
                        continue;
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = px + dx;
                        if ((dx == 0 && dy == 0) || nx < 0 || nx >= width)
                            continue;
                        const size_t next = size_t(ny) * width + nx;
                        if (label[next] == 0 && prob[next] > parameters.binaryThreshold) {
                            label[next] = id;
                            stack.push_back(int(next));
                        }
                    }
                }
            }
        }
    }

    // Each component's axis, then its extent along the axis and across it from a
    // second pass over the labels.
    struct Axis
    {
        double cx = 0, cy = 0, ux = 1, uy = 0;
        double a0 = std::numeric_limits<double>::max(), a1 = std::numeric_limits<double>::lowest();
        double b0 = std::numeric_limits<double>::max(), b1 = std::numeric_limits<double>::lowest();
        bool keep = false;
    };
    std::vector<Axis> axes(moments.size());
    const double minPixels = double(parameters.minBoxSide) * parameters.minBoxSide;
    for (size_t id = 1; id < moments.size(); ++id) {
        const Moments& m = moments[id];
        Axis& a = axes[id];
        if (m.count < minPixels || m.score / m.count < parameters.boxThreshold)
            continue;
        a.keep = true;
        a.cx = m.sx / m.count;
        a.cy = m.sy / m.count;
        const double covXX = m.sxx / m.count - a.cx * a.cx;
        const double covYY = m.syy / m.count - a.cy * a.cy;
        const double covXY = m.sxy / m.count - a.cx * a.cy;
        const double angle = 0.5 * std::atan2(2 * covXY, covXX - covYY);
        a.ux = std::cos(angle);
        a.uy = std::sin(angle);
    }
    for (int y = 0; y < height; ++y) {
        for (int x = 0; x < width; ++x) {
            const int id = label[size_t(y) * width + x];
            if (id == 0 || !axes[id].keep)
                continue;
            Axis& a = axes[id];
            const double dx = x + 0.5 - a.cx;
            const double dy = y + 0.5 - a.cy;
            const double along = dx * a.ux + dy * a.uy;
            const double across = -dx * a.uy + dy * a.ux;
            a.a0 = std::min(a.a0, along);
            a.a1 = std::max(a.a1, along);
            a.b0 = std::min(a.b0, across);
            a.b1 = std::max(a.b1, across);
        }
    }

    for (size_t id = 1; id < axes.size(); ++id) {
        const Axis& a = axes[id];
        if (!a.keep)
            continue;
        const double a0 = a.a0 - 0.5, a1 = a.a1 + 0.5, b0 = a.b0 - 0.5, b1 = a.b1 + 0.5;
        const double w = a1 - a0;
        const double h = b1 - b0;
        if (std::min(w, h) < parameters.minBoxSide)
            continue;
        const double grow = (w * h) * parameters.unclipRatio / (2 * (w + h));
        const double mx = (a0 + a1) / 2;
        const double my = (b0 + b1) / 2;
        OrientedBox box;
        box.cx = a.cx + mx * a.ux - my * a.uy;
        box.cy = a.cy + mx * a.uy + my * a.ux;
        box.ux = a.ux;
        box.uy = a.uy;
        box.halfWidth = w / 2 + grow;
        box.halfHeight = h / 2 + grow;
        box.score = float(moments[id].score / moments[id].count);
        out.append(box);
    }
    return out;
}

QList<Tile> tilesFor(int width, int height)
{
    if (height <= 2 * width)
        return { Tile { 0, height, 0, height } };
    const int tile = width;
    const int overlap = width / 4;
    QList<Tile> out;
    int top = 0;
    while (true) {
        const int bottom = std::min(height, top + tile);
        Tile t;
        t.top = top;
        t.bottom = bottom;
        t.ownedFrom = top == 0 ? 0 : top + overlap / 2;
        t.ownedTo = bottom == height ? height : bottom - overlap / 2;
        out.append(t);
        if (bottom == height)
            break;
        top = bottom - overlap;
    }
    return out;
}

QList<int> readingOrder(const QList<QRectF>& bounds)
{
    QList<int> byCentre(bounds.size());
    for (int i = 0; i < bounds.size(); ++i)
        byCentre[i] = i;
    std::stable_sort(byCentre.begin(), byCentre.end(),
        [&](int a, int b) { return bounds[a].center().y() < bounds[b].center().y(); });

    QList<QList<int>> bands;
    for (const int i : byCentre) {
        const double centre = bounds[i].center().y();
        if (!bands.isEmpty()) {
            const QRectF& first = bounds[bands.last().first()];
            if (first.top() <= centre && centre <= first.bottom()) {
                bands.last().append(i);
                continue;
            }
        }
        bands.append(QList<int> { i });
    }
    QList<int> out;
    for (QList<int>& band : bands) {
        std::stable_sort(band.begin(), band.end(), [&](int a, int b) { return bounds[a].left() < bounds[b].left(); });
        out += band;
    }
    return out;
}

QImage cutAlong(const QImage& image, OrientedBox box)
{
    if (box.halfHeight > box.halfWidth) {
        // Taller than wide: read across the long side, as Paddle does.
        const double ux = -box.uy;
        const double uy = box.ux;
        box.ux = ux;
        box.uy = uy;
        std::swap(box.halfWidth, box.halfHeight);
    }
    const int w = std::max(1, int(std::lround(2 * box.halfWidth)));
    const int h = std::max(1, int(std::lround(2 * box.halfHeight)));
    const QImage source = image.format() == QImage::Format_RGB888 ? image : image.convertToFormat(QImage::Format_RGB888);
    QImage out(w, h, QImage::Format_RGB888);
    if (out.isNull() || source.isNull())
        return {};

    // Output pixel (X, Y) comes from corner + X u + Y v, sampled at pixel centres.
    const double x0 = box.cx - box.halfWidth * box.ux + box.halfHeight * box.uy;
    const double y0 = box.cy - box.halfWidth * box.uy - box.halfHeight * box.ux;
    const int sw = source.width();
    const int sh = source.height();
    const auto pixel = [&](int x, int y, int channel) -> double {
        x = std::clamp(x, 0, sw - 1);
        y = std::clamp(y, 0, sh - 1);
        return source.constScanLine(y)[x * 3 + channel];
    };
    for (int Y = 0; Y < h; ++Y) {
        uchar* line = out.scanLine(Y);
        for (int X = 0; X < w; ++X) {
            const double sx = x0 + (X + 0.5) * box.ux - (Y + 0.5) * box.uy - 0.5;
            const double sy = y0 + (X + 0.5) * box.uy + (Y + 0.5) * box.ux - 0.5;
            const int ix = int(std::floor(sx));
            const int iy = int(std::floor(sy));
            const double fx = sx - ix;
            const double fy = sy - iy;
            for (int c = 0; c < 3; ++c) {
                const double top = pixel(ix, iy, c) * (1 - fx) + pixel(ix + 1, iy, c) * fx;
                const double bottom = pixel(ix, iy + 1, c) * (1 - fx) + pixel(ix + 1, iy + 1, c) * fx;
                line[X * 3 + c] = uchar(std::clamp(std::lround(top * (1 - fy) + bottom * fy), 0L, 255L));
            }
        }
    }
    return out;
}

} // namespace mole::vision
