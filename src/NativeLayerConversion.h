#pragma once

#include "NativeColorSamples.h"
#include <span>
#include <string>
#include <vector>

namespace iiColorManager {
// One independently owned raster asset. Stable IDs identify the asset, not
// the layer references sharing it; callers must submit each asset only once.
struct NativeColorLayer final {
    std::string id;
    NativeColorSamples samples;
};
// Inputs and ICC bytes are borrowed for the synchronous operation. The
// caller resolves profiles, controls operation order and publishes results.
// Limits cover aggregate pixels, layer count and conservative working storage.
struct NativeLayerConversionRequest final {
    std::span<const NativeColorLayer> layers;
    DocumentColorMode sourceMode=DocumentColorMode::Rgb;
    NativeSampleDepth sourceDepth=NativeSampleDepth::U8;
    DocumentColorMode destinationMode=DocumentColorMode::Rgb;
    NativeSampleDepth destinationDepth=NativeSampleDepth::U8;
    const ProfileData* sourceProfile=nullptr;
    const ProfileData* destinationProfile=nullptr;
    RenderingIntent intent=RenderingIntent::RelativeColorimetric;
    bool blackPointCompensation=false;
    std::size_t maximumLayers=0,maximumPixels=0,maximumBytes=0;
    // Explicitly clip the RGB8 presentation only; native float narrowing
    // otherwise fails when a sample falls outside the integer domain.
    bool clipRgb8Preview=false;
};
// External orchestration of the sample codec and ICC transform. It returns
// all assets or an error without changing any input. Same-profile depth
// changes avoid a color transform; HDR narrowing must be decided by caller.
[[nodiscard]] IICOLORMANAGER_EXPORT ColorResult<std::vector<NativeColorLayer>>
convertNativeLayers(const NativeLayerConversionRequest&);
} // namespace iiColorManager
