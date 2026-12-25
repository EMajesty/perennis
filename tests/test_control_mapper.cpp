#include <perennis/runtime/control_mapper.hpp>

#include <cassert>
#include <cmath>
#include <cstdio>

using namespace perennis::runtime;

namespace {

const char* const kModes[] = {"LP", "BP", "HP"};

const PerennisParamDesc kTestParams[] = {
    {10u, "Cutoff",   "CUT", "Hz", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LOG,    PERENNIS_ROLE_TONE,     PERENNIS_PARAM_FLAG_AUTOMATABLE, 50.0f,  10000.0f, 1000.0f, 0.0f, 0u, nullptr},
    {11u, "Mix",      "MIX", "%",  PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MIX,      PERENNIS_PARAM_FLAG_AUTOMATABLE,  0.0f,      1.0f,    0.5f, 0.0f, 0u, nullptr},
    {12u, "Level",    "LVL", "dB", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_BIPOLAR,PERENNIS_ROLE_LEVEL,    PERENNIS_PARAM_FLAG_AUTOMATABLE,-12.0f,     12.0f,    0.0f, 0.0f, 0u, nullptr},
    {13u, "Mode",     "MOD", "",   PERENNIS_PARAM_ENUM,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE,     PERENNIS_PARAM_FLAG_AUTOMATABLE,  0.0f,      2.0f,    0.0f, 1.0f, 3u, kModes},
    {14u, "Freeze",   "FRZ", "",   PERENNIS_PARAM_BOOL,  PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_FREEZE,   PERENNIS_PARAM_FLAG_AUTOMATABLE,  0.0f,      1.0f,    0.0f, 1.0f, 0u, nullptr},
};

PerennisPluginDescriptor MakeDummyDesc() {
    PerennisPluginDescriptor d{};
    d.abi_version = PERENNIS_ABI_VERSION;
    d.struct_size = sizeof(d);
    d.plugin_id   = "test.mapper";
    d.name        = "Mapper Test";
    d.param_count = static_cast<uint32_t>(sizeof(kTestParams) / sizeof(kTestParams[0]));
    d.params      = kTestParams;
    return d;
}

} // namespace

int main() {
    // 1. Curve round-trip tests
    const float mid_log = MapNormalizedToParam(kTestParams[0], 0.5f);
    // Geometric mean of 50 and 10000 is sqrt(500000) ~= 707.107 Hz
    assert(std::fabs(mid_log - 707.1067f) < 1.0f);
    assert(std::fabs(MapParamToNormalized(kTestParams[0], mid_log) - 0.5f) < 0.005f);

    // Bipolar center deadband snaps cleanly to 0 dB
    assert(std::fabs(MapNormalizedToParam(kTestParams[2], 0.505f) - 0.0f) < 1e-5f);

    // 2. Terrarium profile binding (6 knobs, 4 toggles)
    PerennisPluginDescriptor desc = MakeDummyDesc();
    ControlMapper mapper;
    mapper.ConfigureHardware(GetHardwareProfile(HardwareProfileId::Terrarium));
    mapper.BindPlugin(&desc, true);

    assert(mapper.BoundKnobCount() == 3u);
    assert(mapper.BoundToggleCount() == 2u);
    // Terrarium knob 0 prefers MIX -> param 11
    assert(mapper.KnobBinding(0)->bound && mapper.KnobBinding(0)->param_id == 11u);
    // Terrarium knob 3 prefers TONE -> param 10
    assert(mapper.KnobBinding(3)->bound && mapper.KnobBinding(3)->param_id == 10u);
    // Terrarium knob 5 prefers LEVEL -> param 12
    assert(mapper.KnobBinding(5)->bound && mapper.KnobBinding(5)->param_id == 12u);

    // 3. Soft-takeover (pickup) prevents sudden jump on knob 0 (default mix = 0.5)
    ControlEvent ev{};
    assert(!mapper.UpdateKnob(0, 0.10f, ev)); // Far from 0.5 -> stays locked
    assert(!mapper.UpdateKnob(0, 0.20f, ev)); // Still below 0.5 -> stays locked
    assert(mapper.UpdateKnob(0, 0.52f, ev));  // Crosses 0.5 -> unlocks!
    assert(ev.param_id == 11u);
    assert(std::fabs(ev.value - 0.52f) < 0.01f);

    // Subsequent movements apply immediately
    assert(mapper.UpdateKnob(0, 0.80f, ev));
    assert(std::fabs(ev.value - 0.80f) < 0.01f);

    // 4. Toggle & enum updates
    assert(mapper.UpdateToggle(0, 2u, ev));
    assert(ev.param_id == 13u && std::fabs(ev.value - 2.0f) < 1e-5f);
    assert(mapper.UpdateToggle(1, 1u, ev));
    assert(ev.param_id == 14u && std::fabs(ev.value - 1.0f) < 1e-5f);

    // 5. GenericSeed (only 2 knobs, 1 toggle) binds Mix & Level cleanly without overflowing
    mapper.ConfigureHardware(GetHardwareProfile(HardwareProfileId::GenericSeed));
    mapper.BindPlugin(&desc, false);
    assert(mapper.BoundKnobCount() == 2u);
    assert(mapper.BoundToggleCount() == 1u);
    assert(mapper.KnobBinding(0)->param_id == 11u); // MIX
    assert(mapper.KnobBinding(1)->param_id == 12u); // LEVEL

    std::printf("test_control_mapper: PASS\n");
    return 0;
}
