#pragma once

#include <daisy_seed.h>
#include <perennis/runtime/control_mapper.hpp>

namespace perennis::firmware {

/**
 * Physical pin mapping profiles for Daisy Seed / Seed3 boards.
 *
 * SDMMC1 uses D1..D6 (PC11, PC10, PC9, PC8, PD2, PC12); all control profiles
 * strictly avoid D1..D6.
 */
struct BoardPinout {
    runtime::HardwareProfileId profile_id;
    uint8_t                    knob_count;
    daisy::Pin                 knob_pins[runtime::kMaxPhysicalKnobs];
    uint8_t                    toggle_count;
    daisy::Pin                 toggle_pins[runtime::kMaxPhysicalToggles];
    daisy::Pin                 footswitch_1_pin;
    daisy::Pin                 footswitch_2_pin;
    daisy::Pin                 led_1_pin;
    daisy::Pin                 led_2_pin;
    bool                       has_led_2;
};

inline BoardPinout GetBoardPinout() {
    using namespace daisy::seed;
    BoardPinout p{};
#if defined(PERENNIS_HW_PROFILE_TERRARIUM)
    p.profile_id       = runtime::HardwareProfileId::Terrarium;
    p.knob_count       = 6u;
    p.knob_pins[0]     = D16;
    p.knob_pins[1]     = D17;
    p.knob_pins[2]     = D18;
    p.knob_pins[3]     = D19;
    p.knob_pins[4]     = D20;
    p.knob_pins[5]     = D21;
    p.toggle_count     = 4u;
    p.toggle_pins[0]   = D10;
    p.toggle_pins[1]   = D9;
    p.toggle_pins[2]   = D8;
    p.toggle_pins[3]   = D7;
    p.footswitch_1_pin = D25;
    p.footswitch_2_pin = D26;
    p.led_1_pin        = D22;
    p.led_2_pin        = D23;
    p.has_led_2        = true;
#else
    p.profile_id       = runtime::HardwareProfileId::GenericSeed;
    p.knob_count       = 2u;
    p.knob_pins[0]     = D15;
    p.knob_pins[1]     = D16;
    p.toggle_count     = 1u;
    p.toggle_pins[0]   = D7;
    p.footswitch_1_pin = D25;
    p.footswitch_2_pin = D26;
    p.led_1_pin        = D22;
    p.led_2_pin        = D23;
    p.has_led_2        = false;
#endif
    return p;
}

} // namespace perennis::firmware
