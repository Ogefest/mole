#pragma once

#include "OrtModel.h"
#include "SentencePiece.h"

#include "sdk/VisionModule.h"

#include <QJsonObject>

namespace mole::vision {

/// Family `siglip2`: SigLIP 2's image and text towers, which put a picture and a
/// description of one in the same space. The picture is scaled to `imageSize`
/// square without cropping and normalised to [-1, 1]; the text is tokenised in
/// tree from `tokenizer.model` to `textLength` ids; both towers' `pooler_output`
/// is taken to unit length. See ADR-0108.
class Siglip2Session final : public VisionSession
{
public:
    static Siglip2Session* open(const QJsonObject& parameters, const QString& directory, int threads, QString* errorOut);

    bool readText(const QImage& image, QList<VisionTextLine>* lines, QString* errorOut) override;
    bool embedImage(const QImage& image, QList<float>* vector, QString* errorOut) override;
    bool embedText(const QString& text, QList<float>* vector, QString* errorOut) override;

private:
    bool toUnit(const OrtModel::Output& out, QList<float>* vector, QString* errorOut) const;

    OrtModel m_image;
    OrtModel m_text;
    SentencePiece m_tokenizer;
    int m_imageSize = 224;
    int m_textLength = 64;
    int m_dimension = 768;
};

} // namespace mole::vision
