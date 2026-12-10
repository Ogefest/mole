#pragma once

#include <QImage>
#include <QJsonObject>
#include <QList>
#include <QPointF>
#include <QString>

/// The whole of what crosses between Mole and its vision module.
///
/// **Neural network models run in a module loaded at run time, not in a library
/// the application links.** ONNX Runtime is carried beside `mole-vision.so`, and a
/// Mole without the module -- a build that did not have the runtime -- starts, says
/// in `mole --plugins` why reading text in images and image search are not
/// available, and does everything else. The same shape ADR-0106 gave Parquet; see
/// ADR-0111.
///
/// **Keep this boundary narrow.** Nothing crosses it but this interface, Qt's own
/// value types and the four C functions below: pixels and strings in, text and
/// vectors out, nothing of ONNX Runtime's. Decoding stays in the host, through
/// QImageReader, so every format the application can show can be read and the
/// module never parses a file.
///
/// Changing anything here -- a method, its order, a parameter, a struct -- is
/// changing the ABI the module is built against: raise MOLE_VISION_MODULE_ABI with
/// it, and a module built against the old one is refused rather than called wrongly.
namespace mole {

/// One line of text read from an image.
struct VisionTextLine
{
    QString text;
    /// The rectangle it was read from, in the image's pixels: four corners,
    /// clockwise from the one at the start of the text's top edge. A rectangle and
    /// not a box, because text set at an angle is read along its own axis.
    QList<QPointF> corners;
    /// The mean probability of the characters kept, 0 to 1.
    float confidence = 0;
};

/// A model opened for use: one family's code over one installed model.
/// Implemented by the module. Not thread-safe: one session, one thread at a time.
class VisionSession
{
public:
    virtual ~VisionSession() = default;

    /// For a model of role `image-text`: the lines of text in `image`, in reading
    /// order -- top to bottom, then left to right within a band. False with a
    /// reason when the session cannot read text, or the image cannot be read.
    virtual bool readText(const QImage& image, QList<VisionTextLine>* lines, QString* errorOut) = 0;

    /// For a model of role `image-search`: what `image` shows, as a unit vector.
    virtual bool embedImage(const QImage& image, QList<float>* vector, QString* errorOut) = 0;

    /// For a model of role `image-search`: a description, in any language, as a
    /// unit vector in the same space as embedImage()'s.
    virtual bool embedText(const QString& text, QList<float>* vector, QString* errorOut) = 0;
};

} // namespace mole

/// Raised whenever VisionSession or VisionTextLine changes shape.
#define MOLE_VISION_MODULE_ABI 1

// What the module exports, by these names and with C linkage.
//
//   int mole_vision_module_abi()            MOLE_VISION_MODULE_ABI it was built with
//   int mole_vision_module_qt_version()     QT_VERSION it was built against
//   const char* mole_vision_module_runtime()  the ONNX Runtime version it carries
//   mole::VisionSession* mole_vision_module_open(const QJsonObject* entry,
//       const QString* directory, int threads, QString* errorOut)
//
// `entry` is the manifest entry the model was installed from (ModelEntry::toJson)
// and `directory` holds its files. `threads` is the intra-op thread count. A
// family the module does not implement, or files it cannot load, answer null with
// a reason. The session is destroyed through its virtual destructor, which lives
// in the module.
extern "C" {
using MoleVisionModuleAbiFn = int (*)();
using MoleVisionModuleQtVersionFn = int (*)();
using MoleVisionModuleRuntimeFn = const char* (*)();
using MoleVisionModuleOpenFn
    = mole::VisionSession* (*)(const QJsonObject* entry, const QString* directory, int threads, QString* errorOut);
}
