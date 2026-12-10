#include "ColorManagement.h"

#include <lcms2.h>
#include <algorithm>
#include <array>
#include <cmath>
#include <climits>
#include <limits>
#include <memory>
#include <new>
#include <set>
#include <string_view>
#include <type_traits>

namespace iiColorManager {
namespace {

// Each invocation owns its context, profiles and transforms in dependency order.
struct ContextDeleter { void operator()(cmsContext p) const { if (p) cmsDeleteContext(p); } };
struct ProfileDeleter { void operator()(void* p) const { if (p) cmsCloseProfile(p); } };
struct TransformDeleter { void operator()(void* p) const { if (p) cmsDeleteTransform(p); } };
using Context = std::unique_ptr<std::remove_pointer_t<cmsContext>, ContextDeleter>;
using Profile = std::unique_ptr<void, ProfileDeleter>;
using Transform = std::unique_ptr<void, TransformDeleter>;

ColorManagementError error(std::string message) { return {std::move(message)}; }
bool unit(double v) { return std::isfinite(v) && v >= 0 && v <= 1; }
std::size_t pixels(const ColorImage& image) { return std::size_t(image.width) * image.height; }

// No implicit profile search or global error callback is installed.
Profile open(cmsContext context, const ProfileData& data) {
    if (data.id.empty() || data.bytes.size() < 132 || data.bytes.size() > std::numeric_limits<cmsUInt32Number>::max()) return {};
    const auto& b = data.bytes;
    const std::uint32_t declared = (std::uint32_t(b[0]) << 24) | (std::uint32_t(b[1]) << 16) | (std::uint32_t(b[2]) << 8) | b[3];
    if (declared < 132 || declared > b.size() || b[36] != 'a' || b[37] != 'c' || b[38] != 's' || b[39] != 'p') return {};
    const auto read32 = [&](std::size_t p) {
        return (std::uint32_t(b[p]) << 24) | (std::uint32_t(b[p + 1]) << 16) | (std::uint32_t(b[p + 2]) << 8) | b[p + 3];
    };
    const auto count = read32(128);
    if (count > (declared - 132) / 12) return {};
    const auto firstData = 132u + count * 12u;
    for (std::uint32_t i = 0; i < count; ++i) {
        const auto offset = read32(132u + i * 12u + 4u);
        const auto size = read32(132u + i * 12u + 8u);
        if (offset < firstData || offset > declared || size > declared - offset || size < 4) return {};
    }
    return Profile(cmsOpenProfileFromMemTHR(context, b.data(), declared));
}
std::string signature(std::uint32_t value) {
    std::string s(4, ' ');
    for (int i = 0; i < 4; ++i) s[i] = static_cast<char>((value >> (24 - i * 8)) & 255);
    return s;
}
// ICC text is Unicode. Convert the CMS wide representation without depending
// on the process locale; Windows may return UTF-16 surrogate pairs.
std::string profileDescription(cmsHPROFILE profile) {
    const auto length = cmsGetProfileInfo(profile, cmsInfoDescription, "en", "US", nullptr, 0);
    if (!length || length % sizeof(wchar_t)) return {};
    std::wstring wide(length / sizeof(wchar_t), L'\0');
    if (!cmsGetProfileInfo(profile, cmsInfoDescription, "en", "US", wide.data(), length)) return {};
    std::string result;
    for (std::size_t i = 0; i < wide.size(); ++i) {
        auto value = static_cast<std::uint32_t>(static_cast<std::make_unsigned_t<wchar_t>>(wide[i]));
        if (!value) break;
        if (value >= 0xd800 && value <= 0xdbff && i + 1 < wide.size()) {
            const auto low = static_cast<std::uint32_t>(static_cast<std::make_unsigned_t<wchar_t>>(wide[i + 1]));
            if (low >= 0xdc00 && low <= 0xdfff) {
                value = 0x10000 + ((value - 0xd800) << 10) + (low - 0xdc00);
                ++i;
            }
        }
        if ((value >= 0xd800 && value <= 0xdfff) || value > 0x10ffff) value = 0xfffd;
        if (value <= 0x7f) result.push_back(static_cast<char>(value));
        else if (value <= 0x7ff) {
            result.push_back(static_cast<char>(0xc0 | (value >> 6)));
            result.push_back(static_cast<char>(0x80 | (value & 0x3f)));
        } else if (value <= 0xffff) {
            result.push_back(static_cast<char>(0xe0 | (value >> 12)));
            result.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3f)));
            result.push_back(static_cast<char>(0x80 | (value & 0x3f)));
        } else {
            result.push_back(static_cast<char>(0xf0 | (value >> 18)));
            result.push_back(static_cast<char>(0x80 | ((value >> 12) & 0x3f)));
            result.push_back(static_cast<char>(0x80 | ((value >> 6) & 0x3f)));
            result.push_back(static_cast<char>(0x80 | (value & 0x3f)));
        }
    }
    return result;
}
ColorResult<ColorProfileDescriptor> describe(const ProfileData& data) {
    Context context(cmsCreateContext(nullptr, nullptr));
    if (!context) return std::unexpected(error("Cannot create color context"));
    auto profile = open(context.get(), data);
    if (!profile) return std::unexpected(error("Invalid ICC profile or empty ID"));
    const auto space = cmsGetColorSpace(profile.get());
    const auto n = cmsChannelsOfColorSpace(space);
    if (n < 1 || n > 15) return std::unexpected(error("Unsupported ICC data color space"));
    return ColorProfileDescriptor{data.id, profileDescription(profile.get()), signature(space),
        signature(cmsGetPCS(profile.get())), signature(cmsGetDeviceClass(profile.get())),
        cmsGetProfileVersion(profile.get()), static_cast<unsigned>(n)};
}

