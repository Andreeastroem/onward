// Pure combat formulas from docs/combat-spec.html#damage-model-and-formulas.
// Kept free of world state so the spec's reference tables can test them directly.
#pragma once

#include <cstdint>

namespace onward {

// docs/combat-spec.html#damage-model-and-formulas: "Minimum post-mitigation hit damage floor: 1".
inline constexpr std::int32_t kArmorFloor = 1;

// final_hit_damage = max(1, raw_hit_damage - flat_armor vs damage type)
constexpr std::int32_t final_hit_damage(std::int32_t raw_hit_damage, std::int32_t flat_armor) {
    const std::int32_t mitigated = raw_hit_damage - flat_armor;
    return mitigated < kArmorFloor ? kArmorFloor : mitigated;
}

// v1 damage channels. Armor is "flat reduction vs damage type", so each unit carries one
// armor value per channel.
enum class DamageChannel : std::uint8_t { Physical = 0, Siege = 1 };

}  // namespace onward
