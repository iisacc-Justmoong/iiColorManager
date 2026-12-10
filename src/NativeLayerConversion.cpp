#include "NativeLayerConversion.h"

#include <algorithm>
#include <limits>
#include <new>
#include <set>
#include <string_view>
#include <utility>

namespace iiColorManager {
namespace {
ColorManagementError error(const char* text) {return {text};}
unsigned channels(DocumentColorMode mode) noexcept {
    switch (mode) {
    case DocumentColorMode::Gray:return 1;
    case DocumentColorMode::Rgb:case DocumentColorMode::Lab:return 3;
    case DocumentColorMode::Cmyk:return 4;
    default:return 0;
    }
}
std::size_t width(NativeSampleDepth depth) noexcept {
    switch (depth) {
    case NativeSampleDepth::U8:return 1;
    case NativeSampleDepth::U16:return 2;
    case NativeSampleDepth::F32:return 4;
    }
    return 0;
}
bool add(std::size_t& total,std::size_t amount,std::size_t limit) noexcept {
    if (total>limit || amount>limit-total) return false;
    total+=amount;return true;
}
bool product(std::size_t a,std::size_t b,std::size_t& result) noexcept {
    if (b && a>std::numeric_limits<std::size_t>::max()/b) return false;
    result=a*b;return true;
}
} // namespace

ColorResult<std::vector<NativeColorLayer>> convertNativeLayers(const NativeLayerConversionRequest& request)
{
    try {
        const auto srcChannels=channels(request.sourceMode),dstChannels=channels(request.destinationMode);
        const auto srcWidth=width(request.sourceDepth),dstWidth=width(request.destinationDepth);
        if (!request.maximumLayers || !request.maximumPixels || !request.maximumBytes ||
            request.layers.size()>request.maximumLayers || !srcChannels || !dstChannels || !srcWidth || !dstWidth ||
            (request.sourceDepth==NativeSampleDepth::F32 && request.sourceMode!=DocumentColorMode::Rgb && request.sourceMode!=DocumentColorMode::Gray) ||
            (request.destinationDepth==NativeSampleDepth::F32 && request.destinationMode!=DocumentColorMode::Rgb && request.destinationMode!=DocumentColorMode::Gray))
            return std::unexpected(error("Invalid native layer conversion policy"));
        if (request.clipRgb8Preview && (request.destinationMode!=DocumentColorMode::Rgb || request.destinationDepth!=NativeSampleDepth::U8))
            return std::unexpected(error("Display clipping is valid only for an RGB8 preview"));
        const bool sameProfile=(!request.sourceProfile && !request.destinationProfile) ||
            (request.sourceProfile && request.destinationProfile && request.sourceProfile->id==request.destinationProfile->id &&
             request.sourceProfile->bytes==request.destinationProfile->bytes);
        const bool convert=request.sourceMode!=request.destinationMode || !sameProfile;
        if (convert && (!request.sourceProfile || !request.destinationProfile || request.sourceProfile->id.empty() ||
            request.destinationProfile->id.empty() || request.sourceProfile->bytes.empty() || request.destinationProfile->bytes.empty()))
            return std::unexpected(error("Explicit source and destination ICC profiles are required"));
        std::size_t containerBytes=0,profileBytes=0;
        if (!product(request.layers.size(),sizeof(NativeColorLayer)+256,containerBytes) ||
            !add(profileBytes,request.sourceProfile ? request.sourceProfile->bytes.size() : 0,request.maximumBytes) ||
            !add(profileBytes,request.sourceProfile ? request.sourceProfile->id.size() : 0,request.maximumBytes) ||
            !add(profileBytes,request.destinationProfile ? request.destinationProfile->bytes.size() : 0,request.maximumBytes) ||
            !add(profileBytes,request.destinationProfile ? request.destinationProfile->id.size() : 0,request.maximumBytes) ||
            containerBytes>request.maximumBytes)
            return std::unexpected(error("Native layer conversion exceeds its memory budget"));
        std::set<std::string_view> ids;
        std::size_t totalPixels=0,retained=containerBytes;
        std::vector<NativeColorLayer> output;output.reserve(request.layers.size());
        for (const auto& layer:request.layers) {
            const auto& native=layer.samples;
            if (layer.id.empty() || !ids.insert(layer.id).second || native.mode!=request.sourceMode || native.depth!=request.sourceDepth ||
                !native.width || !native.height)
                return std::unexpected(error("Native layer identities, extents or source encoding are inconsistent"));
            std::size_t count=0,outSamples=0,outBytes=0,inBytes=0;
            const auto srcStride=(srcChannels+unsigned(native.alpha))*srcWidth;
            const auto dstStride=(dstChannels+unsigned(native.alpha))*dstWidth;
            if (!product(native.width,native.height,count) || !add(totalPixels,count,request.maximumPixels) ||
                !product(count,dstChannels+unsigned(native.alpha),outSamples) || !product(outSamples,dstWidth,outBytes) ||
                !product(count,srcStride,inBytes) || native.bytes.size()!=inBytes ||
                inBytes>std::size_t(std::numeric_limits<std::ptrdiff_t>::max()) ||
                outBytes>std::size_t(std::numeric_limits<std::ptrdiff_t>::max()))
                return std::unexpected(error("Native layer conversion exceeds its work budget"));
            std::size_t peak=retained;
            if (!add(peak,outBytes,request.maximumBytes) || !add(peak,layer.id.size(),request.maximumBytes) ||
                (convert && !add(peak,profileBytes,request.maximumBytes)))
                return std::unexpected(error("Native layer conversion exceeds its memory budget"));
            // Each stripe is independent for an ICC pixel transform. Keeping
            // only one decoded stripe bounds temporary doubles even for a
            // large layer; the result buffer is owned by the returned value.
            const auto bytesPerPixel=srcStride+dstStride+
                (srcChannels+unsigned(native.alpha))*(convert ? 3*sizeof(double) : sizeof(double))+
                (convert ? (dstChannels+unsigned(native.alpha))*2*sizeof(double) : 0);
            const auto stripeCapacity=std::min<std::size_t>({count,16000000U,(request.maximumBytes-peak)/bytesPerPixel});
            if (!stripeCapacity) return std::unexpected(error("Native layer conversion has no stripe memory budget"));
            NativeColorSamples converted{native.width,native.height,request.destinationMode,request.destinationDepth,native.alpha,{}};
            converted.bytes.resize(outBytes);
            for (std::size_t start=0;start<count;) {
                const auto size=std::min(stripeCapacity,count-start);
                const auto begin=native.bytes.begin()+static_cast<std::ptrdiff_t>(start*srcStride);
                NativeColorSamples stripe{static_cast<std::uint32_t>(size),1,request.sourceMode,request.sourceDepth,native.alpha,
                    {begin,begin+static_cast<std::ptrdiff_t>(size*srcStride)}};
                auto decoded=NativeColorSampleCodec{}.execute({NativeSampleAction::Decode,&stripe,nullptr,request.sourceDepth,
                    native.alpha,size,request.maximumBytes-peak});
                if (!decoded) return std::unexpected(decoded.error());
                ColorImage image=std::move(*decoded->image);
                if (convert) {
                    IccTransformRequest input{std::move(image),*request.sourceProfile,*request.destinationProfile,
                        request.destinationMode,request.intent,request.blackPointCompensation};
                    auto transformed=request.sourceDepth==NativeSampleDepth::F32 || request.destinationDepth==NativeSampleDepth::F32
                        ? IccExtendedColorTransform{}.execute({std::move(input)}) : IccColorTransform{}.execute(input);
                    if (!transformed) return std::unexpected(transformed.error());
                    image=std::move(*transformed);
                }
                if (request.clipRgb8Preview) for (auto& sample:image.samples) sample=std::clamp(sample,0.,1.);
                auto encoded=NativeColorSampleCodec{}.execute({NativeSampleAction::Encode,nullptr,&image,request.destinationDepth,
                    native.alpha,size,request.maximumBytes-peak});
                if (!encoded) return std::unexpected(encoded.error());
                std::copy(encoded->native->bytes.begin(),encoded->native->bytes.end(),
                          converted.bytes.begin()+static_cast<std::ptrdiff_t>(start*dstStride));
                start+=size;
            }
            if (!add(retained,outBytes,request.maximumBytes) ||
                !add(retained,layer.id.size(),request.maximumBytes))
                return std::unexpected(error("Native layer conversion exceeds its memory budget"));
            output.push_back({layer.id,std::move(converted)});
        }
        return output;
    } catch (const std::bad_alloc&) {return std::unexpected(error("Insufficient memory for native layer conversion"));}
}
} // namespace iiColorManager