bool validInk(const Ink& ink) {
    if (ink.name.empty() || !std::isfinite(ink.lab[0]) || ink.lab[0] < 0 || ink.lab[0] > 100 ||
        !std::isfinite(ink.lab[1]) || ink.lab[1] < -128 || ink.lab[1] > 127 ||
        !std::isfinite(ink.lab[2]) || ink.lab[2] < -128 || ink.lab[2] > 127 || ink.curve.size() < 2 ||
        ink.curve.front().input != 0 || ink.curve.back().input != 1) return false;
    double previous = -1;
    for (const auto& p : ink.curve) {
        if (!unit(p.input) || !unit(p.output) || p.input <= previous) return false;
        previous = p.input;
    }
    return true;
}
bool validInks(const std::vector<Ink>& inks, unsigned maxCount = 56) {
    return !inks.empty() && inks.size() <= maxCount && std::all_of(inks.begin(), inks.end(), validInk);
}
double tone(const Ink& ink, double input) {
    auto next = std::lower_bound(ink.curve.begin(), ink.curve.end(), input,
        [](const InkCurvePoint& p, double value) { return p.input < value; });
    if (next == ink.curve.begin()) return next->output;
    if (next == ink.curve.end()) return ink.curve.back().output;
    const auto& before = *(next - 1);
    return before.output + (next->output - before.output) * (input - before.input) / (next->input - before.input);
}
// Curves need not be monotonic; choose the lowest input among equally close inverses.
double inverseTone(const Ink& ink, double output) {
    double bestInput = 0, bestError = std::numeric_limits<double>::infinity();
    for (std::size_t i = 1; i < ink.curve.size(); ++i) {
        const auto& a = ink.curve[i - 1];
        const auto& b = ink.curve[i];
        const double fraction = a.output == b.output ? 0 : std::clamp((output - a.output) / (b.output - a.output), 0., 1.);
        const double input = a.input + fraction * (b.input - a.input);
        const double delta = std::abs(a.output + fraction * (b.output - a.output) - output);
        if (delta < bestError) { bestError = delta; bestInput = input; }
    }
    return bestInput;
}

// Reject malformed arrays before performing size arithmetic or calling the CMM.
ColorResult<bool> validate(const ColorImage& image,bool extendedRange=false) {
    if (!image.width || !image.height || image.width > 16000000u / image.height) return std::unexpected(error("Invalid image dimensions"));
    unsigned expected = 0;
    switch (image.mode) {
    case DocumentColorMode::Bitmap: case DocumentColorMode::Gray:
    case DocumentColorMode::Duotone: case DocumentColorMode::Indexed: expected = 1; break;
    case DocumentColorMode::Rgb: case DocumentColorMode::Lab: expected = 3; break;
    case DocumentColorMode::Cmyk: expected = 4; break;
    case DocumentColorMode::Multichannel: expected = image.channels; break;
    default: return std::unexpected(error("Unknown document mode"));
    }
    const unsigned maxChannels = image.mode == DocumentColorMode::Multichannel ? 56 : 15;
    if (!expected || expected > maxChannels || image.channels != expected || image.samples.size() != pixels(image) * expected ||
        (!image.alpha.empty() && image.alpha.size() != pixels(image))) return std::unexpected(error("Invalid channel or buffer size"));
    if (!std::all_of(image.alpha.begin(), image.alpha.end(), unit)) return std::unexpected(error("Invalid alpha"));
    if (image.mode == DocumentColorMode::Indexed) {
        if (image.palette.empty() || image.palette.size() > 256) return std::unexpected(error("Indexed color requires 1 to 256 palette colors"));
        for (auto& color : image.palette) for (double v : color) if (!unit(v)) return std::unexpected(error("Invalid palette color"));
    }
    if (image.mode == DocumentColorMode::Duotone && !validInks(image.inks, 4)) return std::unexpected(error("Duotone requires 1 to 4 ink curves"));
    if (image.mode == DocumentColorMode::Multichannel && !image.inks.empty() &&
        (!validInks(image.inks) || image.inks.size() != expected)) return std::unexpected(error("Invalid multichannel inks"));
    for (std::size_t i = 0; i < image.samples.size(); ++i) {
        const auto v = image.samples[i];
        if (image.mode == DocumentColorMode::Lab) {
            if (!std::isfinite(v) || (i % 3 == 0 ? (v < 0 || v > 100) : (v < -128 || v > 127))) return std::unexpected(error("Invalid Lab sample"));
        } else if (image.mode == DocumentColorMode::Indexed) {
            if (!std::isfinite(v) || v < 0 || v >= static_cast<double>(image.palette.size()) || std::floor(v) != v) return std::unexpected(error("Invalid palette index"));
        } else if ((!unit(v) && !(extendedRange && std::isfinite(v) &&
                   (image.mode==DocumentColorMode::Rgb || image.mode==DocumentColorMode::Gray))) ||
                   (image.mode == DocumentColorMode::Bitmap && v != 0 && v != 1))
            return std::unexpected(error("Invalid color sample"));
    }
    return true;
}

