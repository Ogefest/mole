#pragma once

#include "OcrGeometry.h"
#include "OrtModel.h"

#include "sdk/VisionModule.h"

#include <QJsonObject>
#include <QStringList>

namespace mole::vision {

/// Family `ppocr`: PaddleOCR's detection and recognition pair, read the way
/// ADR-0108 measured. Detection at the image's own size (scaled down only past
/// `maxSide`), oriented rectangles from the probability map, each line cut along
/// its axis and read at `lineHeight`, greedy CTC against the dictionary. A picture
/// more than twice as tall as it is wide is read in tiles.
class PpocrSession final : public VisionSession
{
public:
    /// Null with a reason when a file the entry names cannot be loaded.
    static PpocrSession* open(const QJsonObject& parameters, const QString& directory, int threads, QString* errorOut);

    bool readText(const QImage& image, QList<VisionTextLine>* lines, QString* errorOut) override;
    bool embedImage(const QImage& image, QList<float>* vector, QString* errorOut) override;
    bool embedText(const QString& text, QList<float>* vector, QString* errorOut) override;

private:
    /// The boxes in one tile, in the tile's own pixels.
    bool detect(const QImage& tile, QList<OrientedBox>* boxes, QString* errorOut);
    bool recognise(const QImage& line, QString* text, float* confidence, QString* errorOut);

    OrtModel m_detection;
    OrtModel m_recognition;
    QStringList m_dictionary;
    DetectionParameters m_boxes;
    int m_maxSide = 4000;
    int m_lineHeight = 48;
    int m_minLineWidth = 320;
    float m_minConfidence = 0.5f;
};

} // namespace mole::vision
