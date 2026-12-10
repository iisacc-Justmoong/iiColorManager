#include "ColorVision.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <new>
#include <stdexcept>

namespace iiColorManager {
ColorResult<ColorImage> ColorVisionTransform::execute(const ColorVisionRequest& request) const {
    const auto& source=request.image;
    const auto count=std::uint64_t(source.width)*source.height;
    if (!source.width || !source.height || source.mode!=DocumentColorMode::Rgb || source.channels!=3 ||
        !request.maximumPixels || count>request.maximumPixels || count>std::numeric_limits<std::size_t>::max()/3 ||
        source.samples.size()!=std::size_t(count)*3 || (!source.alpha.empty() && source.alpha.size()!=count) ||
        !std::ranges::all_of(request.matrix,[](double value){return std::isfinite(value);}) ||
        !std::ranges::all_of(source.samples,[](double value){return std::isfinite(value) && value>=0 && value<=1;}) ||
        !std::ranges::all_of(source.alpha,[](double value){return std::isfinite(value) && value>=0 && value<=1;}))
        return std::unexpected(ColorManagementError{"Invalid color-vision image, matrix or pixel budget"});
    try {
        auto output=source;
        const auto linear=[](double value) {return value<=0.04045 ? value/12.92 : std::pow((value+0.055)/1.055,2.4);};
        const auto encoded=[](double value) {
            value=std::clamp(value,0.,1.);
            return value<=0.0031308 ? 12.92*value : 1.055*std::pow(value,1./2.4)-0.055;
        };
        for (std::size_t pixel=0;pixel<std::size_t(count);++pixel) {
            if (!source.alpha.empty() && source.alpha[pixel]==0) continue;
            const auto offset=pixel*3;
            const std::array input{linear(source.samples[offset]),linear(source.samples[offset+1]),linear(source.samples[offset+2])};
            for (std::size_t row=0;row<3;++row) {
                const auto value=request.matrix[row*3]*input[0]+request.matrix[row*3+1]*input[1]+
                                 request.matrix[row*3+2]*input[2];
                if (!std::isfinite(value)) return std::unexpected(ColorManagementError{"Color-vision matrix overflows"});
                output.samples[offset+row]=encoded(value);
            }
        }
        return output;
    } catch (const std::bad_alloc&) {
        return std::unexpected(ColorManagementError{"Insufficient memory for color-vision simulation"});
    } catch (const std::length_error&) {
        return std::unexpected(ColorManagementError{"Color-vision image exceeds a container limit"});
    }
}
} // namespace iiColorManager