// The data-space signature, not a profile's display name, determines compatibility.
ColorResult<unsigned> compatible(cmsHPROFILE profile, DocumentColorMode mode, unsigned channels) {
    if (cmsGetDeviceClass(profile) == cmsSigLinkClass || cmsGetDeviceClass(profile) == cmsSigNamedColorClass)
        return std::unexpected(error("Device-link and named-color profiles are not document color spaces"));
    const auto space = cmsGetColorSpace(profile);
    const int n = cmsChannelsOfColorSpace(space);
    bool ok = false;
    switch (mode) {
    case DocumentColorMode::Bitmap: case DocumentColorMode::Gray: ok = space == cmsSigGrayData; break;
    case DocumentColorMode::Indexed: case DocumentColorMode::Rgb: ok = space == cmsSigRgbData; break;
    case DocumentColorMode::Cmyk: ok = space == cmsSigCmykData; break;
    case DocumentColorMode::Lab: ok = space == cmsSigLabData; break;
    case DocumentColorMode::Duotone: case DocumentColorMode::Multichannel:
        ok = n > 0 && n <= 15 && (channels == 0 || static_cast<unsigned>(n) == channels) && space != cmsSigLabData && space != cmsSigXYZData; break;
    }
    if (!ok) return std::unexpected(error("ICC profile color space does not match document mode"));
    return static_cast<unsigned>(n);
}
unsigned intent(RenderingIntent value) {
    switch (value) {
    case RenderingIntent::Perceptual: return INTENT_PERCEPTUAL;
    case RenderingIntent::RelativeColorimetric: return INTENT_RELATIVE_COLORIMETRIC;
    case RenderingIntent::Saturation: return INTENT_SATURATION;
    case RenderingIntent::AbsoluteColorimetric: return INTENT_ABSOLUTE_COLORIMETRIC;
    }
    return UINT_MAX;
}
bool inkSpace(cmsHPROFILE profile) {
    // Little CMS uses percentages for CMY/CMYK and 5–15-channel formats,
    // but 1–4-channel MCH formats use [0,1]. Check the actual formatter type.
    const auto type = T_COLORSPACE(cmsFormatterForColorspaceOfProfile(profile, 0, true));
    return type == PT_CMY || type == PT_CMYK || (type >= PT_MCH5 && type <= PT_MCH15);
}
std::vector<double> cmmInput(const ColorImage& image, cmsHPROFILE profile) {
    auto values = image.samples;
    if (inkSpace(profile)) for (auto& value : values) value *= 100;
    return values;
}
void normalizeOutput(std::vector<double>& values, cmsHPROFILE profile, DocumentColorMode mode,bool extended=false) {
    if (inkSpace(profile)) for (auto& value : values) value /= 100;
    if (extended) return;
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (mode == DocumentColorMode::Lab) values[i] = std::clamp(values[i], i % 3 ? -128. : 0., i % 3 ? 127. : 100.);
        else values[i] = std::clamp(values[i], 0., 1.);
    }
}

// Shared implementation is a function, not an execution-object dependency.
ColorResult<ColorImage> transformImage(const IccTransformRequest& request,bool extendedRange=false) {
    if (auto valid = validate(request.image,extendedRange); !valid) return std::unexpected(valid.error());
    if (request.image.mode == DocumentColorMode::Bitmap || request.image.mode == DocumentColorMode::Indexed || request.image.mode == DocumentColorMode::Duotone ||
        request.destinationMode == DocumentColorMode::Bitmap || request.destinationMode == DocumentColorMode::Indexed || request.destinationMode == DocumentColorMode::Duotone)
        return std::unexpected(error("ICC transform requires native color channels"));
    const auto rendering = intent(request.intent);
    if (rendering == UINT_MAX) return std::unexpected(error("Invalid rendering intent"));
    Context context(cmsCreateContext(nullptr, nullptr));
    if (!context) return std::unexpected(error("Cannot create color context"));
    auto source = open(context.get(), request.sourceProfile);
    auto destination = open(context.get(), request.destinationProfile);
    if (!source || !destination) return std::unexpected(error("Invalid ICC profile"));
    auto sourceCount = compatible(source.get(), request.image.mode, request.image.channels);
    auto destinationCount = compatible(destination.get(), request.destinationMode, 0);
    if (!sourceCount) return std::unexpected(sourceCount.error());
    if (!destinationCount) return std::unexpected(destinationCount.error());
    const bool extendedInput=request.image.mode==DocumentColorMode::Rgb || request.image.mode==DocumentColorMode::Gray;
    if (extendedRange &&
        ((request.destinationMode!=DocumentColorMode::Rgb && request.destinationMode!=DocumentColorMode::Gray) ||
         (extendedInput && cmsIsCLUT(source.get(),rendering,LCMS_USED_AS_INPUT)) ||
         cmsIsCLUT(destination.get(),rendering,LCMS_USED_AS_OUTPUT)))
        return std::unexpected(error("Extended-range conversion requires Gray/RGB non-LUT profiles"));
    const auto sourceFormat = cmsFormatterForColorspaceOfProfile(source.get(), 0, true);
    const auto destinationFormat = cmsFormatterForColorspaceOfProfile(destination.get(), 0, true);
    const auto flags = request.blackPointCompensation ? cmsFLAGS_BLACKPOINTCOMPENSATION : 0;
    Transform transform(cmsCreateTransformTHR(context.get(), source.get(), sourceFormat, destination.get(), destinationFormat, rendering, flags));
    if (!transform) return std::unexpected(error("ICC profiles do not support the requested transform"));
    auto input = cmmInput(request.image, source.get());
    ColorImage output{request.image.width, request.image.height, request.destinationMode, *destinationCount, {}, {}, {}, {}};
    output.samples.resize(pixels(output) * output.channels);
    output.alpha = request.image.alpha;
    cmsDoTransform(transform.get(), input.data(), output.samples.data(), static_cast<cmsUInt32Number>(pixels(output)));
    normalizeOutput(output.samples, destination.get(), output.mode,extendedRange);
    if (!std::all_of(output.samples.begin(),output.samples.end(),[](double value) {return std::isfinite(value);}))
        return std::unexpected(error("ICC conversion returned non-finite color samples"));
    return output;
}

