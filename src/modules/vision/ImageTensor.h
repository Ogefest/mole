#pragma once

#include <QImage>

#include <array>
#include <vector>

namespace mole::vision {

enum class ChannelOrder
{
    Rgb,
    Bgr,
};

/// `image` as a float tensor of shape [3, height, width], each value
/// `(v / 255 - mean[c]) / std[c]`, where c counts the channels in `order` --
/// so for Bgr, mean[0] applies to blue. That is PaddleOCR's convention, which
/// applies ImageNet's RGB figures to a BGR image, and ADR-0108 reproduces it as it
/// is. Columns from `image.width()` to `width` are left at zero, which is how a
/// recognition input is padded.
std::vector<float> toTensor(const QImage& image, ChannelOrder order, const std::array<float, 3>& mean,
    const std::array<float, 3>& deviation, int width = -1);

/// `image` scaled to exactly `width` by `height`, smoothly. The one scaling every
/// family uses, so the choice of filter is made once.
QImage scaledTo(const QImage& image, int width, int height);

} // namespace mole::vision
