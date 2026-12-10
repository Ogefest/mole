#include "Ppocr.h"

#include "ImageTensor.h"
#include "OcrText.h"

#include <QDir>
#include <QFile>

#include <cmath>

namespace mole::vision {
namespace {

    // Paddle's own normalisation: ImageNet's RGB mean and deviation applied to
    // a BGR image, channel for channel. ADR-0108 keeps it as it is.
    constexpr std::array<float, 3> kDetectionMean { 0.485f, 0.456f, 0.406f };
    constexpr std::array<float, 3> kDetectionDeviation { 0.229f, 0.224f, 0.225f };
    constexpr std::array<float, 3> kHalf { 0.5f, 0.5f, 0.5f };

    QString fileOf(const QJsonObject& parameters, const char* key, const QString& directory)
    {
        return QDir(directory).filePath(parameters.value(QLatin1String(key)).toString());
    }

} // namespace

PpocrSession* PpocrSession::open(const QJsonObject& parameters, const QString& directory, int threads, QString* errorOut)
{
    auto session = std::make_unique<PpocrSession>();
    if (!session->m_detection.load(fileOf(parameters, "detection", directory), threads, errorOut))
        return nullptr;
    if (!session->m_recognition.load(fileOf(parameters, "recognition", directory), threads, errorOut))
        return nullptr;

    QFile dictionary(fileOf(parameters, "dictionary", directory));
    if (!dictionary.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("%1 could not be read").arg(dictionary.fileName());
        return nullptr;
    }
    session->m_dictionary = parseDictionary(dictionary.readAll(), errorOut);
    if (session->m_dictionary.isEmpty())
        return nullptr;

    session->m_boxes.binaryThreshold = float(parameters.value(QStringLiteral("binaryThreshold")).toDouble(0.3));
    session->m_boxes.boxThreshold = float(parameters.value(QStringLiteral("boxThreshold")).toDouble(0.6));
    session->m_boxes.unclipRatio = float(parameters.value(QStringLiteral("unclipRatio")).toDouble(1.5));
    session->m_boxes.minBoxSide = parameters.value(QStringLiteral("minBoxSide")).toInt(3);
    session->m_maxSide = parameters.value(QStringLiteral("maxSide")).toInt(4000);
    session->m_lineHeight = parameters.value(QStringLiteral("lineHeight")).toInt(48);
    session->m_minLineWidth = parameters.value(QStringLiteral("minLineWidth")).toInt(320);
    session->m_minConfidence = float(parameters.value(QStringLiteral("minConfidence")).toDouble(0.5));
    return session.release();
}

bool PpocrSession::detect(const QImage& tile, QList<OrientedBox>* boxes, QString* errorOut)
{
    const int w = tile.width();
    const int h = tile.height();
    // The picture at its own size, scaled down only past the ceiling, each side
    // rounded to a multiple of 32 as the model's strides need.
    const double ratio = std::min(1.0, double(m_maxSide) / std::max(w, h));
    const int nh = std::max(32, int(std::lround(h * ratio / 32)) * 32);
    const int nw = std::max(32, int(std::lround(w * ratio / 32)) * 32);
    const std::vector<float> input
        = toTensor(scaledTo(tile, nw, nh), ChannelOrder::Bgr, kDetectionMean, kDetectionDeviation);
    OrtModel::Output map;
    if (!m_detection.run(input, { 1, 3, nh, nw }, {}, &map, errorOut))
        return false;
    if (map.shape.size() != 4 || map.shape[2] != nh || map.shape[3] != nw) {
        if (errorOut)
            *errorOut = QStringLiteral("the detection model answered a map of another size");
        return false;
    }
    const double sx = double(nw) / w;
    const double sy = double(nh) / h;
    for (OrientedBox box : boxesFromMap(map.values.data(), nw, nh, m_boxes)) {
        // Back to the picture's pixels. The two scales differ by at most the
        // rounding to 32, so the axis is carried over as it is.
        box.cx /= sx;
        box.cy /= sy;
        box.halfWidth /= sx;
        box.halfHeight /= sy;
        boxes->append(box);
    }
    return true;
}

bool PpocrSession::recognise(const QImage& line, QString* text, float* confidence, QString* errorOut)
{
    const int width = std::max(1, int(std::ceil(double(m_lineHeight) * line.width() / std::max(1, line.height()))));
    const int padded = std::max(m_minLineWidth, width);
    const std::vector<float> input
        = toTensor(scaledTo(line, width, m_lineHeight), ChannelOrder::Bgr, kHalf, kHalf, padded);
    OrtModel::Output out;
    if (!m_recognition.run(input, { 1, 3, m_lineHeight, padded }, {}, &out, errorOut))
        return false;
    if (out.shape.size() != 3) {
        if (errorOut)
            *errorOut = QStringLiteral("the recognition model answered a shape this code does not read");
        return false;
    }
    const Decoded decoded = ctcDecode(out.values.data(), int(out.shape[1]), int(out.shape[2]), m_dictionary);
    *text = decoded.text;
    *confidence = decoded.confidence;
    return true;
}

bool PpocrSession::readText(const QImage& image, QList<VisionTextLine>* lines, QString* errorOut)
{
    lines->clear();
    if (image.isNull()) {
        if (errorOut)
            *errorOut = QStringLiteral("there is no picture to read");
        return false;
    }
    const QImage rgb = image.convertToFormat(QImage::Format_RGB888);

    QList<OrientedBox> boxes;
    for (const Tile& tile : tilesFor(rgb.width(), rgb.height())) {
        QList<OrientedBox> found;
        if (!detect(rgb.copy(0, tile.top, rgb.width(), tile.bottom - tile.top), &found, errorOut))
            return false;
        for (OrientedBox box : found) {
            box.cy += tile.top;
            if (tile.ownedFrom <= box.cy && box.cy < tile.ownedTo)
                boxes.append(box);
        }
    }

    QList<VisionTextLine> read;
    QList<QRectF> bounds;
    for (const OrientedBox& box : std::as_const(boxes)) {
        QString text;
        float confidence = 0;
        if (!recognise(cutAlong(rgb, box), &text, &confidence, errorOut))
            return false;
        if (text.trimmed().isEmpty() || confidence < m_minConfidence)
            continue;
        VisionTextLine line;
        line.text = text;
        line.corners = box.corners();
        line.confidence = confidence;
        read.append(line);
        bounds.append(box.bounds());
    }
    for (const int i : readingOrder(bounds))
        lines->append(read.at(i));
    return true;
}

bool PpocrSession::embedImage(const QImage&, QList<float>*, QString* errorOut)
{
    if (errorOut)
        *errorOut = QStringLiteral("this model reads text; it does not describe pictures");
    return false;
}

bool PpocrSession::embedText(const QString&, QList<float>*, QString* errorOut)
{
    if (errorOut)
        *errorOut = QStringLiteral("this model reads text; it does not describe pictures");
    return false;
}

} // namespace mole::vision