// Approximate solid-ink interaction in D50 XYZ; it is not a spectral press model.
std::array<double, 3> mixInks(const std::vector<Ink>& inks, const double* coverage, bool applyCurves) {
    const auto* white = cmsD50_XYZ();
    std::array<double, 3> result{white->X, white->Y, white->Z};
    const std::array<double, 3> reference{white->X, white->Y, white->Z};
    for (std::size_t i = 0; i < inks.size(); ++i) {
        const cmsCIELab lab{inks[i].lab[0], inks[i].lab[1], inks[i].lab[2]};
        cmsCIEXYZ xyz{};
        cmsLab2XYZ(white, &xyz, &lab);
        const std::array<double, 3> solid{xyz.X, xyz.Y, xyz.Z};
        const double amount = applyCurves ? tone(inks[i], coverage[i]) : coverage[i];
        for (unsigned c = 0; c < 3; ++c) result[c] *= 1 - amount * (1 - std::clamp(solid[c] / reference[c], 0., 1.));
    }
    cmsCIEXYZ xyz{result[0], result[1], result[2]};
    cmsCIELab lab{};
    cmsXYZ2Lab(white, &lab, &xyz);
    return {std::clamp(lab.L, 0., 100.), std::clamp(lab.a, -128., 127.), std::clamp(lab.b, -128., 127.)};
}
double distance(const std::array<double, 3>& a, const double* b) {
    double sum = 0;
    for (unsigned c = 0; c < 3; ++c) sum += (a[c] - b[c]) * (a[c] - b[c]);
    return sum;
}
// Coordinate search gives deterministic, approximate separations when no ICC is supplied.
std::vector<double> separate(const std::vector<Ink>& inks, const double* lab) {
    std::vector<double> values(inks.size(), 0);
    for (double step : {0.5, 0.25, 0.125, 0.0625, 0.03125}) {
        for (unsigned pass = 0; pass < 2; ++pass) for (std::size_t i = 0; i < inks.size(); ++i) {
            double best = values[i], score = distance(mixInks(inks, values.data(), true), lab);
            for (double candidate : {std::max(0., best - step), std::min(1., best + step)}) {
                values[i] = candidate;
                auto next = distance(mixInks(inks, values.data(), true), lab);
                if (next < score) { score = next; best = candidate; }
            }
            values[i] = best;
        }
    }
    return values;
}
ProfileData labProfile() {
    Context context(cmsCreateContext(nullptr, nullptr));
    Profile profile(context ? cmsCreateLab4ProfileTHR(context.get(), nullptr) : nullptr);
    cmsUInt32Number size = 0;
    if (!profile || !cmsSaveProfileToMem(profile.get(), nullptr, &size)) return {};
    ProfileData result{"iiColorManager-internal-D50-Lab", std::vector<std::uint8_t>(size)};
    if (!cmsSaveProfileToMem(profile.get(), result.bytes.data(), &size)) return {};
    return result;
}

