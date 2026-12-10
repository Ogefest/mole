#pragma once

#include <QImage>
#include <QList>
#include <QPointF>
#include <QRectF>

/// Where text is in an image, without OpenCV: what a detection model's
/// probability map becomes before anything is read. Written out in
/// docs/adr/0108-which-models-read-text-in-images-and-find-images-by-description.md
/// and measured by scripts/vision/measure_ocr.py, which this follows step for step.
namespace mole::vision {

/// A rectangle along a line of text's own axis.
struct OrientedBox
{
    double cx = 0;
    double cy = 0;
    /// The direction the text runs, unit length.
    double ux = 1;
    double uy = 0;
    /// Half the length along `u`, and half the height across it.
    double halfWidth = 0;
    double halfHeight = 0;
    float score = 0;

    /// The four corners, clockwise from the start of the top edge.
    QList<QPointF> corners() const;
    /// The axis-aligned rectangle that holds it: what reading order sorts by.
    QRectF bounds() const;
};

struct DetectionParameters
{
    float binaryThreshold = 0.3f;
    float boxThreshold = 0.6f;
    float unclipRatio = 1.5f;
    int minBoxSide = 3;
};

/// The connected components (8-connected) of `prob > binaryThreshold`, each as an
/// oriented rectangle in map pixels: its axis from the component's second
/// moments, its extent from projecting its pixels on that axis and the one
/// across it, widened by half a pixel, then grown on every side by
/// `w * h * unclipRatio / (2 (w + h))`. A component whose mean probability is
/// under boxThreshold, or that is under minBoxSide on a side, is dropped.
QList<OrientedBox> boxesFromMap(const float* prob, int width, int height, const DetectionParameters& parameters);

/// A band of a tall picture, read as a picture of its own. A box belongs to the
/// tile whose owned band holds its centre.
struct Tile
{
    int top = 0;
    int bottom = 0;
    int ownedFrom = 0;
    int ownedTo = 0;
};

/// One tile for a picture at most twice as tall as it is wide; otherwise tiles as
/// tall as it is wide, overlapping by a quarter of the width, each owning itself
/// less half the overlap at each inner edge.
QList<Tile> tilesFor(int width, int height);

/// Indices of `bounds` in reading order: by vertical centre, a line joining the
/// current band while its centre is inside the band's first line, and left to
/// right within a band.
QList<int> readingOrder(const QList<QRectF>& bounds);

/// The pixels of `box` cut from `image` along its axis, bilinear: a picture
/// round(2 halfWidth) by round(2 halfHeight). A box taller than wide is read
/// across its long side, so the result is always at least as wide as tall.
QImage cutAlong(const QImage& image, OrientedBox box);

} // namespace mole::vision
