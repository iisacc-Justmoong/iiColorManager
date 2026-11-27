#include <iiColorManager>
#include <utility>

// The host supplies the ICC data and identifier; this example does not perform I/O.
iiColorManager::ColorResult<iiColorManager::ColorProfileDescriptor> describeProfile(
    std::string identifier, std::vector<std::uint8_t> bytes) {
    return iiColorManager::IccProfileParser{}.execute({std::move(identifier), std::move(bytes)});
}
