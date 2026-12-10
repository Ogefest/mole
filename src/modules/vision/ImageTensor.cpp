#include "ImageTensor.h"

namespace mole::vision {

std::vector<float> toTensor(const QImage& image, ChannelOrder order, const std::array<float, 3>& mean,
    const std::array<float, 3>& deviation, int width)
{
    const QImage rgb = image.format() == QImage::Format_RGB888 ? image : image.convertToFormat(QImage::Format_RGB888);
    const int w = rgb.width();
    const int h = rgb.height();
    const int stride = width > 0 ? width : w;
    std::vector<float> out(size_t(3) * h * stride, 0.0f);
    const size_t plane = size_t(h) * stride;
    for (int y = 0; y < h; ++y) {
        const uchar* line = rgb.constScanLine(y);
        for (int x = 0; x < w && x < stride; ++x) {
            for (int c = 0; c < 3; ++c) {
                // Channel c of the tensor is red, green, blue for Rgb and blue,
                // green, red for Bgr.
                const int source = order == ChannelOrder::Rgb ? c : 2 - c;
                out[c * plane + size_t(y) * stride + x] = (line[x * 3 + source] / 255.0f - mean[c]) / deviation[c];
            }
        }
    }
    return out;
}

QImage scaledTo(const QImage& image, int width, int height)
{
    if (image.width() == width && image.height() == height)
        return image.convertToFormat(QImage::Format_RGB888);
    return image.convertToFormat(QImage::Format_RGB888)
        .scaled(width, height, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
}

} // namespace mole::vision
