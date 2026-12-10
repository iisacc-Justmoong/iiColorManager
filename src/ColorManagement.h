#pragma once

#include <iiColorManager/Export.h>
#include <array>
#include <cstdint>
#include <cstddef>
#include <expected>
#include <span>
#include <string>
#include <vector>

namespace iiColorManager {

/// A failure is returned to the caller; no input or external state is modified.
struct ColorManagementError { std::string message; };
template<class T> using ColorResult = std::expected<T, ColorManagementError>;

/// The bytes are owned by this value. The caller supplies the stable, nonempty ID.
struct ProfileData { std::string id; std::vector<std::uint8_t> bytes; };

enum class BuiltinProfileKind { Srgb, LabD50, GrayGamma, LinearSrgb };
// Explicit built-in profile construction, without looking up host profiles.
// Gray gamma is used only for GrayGamma. The result owns its bytes and ID;
// the caller chooses policy, lifetime, persistence and the output byte limit.
struct BuiltinProfileRequest {
    BuiltinProfileKind kind=BuiltinProfileKind::Srgb;
    std::string id;
    double grayGamma=2.2;
    std::size_t maximumBytes=0;
};
class IICOLORMANAGER_EXPORT BuiltinColorProfileFactory final {
public:
    // Creates a self-contained Little CMS profile in an isolated context.
    // Invalid parameters or a bounded allocation failure return an error.
    [[nodiscard]] ColorResult<ProfileData> execute(const BuiltinProfileRequest&) const;
};

/// Parsed ICC metadata. Description is UTF-8; signatures retain their four-byte ICC spelling.
struct ColorProfileDescriptor {
    std::string id, description, colorSpace, connectionSpace, deviceClass;
    double version = 0;
    unsigned channels = 0;
};

/// Parses caller-owned bytes without file access or process-global CMS state.
class IICOLORMANAGER_EXPORT IccProfileParser final {
public:
    /// Returns metadata or an error if the ID or ICC data is invalid.
    [[nodiscard]] ColorResult<ColorProfileDescriptor> execute(const ProfileData&) const;
};

/// A profile and its verified descriptor are stored together by value.
struct CatalogEntry { ProfileData profile; ColorProfileDescriptor descriptor; };
enum class CatalogAction { List, Find, Upsert, Remove };
/// The caller owns and persists the catalog; IDs are case-sensitive and unique.
struct CatalogRequest {
    std::vector<CatalogEntry> entries;
    CatalogAction action = CatalogAction::List;
    ProfileData profile;
    std::string id;
};
struct CatalogResult { std::vector<CatalogEntry> entries; };

/// Applies one catalog operation to a copy; no discovery or persistence is implicit.
class IICOLORMANAGER_EXPORT ColorProfileCatalog final {
public:
    /// Returns the new list, the selected entry, or an explicit validation error.
    [[nodiscard]] ColorResult<CatalogResult> execute(const CatalogRequest&) const;
};

enum class DocumentColorMode { Bitmap, Gray, Duotone, Indexed, Rgb, Cmyk, Lab, Multichannel };
enum class RenderingIntent { Perceptual, RelativeColorimetric, Saturation, AbsoluteColorimetric };

/// Per-document policy is data only. Profile IDs are resolved by the caller.
struct DocumentColorPolicy {
    std::string profileId;
    RenderingIntent intent = RenderingIntent::RelativeColorimetric;
    bool blackPointCompensation = false;
};

/// A piecewise-linear tone curve point: both coordinates must be finite in [0,1].
struct InkCurvePoint { double input = 0, output = 0; };
/// D50 Lab solid ink color and a monotonically ordered coverage curve.
/// The caller supplies the measurements; combining solids is an approximation.
struct Ink {
    std::string name;
    std::array<double, 3> lab{};
    std::vector<InkCurvePoint> curve;
};

/// Interleaved, unassociated samples; optional alpha is one normalized value per pixel.
/// RGB, Gray and ink amounts are [0,1]; Lab is L [0,100], a/b [-128,127].
/// Bitmap stores 0/1, Indexed stores integral palette indices, and Duotone stores
/// one normalized darkness value. Multichannel stores up to 56 `channels` ink
/// amounts; ICC transforms still require a profile with at most 15 channels.
/// The caller owns all buffers and coordinates access across threads.
struct ColorImage {
    std::uint32_t width = 0, height = 0;
    DocumentColorMode mode = DocumentColorMode::Rgb;
    unsigned channels = 0;
    std::vector<double> samples, alpha;
    std::vector<std::array<double, 3>> palette;
    std::vector<Ink> inks;
};
struct ColorDocument { ColorImage image; DocumentColorPolicy policy; };

struct ProfileAssignmentRequest { ColorDocument document; ProfileData profile; };
/// Assigns a compatible profile as metadata without recalculating any samples.
class IICOLORMANAGER_EXPORT ProfileAssignment final {
public:
    /// Returns an independent document or rejects an invalid or incompatible profile.
    [[nodiscard]] ColorResult<ColorDocument> execute(const ProfileAssignmentRequest&) const;
};

/// Profiles, pixels and options are explicit; the CMS does not retain their memory.
struct IccTransformRequest {
    ColorImage image;
    ProfileData sourceProfile, destinationProfile;
    DocumentColorMode destinationMode = DocumentColorMode::Rgb;
    RenderingIntent intent = RenderingIntent::RelativeColorimetric;
    bool blackPointCompensation = false;
};
/// Performs an ICC transform for native Gray, RGB, CMYK, Lab or multichannel data.
class IICOLORMANAGER_EXPORT IccColorTransform final {
public:
    /// Preserves alpha; incompatible profiles, unsupported directions and bad data fail.
    [[nodiscard]] ColorResult<ColorImage> execute(const IccTransformRequest&) const;
};
// A separate request and entry point keep the existing bounded transform ABI
// intact. Finite extended-range Gray/RGB input and output are never implicitly
// clipped. Extended input and output profiles must not use LUT transforms;
// bounded CMYK/Lab input may use its ordinary ICC transform.
struct IccExtendedTransformRequest { IccTransformRequest transform; };
class IICOLORMANAGER_EXPORT IccExtendedColorTransform final {
public:
    [[nodiscard]] ColorResult<ColorImage> execute(const IccExtendedTransformRequest&) const;
};

/// Conversion options. Indexed output requires a palette; Bitmap uses threshold.
/// Duotone and Multichannel require inks unless an ICC channel profile supplies
/// the color interpretation; Duotone always uses curves to map its single tone.
struct ColorModeRequest {
    ColorDocument document;
    ProfileData sourceProfile, destinationProfile;
    DocumentColorMode destinationMode = DocumentColorMode::Rgb;
    std::vector<std::array<double, 3>> palette;
    std::vector<Ink> inks;
    unsigned destinationChannels = 0;
    double bitmapThreshold = 0.5;
};
/// Converts an in-memory flattened image without modifying the original document.
class IICOLORMANAGER_EXPORT DocumentColorModeConverter final {
public:
    /// Returns a new image and policy; malformed inputs and unavailable ICC directions fail.
    [[nodiscard]] ColorResult<ColorDocument> execute(const ColorModeRequest&) const;
};

// Map process channels directly to caller-described spot inks without a
// profile round trip. RGB and gray brightness become complementary ink
// coverage; CMYK coverage is retained. Alpha is copied, not flattened. The
// caller owns the input image and ink definitions for this synchronous call,
// chooses all output limits, and controls publication and thread ordering.
struct ProcessToSpotRequest {
    const ColorImage* image=nullptr;
    std::span<const Ink> inks;
    std::size_t maximumPixels=0,maximumBytes=0;
};
class IICOLORMANAGER_EXPORT ProcessToSpotChannels final {
public:
    // Gray requires one ink, RGB three and CMYK four, in source order.
    // Invalid channels, ink definitions or resource limits return an error
    // without mutating any caller-owned data or accessing external resources.
    [[nodiscard]] ColorResult<ColorImage> execute(const ProcessToSpotRequest&) const;
};

/// Proofing profiles are explicit, including the display/output profile.
struct ProofRequest {
    ColorImage image;
    ProfileData sourceProfile, displayProfile, proofProfile;
    RenderingIntent intent = RenderingIntent::RelativeColorimetric;
    RenderingIntent proofIntent = RenderingIntent::RelativeColorimetric;
    bool blackPointCompensation = false;
};
/// Simulates the proofing device through an independent Little CMS context.
class IICOLORMANAGER_EXPORT SoftProofTransform final {
public:
    /// The result is RGB display data with the original alpha, or an error.
    [[nodiscard]] ColorResult<ColorImage> execute(const ProofRequest&) const;
};
/// Computes one byte per pixel, with 1 indicating the proof device gamut warning.
class IICOLORMANAGER_EXPORT GamutWarningMaskGenerator final {
public:
    /// Uses context-local alarm codes; an ordinary display color cannot collide with them.
    [[nodiscard]] ColorResult<std::vector<std::uint8_t>> execute(const ProofRequest&) const;
};

} // namespace iiColorManager
