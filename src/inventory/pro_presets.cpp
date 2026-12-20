// The pro players' inventories: data only (pro_presets.inc is written by tools/gen_pro_presets.py).
#include "inventory.hpp"

namespace inv {

const std::vector<ProPreset>& pro_presets() {
    static const std::vector<ProPreset> kPresets = {
#include "pro_presets.inc"
    };
    return kPresets;
}

} // namespace inv
