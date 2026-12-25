#pragma once

#include <daisy_seed.h>
#include <perennis/runtime/control_mapper.hpp>

namespace perennis::firmware {

/**
 * Physical pin mapping profiles for Daisy Seed / Seed3 boards.
 *
 * Notice SDMMC1 uses PC8..PC12 and PD2 (Daisy Seed pins D1..D6):
 *   - D1 (PC11) SDMMC1_D3
 *   - D2 (PC10) SDMMC1_D2
 *   - D3 (PC9)  SDMMC1_D1
 *   - D4 (PC8)  SDMMC1_D0
 *   - D5 (PD2)  SDMMC1_CMD
 *   - D6 (PC12) SDMMC1_CK
 *
 * Therefore all control pins in every profile strictly avoid D1..D6!
 * Terrarium pinout verified against bkshepherd/DaisySeedProjects
 * (guitar_pedal_terrarium.cpp):
 *   Knobs:       D16..D21 (6 pots)
 *   Toggles:     D10, D9, D8, D7 (4 switches)
 *   Footswitches:D25, D26 (2 switches)
 *   LEDs:        D22, D23 (2 LEDs)
 */
struct BoardPinout {
    runtime::HardwareProfileId profile_id;
    uint8_t                    knob_count;
    daisy::Pin                 knob_pins[runtime::kMaxPhysicalKnobs];
    uint8_t                    toggle_count;
    daisy::Pin                 toggle_pins[runtime::kMaxPhysicalToggles];
    daisy::Pin                 bypass_switch_pin;
    daisy::Pin                 next_effect_switch_pin;
    daisy::Pin                 status_led_pin;
};

inline BoardPinout GetBoardPinout() {
    using namespace daisy::seed;
    BoardPinout p{};
#if defined(PERENNIS_HW_PROFILE_TERRARIUM)
    p.profile_id             = runtime::HardwareProfileId::Terrarium;
    p.knob_count             = 6u;
    p.knob_pins[0]           = D16;
    p.knob_pins[1]           = D17;
    p.knob_pins[2]           = D18;
    p.knob_pins[3]           = D19;
    p.knob_pins[4]           = D20;
    p.knob_pins[5]           = D21;
    p.toggle_count           = 4u;
    p.toggle_pins[0]         = D10;
    p.toggle_pins[1]         = D9;
    p.toggle_pins[2]         = D8;
    p.toggle_pins[3]         = D7;
    p.bypass_switch_pin      = D25;
    p.next_effect_switch_pin = D26;
    p.status_led_pin         = D22;
#else
    /* GenericSeed: minimal safe pinout avoiding SDMMC1 (D1..D6) */
    p.profile_id             = runtime::HardwareProfileId::GenericSeed;
    p.knob_count             = 2u;
    p.knob_pins[0]           = D15;
    p.knob_pins[1]           = D16;
    p.toggle_count           = 1u;
    p.toggle_pins[0]         = D7;
    p.bypass_switch_pin      = D25;
    p.next_effect_switch_pin = D26;
    p.status_led_pin         = D22;
#endif
    return p;
}

} // namespace perennis::firmware
