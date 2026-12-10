#pragma once

#include "ColorManagement.h"
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

namespace iiColorManager {
// Interleaved, straight native channels with an optional final alpha sample.
// Integer samples are unsigned full-range; 16-bit and IEEE float32 values use
// little-endian bytes so persisted data is independent of the host. Lab uses
// L=[0,100], a/b=[-128,127]; integer encodings map those ranges linearly.
enum class NativeSampleDepth : std::uint8_t { U8=8,U16=16,F32=32 };
struct NativeColorSamples final {
    std::uint32_t width=0,height=0;
    DocumentColorMode mode=DocumentColorMode::Rgb;
    NativeSampleDepth depth=NativeSampleDepth::U8;
    bool alpha=false;
    std::vector<std::uint8_t> bytes;
};
enum class NativeSampleAction : std::uint8_t { Decode, Encode };
// The caller owns the input and serializes access until execute returns. Only
// the pointer matching action is read. Limits bound pixels and result storage;
// zero limits, malformed buffers and unsupported combinations are rejected.
struct NativeSampleRequest final {
    NativeSampleAction action=NativeSampleAction::Decode;
    const NativeColorSamples* native=nullptr;
    const ColorImage* image=nullptr;
    NativeSampleDepth depth=NativeSampleDepth::U8;
    bool alpha=false;
    std::size_t maximumPixels=0,maximumBytes=0;
};
struct NativeSampleResult final {
    std::optional<ColorImage> image;
    std::optional<NativeColorSamples> native;
};
// A deterministic value transformation. No profile lookup, color-space change,
// global state or input mutation occurs. HDR float RGB/gray samples are kept;
// narrowing out-of-range values fails until the caller supplies tone mapping.
class IICOLORMANAGER_EXPORT NativeColorSampleCodec final {
public:
    [[nodiscard]] ColorResult<NativeSampleResult> execute(const NativeSampleRequest&) const;
};
} // namespace iiColorManager
