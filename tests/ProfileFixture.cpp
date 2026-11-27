#include <lcms2.h>

#include <cstdio>
#include <vector>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#endif

// Emit a generated sRGB profile to the calling test's pipe; no profile files or OS discovery are used.
int main() {
#ifdef _WIN32
    if (_setmode(_fileno(stdout), _O_BINARY) == -1) return 1;
#endif
    auto* context = cmsCreateContext(nullptr, nullptr);
    if (!context) return 1;
    auto* profile = cmsCreate_sRGBProfileTHR(context);
    auto* description = cmsMLUalloc(context, 1);
    bool localized = profile && description && cmsMLUsetWide(description, "en", "US", L"\uc0c9\uc0c1 \ud504\ub85c\ud30c\uc77c") &&
        cmsWriteTag(profile, cmsSigProfileDescriptionTag, description);
    if (description) cmsMLUfree(description);
    cmsUInt32Number size = 0;
    bool ok = localized && cmsSaveProfileToMem(profile, nullptr, &size);
    std::vector<unsigned char> bytes(size);
    ok = ok && cmsSaveProfileToMem(profile, bytes.data(), &size);
    if (ok) ok = std::fwrite(bytes.data(), 1, size, stdout) == size;
    if (profile) cmsCloseProfile(profile);
    cmsDeleteContext(context);
    return ok ? 0 : 1;
}