// Decode the two storage-only modes before sending data to an ICC transform.
ColorImage expandStorageModes(const ColorImage& input) {
    ColorImage expanded = input;
    if (input.mode == DocumentColorMode::Bitmap) {
        expanded.mode = DocumentColorMode::Gray;
    } else if (input.mode == DocumentColorMode::Indexed) {
        expanded.mode = DocumentColorMode::Rgb;
        expanded.channels = 3;
        expanded.samples.clear();
        expanded.samples.reserve(pixels(input) * 3);
        for (double index : input.samples) {
            const auto& color = input.palette[static_cast<std::size_t>(index)];
            expanded.samples.insert(expanded.samples.end(), color.begin(), color.end());
        }
        expanded.palette.clear();
    }
    return expanded;
}
ColorResult<ColorImage> toLab(const ColorDocument& document, const ProfileData& sourceProfile) {
    auto image = expandStorageModes(document.image);
    const auto internalLab = labProfile();
    if (internalLab.bytes.empty()) return std::unexpected(error("Cannot create internal D50 Lab profile"));
    if (image.mode == DocumentColorMode::Duotone || image.mode == DocumentColorMode::Multichannel) {
        const bool duo = image.mode == DocumentColorMode::Duotone;
        if (!sourceProfile.bytes.empty()) {
            if (duo) {
                std::vector<double> values;
                values.reserve(pixels(image) * image.inks.size());
                for (double sample : image.samples) for (const auto& ink : image.inks) values.push_back(tone(ink, sample));
                image.channels = static_cast<unsigned>(image.inks.size());
                image.samples = std::move(values);
            } else if (!image.inks.empty()) {
                for (std::size_t p = 0; p < pixels(image); ++p)
                    for (unsigned c = 0; c < image.channels; ++c) image.samples[p * image.channels + c] = tone(image.inks[c], image.samples[p * image.channels + c]);
            }
            Context context(cmsCreateContext(nullptr, nullptr));
            auto profile = context ? open(context.get(), sourceProfile) : Profile{};
            if (!profile) return std::unexpected(error("Invalid source ICC profile"));
            // An ICC gray channel is brightness; spot channels are ink coverage.
            if (cmsGetColorSpace(profile.get()) == cmsSigGrayData)
                for (auto& value : image.samples) value = 1 - value;
            image.mode = DocumentColorMode::Multichannel;
            image.inks.clear();
            return transformImage({image, sourceProfile, internalLab, DocumentColorMode::Lab, document.policy.intent, document.policy.blackPointCompensation});
        }
        if (!validInks(image.inks, duo ? 4 : 56) || (!duo && image.inks.size() != image.channels))
            return std::unexpected(error("Spot color needs an ICC profile or matching ink definitions"));
        ColorImage result{image.width, image.height, DocumentColorMode::Lab, 3, {}, {}, {}, {}};
        result.alpha = image.alpha;
        result.samples.reserve(pixels(image) * 3);
        for (std::size_t p = 0; p < pixels(image); ++p) {
            std::vector<double> amounts(image.inks.size());
            if (duo) std::fill(amounts.begin(), amounts.end(), image.samples[p]);
            else std::copy_n(image.samples.begin() + p * image.channels, image.channels, amounts.begin());
            const auto lab = mixInks(image.inks, amounts.data(), true);
            result.samples.insert(result.samples.end(), lab.begin(), lab.end());
        }
        return result;
    }
    return transformImage({image, sourceProfile, internalLab, DocumentColorMode::Lab, document.policy.intent, document.policy.blackPointCompensation});
}

ColorResult<ColorImage> proofImage(const ProofRequest& request, bool warning, unsigned alarm) {
    if (auto valid = validate(request.image); !valid) return std::unexpected(valid.error());
    if (request.image.mode == DocumentColorMode::Bitmap || request.image.mode == DocumentColorMode::Indexed || request.image.mode == DocumentColorMode::Duotone)
        return std::unexpected(error("Proofing requires native color channels"));
    if (intent(request.intent) == UINT_MAX || intent(request.proofIntent) == UINT_MAX) return std::unexpected(error("Invalid rendering intent"));
    Context context(cmsCreateContext(nullptr, nullptr));
    if (!context) return std::unexpected(error("Cannot create color context"));
    auto source = open(context.get(), request.sourceProfile);
    auto display = open(context.get(), request.displayProfile);
    auto proof = open(context.get(), request.proofProfile);
    if (!source || !display || !proof) return std::unexpected(error("Invalid ICC profile"));
    auto sourceCount = compatible(source.get(), request.image.mode, request.image.channels);
    auto displayCount = compatible(display.get(), DocumentColorMode::Rgb, 3);
    if (!sourceCount) return std::unexpected(sourceCount.error());
    if (!displayCount) return std::unexpected(displayCount.error());
    if (warning) {
        std::array<cmsUInt16Number, cmsMAXCHANNELS> codes{};
        codes.fill(static_cast<cmsUInt16Number>(alarm));
        cmsSetAlarmCodesTHR(context.get(), codes.data());
    }
    const auto flags = cmsFLAGS_SOFTPROOFING | (warning ? cmsFLAGS_GAMUTCHECK : 0) |
        (request.blackPointCompensation ? cmsFLAGS_BLACKPOINTCOMPENSATION : 0);
    Transform transform(cmsCreateProofingTransformTHR(context.get(), source.get(),
        cmsFormatterForColorspaceOfProfile(source.get(), 0, true), display.get(), TYPE_RGB_DBL,
        proof.get(), intent(request.intent), intent(request.proofIntent), flags));
    if (!transform) return std::unexpected(error("ICC profiles do not support proofing"));
    auto input = cmmInput(request.image, source.get());
    ColorImage output{request.image.width, request.image.height, DocumentColorMode::Rgb, 3, {}, {}, {}, {}};
    output.alpha = request.image.alpha;
    output.samples.resize(pixels(output) * 3);
    cmsDoTransform(transform.get(), input.data(), output.samples.data(), static_cast<cmsUInt32Number>(pixels(output)));
    return output;
}
} // namespace

ColorResult<ColorProfileDescriptor> IccProfileParser::execute(const ProfileData& data) const { return describe(data); }

