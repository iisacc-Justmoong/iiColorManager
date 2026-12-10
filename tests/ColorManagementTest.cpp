#include <iiColorManager/ColorManagement.h>
#include <lcms2.h>

#include <algorithm>
#include <cmath>
#include <iostream>
#include <future>
#include <limits>
#include <stdexcept>
#include <string>
#include <vector>

using namespace iiColorManager;

namespace {
void check(bool condition, const char* message) {
    if (!condition) throw std::runtime_error(message);
}
std::vector<std::uint8_t> serialize(cmsHPROFILE profile) {
    check(profile != nullptr, "test profile creation failed");
    cmsUInt32Number size = 0;
    check(cmsSaveProfileToMem(profile, nullptr, &size), "test profile size failed");
    std::vector<std::uint8_t> bytes(size);
    check(cmsSaveProfileToMem(profile, bytes.data(), &size), "test profile serialization failed");
    cmsCloseProfile(profile);
    return bytes;
}
bool near(double a, double b, double tolerance = 0.015) { return std::abs(a - b) < tolerance; }

// Small synthetic N-ink profile, generated in memory so tests never rely on OS profiles.
cmsInt32Number inkToLab(const cmsUInt16Number in[], cmsUInt16Number out[], void* cargo) {
    const auto n = *static_cast<unsigned*>(cargo);
    const double x = in[0] / 65535.0, y = in[1] / 65535.0;
    const double extra = n > 2 ? (in[2] + in[3]) / 65535.0 * 0.08 : 0;
    cmsCIELab lab{100 * (1 - .55 * x - .25 * y - extra), 40 * (x - y), 20 * (x + y)};
    cmsFloat2LabEncoded(out, &lab);
    return 1;
}
cmsInt32Number labToInk(const cmsUInt16Number in[], cmsUInt16Number out[], void* cargo) {
    const auto n = *static_cast<unsigned*>(cargo);
    cmsCIELab lab{};
    cmsLabEncoded2Float(&lab, in);
    const double darkness = std::clamp(1 - lab.L / 100, 0., 1.);
    for (unsigned i = 0; i < n; ++i) out[i] = static_cast<cmsUInt16Number>(darkness * 65535);
    return 1;
}
ProfileData inkProfile(const char* id, cmsColorSpaceSignature space, unsigned channels) {
    auto* profile = cmsCreateProfilePlaceholder(nullptr);
    check(profile, "ink profile allocation failed");
    cmsSetProfileVersion(profile, 4.3);
    cmsSetDeviceClass(profile, cmsSigOutputClass);
    cmsSetColorSpace(profile, space);
    cmsSetPCS(profile, cmsSigLabData);
    check(cmsWriteTag(profile, cmsSigMediaWhitePointTag, cmsD50_XYZ()), "ink white point failed");
    for (bool forward : {true, false}) {
        const unsigned in = forward ? channels : 3, out = forward ? 3 : channels;
        auto* pipe = cmsPipelineAlloc(nullptr, in, out);
        auto* clut = cmsStageAllocCLut16bit(nullptr, 5, in, out, nullptr);
        check(pipe && clut && cmsStageSampleCLut16bit(clut, forward ? inkToLab : labToInk, &channels, 0), "ink LUT creation failed");
        check(cmsPipelineInsertStage(pipe, cmsAT_END, cmsStageAllocToneCurves(nullptr, in, nullptr)) &&
              cmsPipelineInsertStage(pipe, cmsAT_END, clut) &&
              cmsPipelineInsertStage(pipe, cmsAT_END, cmsStageAllocToneCurves(nullptr, out, nullptr)), "ink LUT assembly failed");
        check(cmsWriteTag(profile, forward ? cmsSigAToB0Tag : cmsSigBToA0Tag, pipe), "ink LUT write failed");
        cmsPipelineFree(pipe);
    }
    return {id, serialize(profile)};
}
}

