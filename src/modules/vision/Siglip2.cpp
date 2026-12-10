#include "Siglip2.h"

#include "ImageTensor.h"

#include <QDir>
#include <QFile>

#include <cmath>

namespace mole::vision {
namespace {

    constexpr std::array<float, 3> kHalf { 0.5f, 0.5f, 0.5f };

    QString fileOf(const QJsonObject& parameters, const char* key, const QString& directory)
    {
        return QDir(directory).filePath(parameters.value(QLatin1String(key)).toString());
    }

} // namespace

Siglip2Session* Siglip2Session::open(const QJsonObject& parameters, const QString& directory, int threads, QString* errorOut)
{
    auto session = std::make_unique<Siglip2Session>();
    if (!session->m_image.load(fileOf(parameters, "image", directory), threads, errorOut))
        return nullptr;
    if (!session->m_text.load(fileOf(parameters, "text", directory), threads, errorOut))
        return nullptr;
    QFile tokenizer(fileOf(parameters, "tokenizer", directory));
    if (!tokenizer.open(QIODevice::ReadOnly)) {
        if (errorOut)
            *errorOut = QStringLiteral("%1 could not be read").arg(tokenizer.fileName());
        return nullptr;
    }
    if (!session->m_tokenizer.load(tokenizer.readAll(), errorOut))
        return nullptr;
    session->m_imageSize = parameters.value(QStringLiteral("imageSize")).toInt(224);
    session->m_textLength = parameters.value(QStringLiteral("textLength")).toInt(64);
    session->m_dimension = parameters.value(QStringLiteral("dimension")).toInt(768);
    return session.release();
}

bool Siglip2Session::toUnit(const OrtModel::Output& out, QList<float>* vector, QString* errorOut) const
{
    if (out.shape.size() != 2 || out.shape[1] != m_dimension) {
        if (errorOut)
            *errorOut = QStringLiteral("the model answered a vector of another size than the %1 it promised").arg(m_dimension);
        return false;
    }
    double norm = 0;
    for (const float v : out.values)
        norm += double(v) * v;
    norm = std::sqrt(norm);
    if (!(norm > 0)) {
        if (errorOut)
            *errorOut = QStringLiteral("the model answered a vector with no length");
        return false;
    }
    vector->clear();
    vector->reserve(m_dimension);
    for (const float v : out.values)
        vector->append(float(v / norm));
    return true;
}

bool Siglip2Session::embedImage(const QImage& image, QList<float>* vector, QString* errorOut)
{
    if (image.isNull()) {
        if (errorOut)
            *errorOut = QStringLiteral("there is no picture to describe");
        return false;
    }
    const std::vector<float> input
        = toTensor(scaledTo(image, m_imageSize, m_imageSize), ChannelOrder::Rgb, kHalf, kHalf);
    OrtModel::Output out;
    return m_image.run(input, { 1, 3, m_imageSize, m_imageSize }, "pooler_output", &out, errorOut)
        && toUnit(out, vector, errorOut);
}

bool Siglip2Session::embedText(const QString& text, QList<float>* vector, QString* errorOut)
{
    const QList<qint64> ids = m_tokenizer.encode(text, m_textLength);
    const std::vector<int64_t> input(ids.cbegin(), ids.cend());
    OrtModel::Output out;
    return m_text.run(input, { 1, m_textLength }, "pooler_output", &out, errorOut) && toUnit(out, vector, errorOut);
}

bool Siglip2Session::readText(const QImage&, QList<VisionTextLine>*, QString* errorOut)
{
    if (errorOut)
        *errorOut = QStringLiteral("this model describes pictures; it does not read text");
    return false;
}

} // namespace mole::vision
