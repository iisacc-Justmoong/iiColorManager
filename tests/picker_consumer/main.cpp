#include <iiColorManager>
int main(){
    iiColorManager::Picker picker;
    auto color=iiColorManager::parseHex("#ff000080");
    auto invalidProfile = iiColorManager::IccProfileParser{}.execute({"invalid", {1, 2}});
    return !color || !picker.begin(*color) || picker.color()!=*color || iiColorManager::modes().size()!=9 || invalidProfile.has_value();
}