int main() try {
    const ProfileData srgb{"srgb", serialize(cmsCreate_sRGBProfile())};
    const ProfileData lab{"lab", serialize(cmsCreateLab4Profile(nullptr))};
    const auto spot = inkProfile("two-ink", cmsSig2colorData, 2);
    const auto cmyk = inkProfile("cmyk", cmsSigCmykData, 4);
    cmsToneCurve* curve = cmsBuildGamma(nullptr, 2.2);
    const cmsCIExyY white = *cmsD50_xyY();
    const ProfileData gray{"gray", serialize(cmsCreateGrayProfile(&white, curve))};
    const cmsCIExyY d65{0.3127, 0.3290, 1};
    const cmsCIExyYTRIPLE narrowPrimaries{{0.50, 0.33, 1}, {0.30, 0.50, 1}, {0.22, 0.20, 1}};
    cmsToneCurve* rgbCurves[]{curve, curve, curve};
    const ProfileData narrow{"narrow", serialize(cmsCreateRGBProfile(&d65, &narrowPrimaries, rgbCurves))};
    cmsFreeToneCurve(curve);

    auto parsed = IccProfileParser{}.execute(srgb);
    check(parsed && parsed->id == "srgb" && parsed->channels == 3 && parsed->colorSpace == "RGB ", "valid profile rejected");
    auto* localizedProfile = cmsCreate_sRGBProfile();
    auto* description = cmsMLUalloc(nullptr, 1);
    check(localizedProfile && description && cmsMLUsetWide(description, "en", "US", L"\uc0c9\uc0c1 \ud504\ub85c\ud30c\uc77c") &&
          cmsWriteTag(localizedProfile, cmsSigProfileDescriptionTag, description), "localized profile fixture failed");
    cmsMLUfree(description);
    auto localized = IccProfileParser{}.execute({"localized", serialize(localizedProfile)});
    check(localized && localized->description == "\xec\x83\x89\xec\x83\x81 \xed\x94\x84\xeb\xa1\x9c\xed\x8c\x8c\xec\x9d\xbc", "ICC description lost Unicode");
    check(!IccProfileParser{}.execute({"broken", {0, 1, 2}}), "truncated profile accepted");
    auto malformed = srgb;
    malformed.bytes[36] = 0;
    check(!IccProfileParser{}.execute(malformed), "corrupt ICC signature accepted");
    malformed = srgb;
    malformed.bytes[136] = malformed.bytes[137] = malformed.bytes[138] = malformed.bytes[139] = 255;
    check(!IccProfileParser{}.execute(malformed), "out-of-bounds ICC tag accepted");

    auto inserted = ColorProfileCatalog{}.execute({{}, CatalogAction::Upsert, srgb});
    check(inserted && inserted->entries.size() == 1, "catalog insertion failed");
    auto replaced = ColorProfileCatalog{}.execute({inserted->entries, CatalogAction::Upsert, srgb});
    check(replaced && replaced->entries.size() == 1, "catalog duplicated profile id");
    auto found = ColorProfileCatalog{}.execute({replaced->entries, CatalogAction::Find, {}, "srgb"});
    check(found && found->entries.size() == 1 && found->entries[0].profile.bytes == srgb.bytes, "catalog lookup failed");
    check(!ColorProfileCatalog{}.execute({replaced->entries, CatalogAction::Find, {}, "missing"}), "missing profile found");
    auto removed = ColorProfileCatalog{}.execute({replaced->entries, CatalogAction::Remove, {}, "srgb"});
    check(removed && removed->entries.empty(), "catalog removal failed");

    ColorImage rgb{2, 1, DocumentColorMode::Rgb, 3, {1,0,0, 0.2,0.4,0.6}, {0.4, 1}};
    ColorDocument doc{rgb, {"srgb"}};
    auto assigned = ProfileAssignment{}.execute({doc, srgb});
    check(assigned && assigned->image.samples == doc.image.samples && assigned->image.alpha == doc.image.alpha, "assignment changed samples");
    check(!ProfileAssignment{}.execute({doc, gray}), "assignment accepted incompatible profile");

    auto converted = IccColorTransform{}.execute({rgb, srgb, lab, DocumentColorMode::Lab});
    check(converted && near(converted->samples[0], 54.3, 0.8) && near(converted->samples[1], 80.8, 1.5), "sRGB red to D50 Lab failed");
    check(converted->alpha == rgb.alpha, "ICC transform changed alpha");
    auto roundtrip = IccColorTransform{}.execute({*converted, lab, srgb, DocumentColorMode::Rgb});
    check(roundtrip && near(roundtrip->samples[0], 1) && near(roundtrip->samples[4], 0.4), "ICC round trip failed");
    auto invalid = rgb;
    invalid.samples[0] = std::numeric_limits<double>::quiet_NaN();
    check(!IccColorTransform{}.execute({invalid, srgb, lab, DocumentColorMode::Lab}), "NaN sample accepted");
    check(!IccColorTransform{}.execute({rgb, gray, lab, DocumentColorMode::Lab}), "source profile mismatch accepted");
    ColorImage separated{1, 1, DocumentColorMode::Multichannel, 2, {0.2, 0.7}};
    auto spotLab = IccColorTransform{}.execute({separated, spot, lab, DocumentColorMode::Lab});
    check(spotLab && near(spotLab->samples[0], 71.5, 1.0), "two-channel ICC input scaling failed");
    auto spotBack = IccColorTransform{}.execute({*spotLab, lab, spot, DocumentColorMode::Multichannel});
    check(spotBack && spotBack->channels == 2 && spotBack->samples[0] > 0.1, "two-channel ICC output failed");
    ColorImage cmykImage{1, 1, DocumentColorMode::Cmyk, 4, {0.1, 0.2, 0.3, 0.4}};
    const ProfileData deviceLink{"link", serialize(cmsCreateInkLimitingDeviceLink(cmsSigCmykData, 300))};
    check(!ProfileAssignment{}.execute({{cmykImage, {}}, deviceLink}), "device-link profile assigned as a document color space");
    auto cmykLab = IccColorTransform{}.execute({cmykImage, cmyk, lab, DocumentColorMode::Lab});
    check(cmykLab && near(cmykLab->samples[0], 83.9, 1.0), "CMYK ICC input scaling failed");
    auto cmykBack = IccColorTransform{}.execute({*cmykLab, lab, cmyk, DocumentColorMode::Cmyk});
    check(cmykBack && cmykBack->samples.size() == 4 && cmykBack->samples[0] > 0.1, "CMYK ICC output failed");

    ColorModeRequest modeRequest{doc, srgb, gray, DocumentColorMode::Bitmap};
    auto bitmap = DocumentColorModeConverter{}.execute(modeRequest);
    check(bitmap && bitmap->image.mode == DocumentColorMode::Bitmap && bitmap->image.samples.size() == 2, "bitmap conversion failed");
    check((bitmap->image.samples[0] == 0 || bitmap->image.samples[0] == 1) && bitmap->image.alpha == rgb.alpha, "bitmap or alpha contract failed");
    modeRequest.destinationMode = DocumentColorMode::Indexed;
    modeRequest.destinationProfile = srgb;
    modeRequest.palette = {{{1,0,0}}, {{0,0,0}}, {{1,1,1}}};
    auto indexed = DocumentColorModeConverter{}.execute(modeRequest);
    check(indexed && indexed->image.samples[0] == 0 && indexed->image.palette.size() == 3, "indexed conversion failed");
    check(!DocumentColorModeConverter{}.execute({doc, srgb, srgb, DocumentColorMode::Indexed}), "missing palette accepted");

    Ink ink{"Black", {0,0,0}, {{0,0}, {1,1}}};
    const std::vector<Ink> processInks{{"Cyan",{55,-30,-40},{{0,0},{1,1}}},
                                      {"Magenta",{60,50,-10},{{0,0},{1,1}}},
                                      {"Yellow",{90,-5,80},{{0,0},{1,1}}}};
    const ColorImage nativeRgb{1,1,DocumentColorMode::Rgb,3,{1,.5,0},{.25}};
    const auto spotSeparation=ProcessToSpotChannels{}.execute({&nativeRgb,processInks,1,4096});
    check(spotSeparation && spotSeparation->mode==DocumentColorMode::Multichannel &&
          spotSeparation->samples==std::vector<double>({0,.5,1}) && spotSeparation->alpha==nativeRgb.alpha,
          "RGB process channels were not separated directly into complementary spot inks");
    const std::vector<Ink> fourInks{processInks[0],processInks[1],processInks[2],ink};
    const auto cmykSeparation=ProcessToSpotChannels{}.execute({&cmykImage,fourInks,1,4096});
    check(cmykSeparation && cmykSeparation->samples==cmykImage.samples &&
          !ProcessToSpotChannels{}.execute({&nativeRgb,processInks,1,8}),
          "CMYK spot separation or its output budget failed");
    modeRequest.destinationMode = DocumentColorMode::Duotone;
    modeRequest.destinationProfile = {};
    modeRequest.inks = {ink};
    auto duo = DocumentColorModeConverter{}.execute(modeRequest);
    check(duo && duo->image.mode == DocumentColorMode::Duotone && duo->image.inks.size() == 1, "duotone conversion failed");
    ColorModeRequest duoToRgb{*duo, {}, srgb, DocumentColorMode::Rgb};
    auto preview = DocumentColorModeConverter{}.execute(duoToRgb);
    check(preview && preview->image.samples.size() == 6 && near(preview->image.samples[0], preview->image.samples[1]), "duotone ink preview failed");
    modeRequest.destinationMode = DocumentColorMode::Multichannel;
    auto multi = DocumentColorModeConverter{}.execute(modeRequest);
    check(multi && multi->image.channels == 1 && multi->image.inks.size() == 1, "multichannel separation failed");
    auto multiPreview = DocumentColorModeConverter{}.execute({*multi, {}, srgb, DocumentColorMode::Rgb});
    check(multiPreview && multiPreview->image.samples.size() == 6, "multichannel ink preview failed");
    ColorImage manyInks{1, 1, DocumentColorMode::Multichannel, 56, std::vector<double>(56, 0), {}, {}, std::vector<Ink>(56, ink)};
    manyInks.samples[0] = 0.5;
    auto manyInkPreview = DocumentColorModeConverter{}.execute({{manyInks, {}}, {}, lab, DocumentColorMode::Lab});
    check(manyInkPreview && manyInkPreview->image.samples[0] > 0 && manyInkPreview->image.samples[0] < 100, "56 direct spot channels failed");
    check(!IccColorTransform{}.execute({manyInks, spot, lab, DocumentColorMode::Lab}), "ICC transform accepted incompatible 56-channel data");
    Ink secondInk{"Second", {50,30,10}, {{0,0}, {1,0.5}}};
    ColorImage duoIcc{1, 1, DocumentColorMode::Duotone, 1, {0.6}, {}, {}, {ink, secondInk}};
    auto duoLab = DocumentColorModeConverter{}.execute({{duoIcc, {"two-ink"}}, spot, lab, DocumentColorMode::Lab});
    check(duoLab && near(duoLab->image.samples[0], 59.5, 1.0), "duotone ICC curves failed");
    ColorModeRequest toIccMulti{doc, srgb, spot, DocumentColorMode::Multichannel};
    toIccMulti.inks = {ink, secondInk};
    auto iccMulti = DocumentColorModeConverter{}.execute(toIccMulti);
    check(iccMulti && near(iccMulti->image.samples[1], 2 * iccMulti->image.samples[0], 0.03), "ICC output did not invert ink curves");
    ColorImage grayDuo{2, 1, DocumentColorMode::Duotone, 1, {0, 1}, {}, {}, {ink}};
    auto grayDuoLab = DocumentColorModeConverter{}.execute({{grayDuo, {"gray"}}, gray, lab, DocumentColorMode::Lab});
    check(grayDuoLab && grayDuoLab->image.samples[0] > 98 && grayDuoLab->image.samples[3] < 2, "gray ICC ink polarity failed");

    auto proof = SoftProofTransform{}.execute({rgb, srgb, srgb, gray});
    check(proof && proof->samples.size() == rgb.samples.size() && proof->alpha == rgb.alpha, "soft proof failed");
    ColorImage warningImage{2, 1, DocumentColorMode::Rgb, 3, {1,0,0, 0.4,0.4,0.4}};
    auto mask = GamutWarningMaskGenerator{}.execute({warningImage, srgb, srgb, gray});
    check(mask && mask->size() == 2 && (*mask)[0] == 1 && (*mask)[1] == 0, "gamut mask did not distinguish red and neutral gray");
    auto colorMask = GamutWarningMaskGenerator{}.execute({warningImage, srgb, srgb, narrow});
    check(colorMask && (*colorMask)[0] == 1 && (*colorMask)[1] == 0, "RGB gamut mask did not distinguish red and neutral gray");
    auto otherThread = std::async(std::launch::async, [&] { return GamutWarningMaskGenerator{}.execute({warningImage, srgb, srgb, narrow}); });
    auto parallelMask = GamutWarningMaskGenerator{}.execute({warningImage, srgb, srgb, gray});
    auto parallelColorMask = otherThread.get();
    check(parallelMask && parallelColorMask && *parallelMask == *mask && *parallelColorMask == *colorMask, "concurrent gamut contexts interfered");
    check(!SoftProofTransform{}.execute({rgb, srgb, srgb, {"invalid", {1}}}), "bad proof profile accepted");
    std::cout << "ICC and document color contracts passed\n";
    return 0;
} catch (const std::exception& error) {
    std::cerr << error.what() << '\n';
    return 1;
}