ColorResult<CatalogResult> ColorProfileCatalog::execute(const CatalogRequest& request) const {
    CatalogResult result{request.entries};
    std::set<std::string> ids;
    for (auto& entry : result.entries) {
        if (!ids.insert(entry.profile.id).second) return std::unexpected(error("Duplicate profile ID"));
        auto parsed = describe(entry.profile);
        if (!parsed) return std::unexpected(parsed.error());
        entry.descriptor = std::move(*parsed);
    }
    if (request.action == CatalogAction::List) return result;
    const auto& id = request.action == CatalogAction::Upsert ? request.profile.id : request.id;
    if (id.empty()) return std::unexpected(error("Profile ID is required"));
    auto it = std::find_if(result.entries.begin(), result.entries.end(), [&](const auto& e) { return e.profile.id == id; });
    if (request.action == CatalogAction::Upsert) {
        auto descriptor = describe(request.profile);
        if (!descriptor) return std::unexpected(descriptor.error());
        CatalogEntry entry{request.profile, std::move(*descriptor)};
        if (it == result.entries.end()) result.entries.push_back(std::move(entry));
        else *it = std::move(entry);
    } else if (request.action == CatalogAction::Find) {
        if (it == result.entries.end()) return std::unexpected(error("Profile ID not found"));
        auto entry = *it;
        result.entries = {std::move(entry)};
    } else if (request.action == CatalogAction::Remove) {
        if (it == result.entries.end()) return std::unexpected(error("Profile ID not found"));
        result.entries.erase(it);
    } else return std::unexpected(error("Unknown catalog action"));
    return result;
}

ColorResult<ColorDocument> ProfileAssignment::execute(const ProfileAssignmentRequest& request) const {
    if (auto valid = validate(request.document.image); !valid) return std::unexpected(valid.error());
    Context context(cmsCreateContext(nullptr, nullptr));
    auto profile = context ? open(context.get(), request.profile) : Profile{};
    if (!profile) return std::unexpected(error("Invalid ICC profile"));
    const auto& image = request.document.image;
    const unsigned count = image.mode == DocumentColorMode::Duotone ? static_cast<unsigned>(image.inks.size()) : image.channels;
    if (auto match = compatible(profile.get(), image.mode, count); !match) return std::unexpected(match.error());
    auto result = request.document;
    result.policy.profileId = request.profile.id;
    return result;
}
ColorResult<ColorImage> IccColorTransform::execute(const IccTransformRequest& request) const { return transformImage(request); }
ColorResult<ColorImage> IccExtendedColorTransform::execute(const IccExtendedTransformRequest& request) const {
    return transformImage(request.transform,true);
}

ColorResult<ProfileData> BuiltinColorProfileFactory::execute(const BuiltinProfileRequest& request) const {
    if (request.id.empty() || !request.maximumBytes || !std::isfinite(request.grayGamma) ||
        request.grayGamma<0.1 || request.grayGamma>10)
        return std::unexpected(error("Invalid built-in profile request"));
    try {
        Context context(cmsCreateContext(nullptr,nullptr));
        if (!context) return std::unexpected(error("Cannot create color context"));
        Profile profile;
        switch (request.kind) {
        case BuiltinProfileKind::Srgb:profile.reset(cmsCreate_sRGBProfileTHR(context.get()));break;
        case BuiltinProfileKind::LabD50:profile.reset(cmsCreateLab4ProfileTHR(context.get(),nullptr));break;
        case BuiltinProfileKind::LinearSrgb: {
            // Standard sRGB primaries and D65 white, but with a unit transfer
            // curve. This explicitly distinguishes linear HDR samples from
            // gamma-encoded 8/16-bit display values.
            const cmsCIExyY white{0.3127,0.3290,1.0};
            const cmsCIExyYTRIPLE primaries{{0.64,0.33,1.0},{0.30,0.60,1.0},{0.15,0.06,1.0}};
            using Curve=std::unique_ptr<cmsToneCurve,decltype(&cmsFreeToneCurve)>;
            Curve curve(cmsBuildGamma(context.get(),1.0),cmsFreeToneCurve);
            if (!curve) return std::unexpected(error("Cannot create linear RGB tone curve"));
            cmsToneCurve* curves[3]{curve.get(),curve.get(),curve.get()};
            profile.reset(cmsCreateRGBProfileTHR(context.get(),&white,&primaries,curves));
            break;
        }
        case BuiltinProfileKind::GrayGamma: {
            using Curve=std::unique_ptr<cmsToneCurve,decltype(&cmsFreeToneCurve)>;
            Curve curve(cmsBuildGamma(context.get(),request.grayGamma),cmsFreeToneCurve);
            if (!curve) return std::unexpected(error("Cannot create gray tone curve"));
            profile.reset(cmsCreateGrayProfileTHR(context.get(),cmsD50_xyY(),curve.get()));
            break;
        }
        default:return std::unexpected(error("Unknown built-in profile kind"));
        }
        cmsUInt32Number bytes=0;
        if (!profile || !cmsSaveProfileToMem(profile.get(),nullptr,&bytes) || !bytes || bytes>request.maximumBytes)
            return std::unexpected(error("Built-in profile exceeds its limit or cannot be encoded"));
        ProfileData output{request.id,std::vector<std::uint8_t>(bytes)};
        if (!cmsSaveProfileToMem(profile.get(),output.bytes.data(),&bytes) || bytes!=output.bytes.size())
            return std::unexpected(error("Cannot encode the built-in profile"));
        return output;
    } catch (const std::bad_alloc&) {return std::unexpected(error("Insufficient memory for built-in profile"));}
}

