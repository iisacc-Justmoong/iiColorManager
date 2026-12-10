#include "NativeColorSamples.h"

#include <bit>
#include <cmath>
#include <limits>
#include <new>
#include <utility>

namespace iiColorManager {
namespace {
static_assert(sizeof(float)==4 && std::numeric_limits<float>::is_iec559);
ColorManagementError error(const char* text) {return {text};}
unsigned channels(DocumentColorMode mode) noexcept {
    switch (mode) {
    case DocumentColorMode::Gray:return 1;
    case DocumentColorMode::Rgb:case DocumentColorMode::Lab:return 3;
    case DocumentColorMode::Cmyk:return 4;
    default:return 0;
    }
}
unsigned byteWidth(NativeSampleDepth depth) noexcept {
    switch (depth) {
    case NativeSampleDepth::U8:return 1;
    case NativeSampleDepth::U16:return 2;
    case NativeSampleDepth::F32:return 4;
    }
    return 0;
}
bool multiply(std::size_t a,std::size_t b,std::size_t &out) noexcept {
    if (b && a>std::numeric_limits<std::size_t>::max()/b) return false;
    out=a*b;return true;
}
bool validDepth(DocumentColorMode mode,NativeSampleDepth depth) noexcept {
    return channels(mode) && byteWidth(depth) &&
        (depth!=NativeSampleDepth::F32 || mode==DocumentColorMode::Rgb || mode==DocumentColorMode::Gray);
}
double fromUnit(double value,DocumentColorMode mode,unsigned component) noexcept {
    return mode!=DocumentColorMode::Lab ? value : component==0 ? value*100 : value*255-128;
}
double toUnit(double value,DocumentColorMode mode,unsigned component) noexcept {
    return mode!=DocumentColorMode::Lab ? value : component==0 ? value/100 : (value+128)/255;
}
bool unit(double value) noexcept {return std::isfinite(value) && value>=0 && value<=1;}
std::uint32_t read(const std::uint8_t* bytes,unsigned width) noexcept {
    std::uint32_t value=0;for (unsigned i=0;i<width;++i) value|=std::uint32_t(bytes[i])<<(i*8);
    return value;
}
void write(std::uint8_t* bytes,unsigned width,std::uint32_t value) noexcept {
    for (unsigned i=0;i<width;++i) bytes[i]=std::uint8_t(value>>(i*8));
}
} // namespace

ColorResult<NativeSampleResult> NativeColorSampleCodec::execute(const NativeSampleRequest& request) const
{
    try {
        if (!request.maximumPixels || !request.maximumBytes) return std::unexpected(error("Native sample limits must be positive"));
        const bool decode=request.action==NativeSampleAction::Decode;
        if ((!decode && request.action!=NativeSampleAction::Encode) || (decode && !request.native) || (!decode && !request.image))
            return std::unexpected(error("Native sample input or action is invalid"));
        const auto width=decode ? request.native->width : request.image->width;
        const auto height=decode ? request.native->height : request.image->height;
        const auto mode=decode ? request.native->mode : request.image->mode;
        const auto depth=decode ? request.native->depth : request.depth;
        const bool hasAlpha=decode ? request.native->alpha : request.alpha;
        const auto countChannels=channels(mode),sampleBytes=byteWidth(depth);
        if (!width || !height || !validDepth(mode,depth)) return std::unexpected(error("Unsupported native color mode, depth or extent"));
        std::size_t count=0,interleaved=0,encodedBytes=0,decodedSamples=0,decodedBytes=0;
        if (!multiply(width,height,count) || count>request.maximumPixels ||
            !multiply(count,countChannels+unsigned(hasAlpha),interleaved) ||
            !multiply(interleaved,sampleBytes,encodedBytes) ||
            !multiply(count,countChannels+unsigned(hasAlpha),decodedSamples) ||
            !multiply(decodedSamples,sizeof(double),decodedBytes))
            return std::unexpected(error("Native color extent exceeds its limits"));
        if (decode) {
            if (request.native->bytes.size()!=encodedBytes || decodedBytes>request.maximumBytes)
                return std::unexpected(error("Invalid native sample storage or decode budget"));
            ColorImage image{width,height,mode,countChannels,{},{},{},{}};
            image.samples.reserve(count*countChannels);if (hasAlpha) image.alpha.reserve(count);
            const auto* input=request.native->bytes.data();
            for (std::size_t p=0;p<count;++p) for (unsigned c=0;c<countChannels+unsigned(hasAlpha);++c) {
                const auto bits=read(input,sampleBytes);input+=sampleBytes;
                const double value=depth==NativeSampleDepth::F32 ? double(std::bit_cast<float>(bits)) :
                    double(bits)/(depth==NativeSampleDepth::U8 ? 255. : 65535.);
                if (!std::isfinite(value) || (c==countChannels && !unit(value)))
                    return std::unexpected(error("Invalid native float or alpha sample"));
                if (c==countChannels) image.alpha.push_back(value);
                else image.samples.push_back(depth==NativeSampleDepth::F32 ? value : fromUnit(value,mode,c));
            }
            NativeSampleResult result;result.image=std::move(image);return result;
        }
        const auto& image=*request.image;
        if (image.channels!=countChannels || image.samples.size()!=count*countChannels ||
            (!image.alpha.empty() && image.alpha.size()!=count) || !image.palette.empty() || !image.inks.empty() ||
            encodedBytes>request.maximumBytes)
            return std::unexpected(error("Invalid native sample image or encode budget"));
        NativeColorSamples native{width,height,mode,depth,hasAlpha,{}};native.bytes.resize(encodedBytes);
        auto* output=native.bytes.data();
        for (std::size_t p=0;p<count;++p) {
            if (!hasAlpha && !image.alpha.empty() && image.alpha[p]!=1)
                return std::unexpected(error("Encoding without alpha would discard transparency"));
            for (unsigned c=0;c<countChannels+unsigned(hasAlpha);++c) {
                const bool alpha=c==countChannels;
                const double value=alpha ? (image.alpha.empty() ? 1 : image.alpha[p]) : image.samples[p*countChannels+c];
                if (!std::isfinite(value) || (alpha && !unit(value))) return std::unexpected(error("Invalid color or alpha sample"));
                std::uint32_t bits=0;
                if (depth==NativeSampleDepth::F32) {
                    if (std::abs(value)>std::numeric_limits<float>::max()) return std::unexpected(error("Float sample exceeds its range"));
                    bits=std::bit_cast<std::uint32_t>(static_cast<float>(value));
                } else {
                    const auto normalized=alpha ? value : toUnit(value,mode,c);
                    if (!unit(normalized)) return std::unexpected(error("Narrowing requires tone mapping or in-range samples"));
                    bits=std::uint32_t(std::llround(normalized*(depth==NativeSampleDepth::U8 ? 255. : 65535.)));
                }
                write(output,sampleBytes,bits);output+=sampleBytes;
            }
        }
        NativeSampleResult result;result.native=std::move(native);return result;
    } catch (const std::bad_alloc&) {return std::unexpected(error("Insufficient memory for native color samples"));}
}
} // namespace iiColorManager
