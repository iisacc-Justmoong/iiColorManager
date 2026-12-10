#pragma once
#include "ColorManagement.h"
#include <array>
#include <cstddef>

namespace iiColorManager {
/// A caller-supplied linear-light sRGB simulation matrix. The caller owns all
/// profile/model choices and the borrowed image for the duration of execute.
struct ColorVisionRequest {
    const ColorImage& image;
    std::array<double,9> matrix;
    std::size_t maximumPixels = 0;
};
/// Applies one 3x3 color-vision model without mutating source pixels, querying
/// devices, using global state or retaining a pointer. Alpha is preserved;
/// malformed samples, matrices or exhausted budgets fail without a result.
class IICOLORMANAGER_EXPORT ColorVisionTransform final {
public:
    [[nodiscard]] ColorResult<ColorImage> execute(const ColorVisionRequest&) const;
};
} // namespace iiColorManager