ColorResult<ColorDocument> DocumentColorModeConverter::execute(const ColorModeRequest& request) const {
    if (auto valid = validate(request.document.image); !valid) return std::unexpected(valid.error());
    if (!request.document.policy.profileId.empty() && request.document.policy.profileId != request.sourceProfile.id)
        return std::unexpected(error("Source profile does not match document policy"));
    if (!unit(request.bitmapThreshold)) return std::unexpected(error("Invalid bitmap threshold"));
    const auto destination = request.destinationMode;
    if (destination == DocumentColorMode::Duotone && !validInks(request.inks, 4)) return std::unexpected(error("Duotone requires 1 to 4 ink curves"));
    if (destination == DocumentColorMode::Multichannel && request.destinationProfile.bytes.empty() && !validInks(request.inks))
        return std::unexpected(error("Multichannel requires an ICC profile or ink definitions"));
    if (destination == DocumentColorMode::Multichannel && !request.inks.empty() && !validInks(request.inks))
        return std::unexpected(error("Invalid multichannel ink definitions"));
    if (destination == DocumentColorMode::Indexed) {
        if (request.palette.empty() || request.palette.size() > 256) return std::unexpected(error("Indexed output requires a palette"));
        for (const auto& color : request.palette) for (auto component : color) if (!unit(component)) return std::unexpected(error("Invalid palette color"));
    }
    if ((destination == DocumentColorMode::Duotone || destination == DocumentColorMode::Multichannel) && !request.destinationProfile.bytes.empty()) {
        Context context(cmsCreateContext(nullptr, nullptr));
        auto profile = context ? open(context.get(), request.destinationProfile) : Profile{};
        if (!profile) return std::unexpected(error("Invalid destination ICC profile"));
        const auto channels = !request.inks.empty() ? static_cast<unsigned>(request.inks.size()) : request.destinationChannels;
        if (auto match = compatible(profile.get(), destination, channels); !match) return std::unexpected(match.error());
    }
    const auto lab = toLab(request.document, request.sourceProfile);
    if (!lab) return std::unexpected(lab.error());
    ColorImage result;
    if (destination == DocumentColorMode::Duotone) {
        result = {lab->width, lab->height, destination, 1, {}, {}, {}, {}};
        result.alpha = lab->alpha;
        result.inks = request.inks;
        for (std::size_t p = 0; p < pixels(*lab); ++p) result.samples.push_back(std::clamp(1 - lab->samples[p * 3] / 100, 0., 1.));
    } else if (destination == DocumentColorMode::Multichannel && request.destinationProfile.bytes.empty()) {
        result = {lab->width, lab->height, destination, static_cast<unsigned>(request.inks.size()), {}, {}, {}, {}};
        result.alpha = lab->alpha;
        result.inks = request.inks;
        for (std::size_t p = 0; p < pixels(*lab); ++p) {
            auto values = separate(request.inks, lab->samples.data() + p * 3);
            result.samples.insert(result.samples.end(), values.begin(), values.end());
        }
    } else {
        auto nativeMode = destination == DocumentColorMode::Bitmap ? DocumentColorMode::Gray :
            destination == DocumentColorMode::Indexed ? DocumentColorMode::Rgb : destination;
        auto converted = transformImage({*lab, labProfile(), request.destinationProfile, nativeMode,
            request.document.policy.intent, request.document.policy.blackPointCompensation});
        if (!converted) return std::unexpected(converted.error());
        result = std::move(*converted);
        if (destination == DocumentColorMode::Bitmap) {
            result.mode = destination;
            for (auto& value : result.samples) value = value >= request.bitmapThreshold ? 1 : 0;
        } else if (destination == DocumentColorMode::Indexed) {
            result.mode = destination;
            result.channels = 1;
            result.palette = request.palette;
            std::vector<double> indices;
            indices.reserve(pixels(result));
            for (std::size_t p = 0; p < pixels(result); ++p) {
                std::size_t best = 0;
                double score = std::numeric_limits<double>::infinity();
                for (std::size_t i = 0; i < request.palette.size(); ++i) {
                    const auto d = distance(request.palette[i], result.samples.data() + p * 3);
                    if (d < score) { score = d; best = i; }
                }
                indices.push_back(static_cast<double>(best));
            }
            result.samples = std::move(indices);
        } else if (destination == DocumentColorMode::Multichannel) {
            Context context(cmsCreateContext(nullptr, nullptr));
            auto profile = context ? open(context.get(), request.destinationProfile) : Profile{};
            if (!profile) return std::unexpected(error("Invalid destination ICC profile"));
            if (cmsGetColorSpace(profile.get()) == cmsSigGrayData)
                for (auto& value : result.samples) value = 1 - value;
            if (!request.inks.empty()) {
                for (std::size_t p = 0; p < pixels(result); ++p)
                    for (unsigned c = 0; c < result.channels; ++c)
                        result.samples[p * result.channels + c] = inverseTone(request.inks[c], result.samples[p * result.channels + c]);
            }
            result.inks = request.inks;
        }
    }
    ColorDocument output{std::move(result), request.document.policy};
    output.policy.profileId = request.destinationProfile.id;
    return output;
}
ColorResult<ColorImage> ProcessToSpotChannels::execute(const ProcessToSpotRequest& request) const {
    try {
        if (!request.image || !request.maximumPixels || !request.maximumBytes)
            return std::unexpected(error("Missing process image or spot-channel limits"));
        const auto& image=*request.image;
        if (auto valid=validate(image); !valid) return std::unexpected(valid.error());
        if (image.mode!=DocumentColorMode::Gray && image.mode!=DocumentColorMode::Rgb &&
            image.mode!=DocumentColorMode::Cmyk)
            return std::unexpected(error("Spot separation requires Gray, RGB or CMYK process channels"));
        if (request.inks.size()!=image.channels ||
            !std::all_of(request.inks.begin(),request.inks.end(),validInk))
            return std::unexpected(error("Spot ink definitions must match the process channels"));
        const auto count=pixels(image);
        if (count>request.maximumPixels || image.samples.size()>request.maximumBytes/sizeof(double))
            return std::unexpected(error("Spot separation exceeds its output limit"));
        std::size_t bytes=image.samples.size()*sizeof(double);
        const auto add=[&](std::size_t amount) {
            if (bytes>request.maximumBytes || amount>request.maximumBytes-bytes) return false;
            bytes+=amount;return true;
        };
        if (image.alpha.size()>std::numeric_limits<std::size_t>::max()/sizeof(double) ||
            !add(image.alpha.size()*sizeof(double)) ||
            request.inks.size()>std::numeric_limits<std::size_t>::max()/sizeof(Ink) ||
            !add(request.inks.size()*sizeof(Ink)))
            return std::unexpected(error("Spot separation exceeds its output limit"));
        for (const auto& ink:request.inks)
            if (ink.curve.size()>std::numeric_limits<std::size_t>::max()/sizeof(InkCurvePoint) ||
                !add(ink.name.size()) || !add(ink.curve.size()*sizeof(InkCurvePoint)))
                return std::unexpected(error("Spot ink definitions exceed the output limit"));
        ColorImage output{image.width,image.height,DocumentColorMode::Multichannel,image.channels,{},{},{},{}};
        output.samples.resize(image.samples.size());
        const bool complementary=image.mode!=DocumentColorMode::Cmyk;
        std::transform(image.samples.begin(),image.samples.end(),output.samples.begin(),
            [complementary](double value) {return complementary ? 1.-value : value;});
        output.alpha=image.alpha;output.inks.assign(request.inks.begin(),request.inks.end());
        return output;
    } catch (const std::bad_alloc&) {return std::unexpected(error("Insufficient memory for spot separation"));}
}

ColorResult<ColorImage> SoftProofTransform::execute(const ProofRequest& request) const { return proofImage(request, false, 0); }
ColorResult<std::vector<std::uint8_t>> GamutWarningMaskGenerator::execute(const ProofRequest& request) const {
    // Little CMS's sampled 3-D gamut LUT can mark neutral colors outside the
    // zero-volume gray gamut. Compare the actual gray round trip in Lab instead.
    Context context(cmsCreateContext(nullptr, nullptr));
    auto proof = context ? open(context.get(), request.proofProfile) : Profile{};
    if (!proof) return std::unexpected(error("Invalid proof ICC profile"));
    auto display = open(context.get(), request.displayProfile);
    if (!display) return std::unexpected(error("Invalid display ICC profile"));
    if (auto match = compatible(display.get(), DocumentColorMode::Rgb, 3); !match) return std::unexpected(match.error());
    if (intent(request.intent) == UINT_MAX || intent(request.proofIntent) == UINT_MAX) return std::unexpected(error("Invalid rendering intent"));
    if (cmsGetColorSpace(proof.get()) == cmsSigGrayData) {
        const auto lab = labProfile();
        auto original = transformImage({request.image, request.sourceProfile, lab, DocumentColorMode::Lab, request.intent, request.blackPointCompensation});
        if (!original) return std::unexpected(original.error());
        auto gray = transformImage({request.image, request.sourceProfile, request.proofProfile, DocumentColorMode::Gray, request.proofIntent, request.blackPointCompensation});
        if (!gray) return std::unexpected(gray.error());
        auto roundtrip = transformImage({*gray, request.proofProfile, lab, DocumentColorMode::Lab, request.proofIntent, request.blackPointCompensation});
        if (!roundtrip) return std::unexpected(roundtrip.error());
        std::vector<std::uint8_t> mask(pixels(*original));
        for (std::size_t p = 0; p < mask.size(); ++p)
            mask[p] = distance({original->samples[p * 3], original->samples[p * 3 + 1], original->samples[p * 3 + 2]},
                               roundtrip->samples.data() + p * 3) > 1.0;
        return mask;
    }
    auto first = proofImage(request, true, 0);
    if (!first) return std::unexpected(first.error());
    auto second = proofImage(request, true, 65535);
    if (!second) return std::unexpected(second.error());
    std::vector<std::uint8_t> mask(pixels(*first));
    for (std::size_t p = 0; p < mask.size(); ++p) {
        for (unsigned c = 0; c < 3; ++c) {
            if (std::abs(first->samples[p * 3 + c] - second->samples[p * 3 + c]) > 0.001) { mask[p] = 1; break; }
        }
    }
    return mask;
}
} // namespace iiColorManager
