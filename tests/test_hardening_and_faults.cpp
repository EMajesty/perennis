#include <perennis/abi.h>
#include <perennis/runtime/control_mapper.hpp>
#include <perennis/runtime/crc32.h>
#include <perennis/runtime/host_runtime.hpp>
#include <perennis/runtime/preset_store.hpp>

#include <cassert>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <vector>

using namespace perennis::runtime;
namespace fs = std::filesystem;

extern "C" {
const PerennisPluginDescriptor* perennis_desktop_entry_gain(void);
const PerennisPluginDescriptor* perennis_desktop_entry_filter(void);
const PerennisPluginDescriptor* perennis_desktop_entry_tesseract(void);
}

namespace {

class PosixRwStorage final : public IStorage {
  public:
    bool IsMounted() const override { return mounted_; }

    StorageStatus OpenDir(const char* path) override {
        CloseDir();
        if (!mounted_ || !path || !fs::exists(path) || !fs::is_directory(path)) {
            return StorageStatus::NotFound;
        }
        entries_.clear();
        for (const auto& e : fs::directory_iterator(path)) {
            DirEntry de{};
            std::strncpy(de.name, e.path().filename().string().c_str(), kMaxFileNameLen - 1u);
            de.is_directory = e.is_directory();
            de.size_bytes   = de.is_directory ? 0u : static_cast<uint32_t>(e.file_size());
            entries_.push_back(de);
        }
        dir_cursor_ = 0u;
        dir_open_   = true;
        return StorageStatus::Ok;
    }

    StorageStatus NextDirEntry(DirEntry& out_entry) override {
        if (!dir_open_) return StorageStatus::IoError;
        if (dir_cursor_ >= entries_.size()) return StorageStatus::EndOfDirectory;
        out_entry = entries_[dir_cursor_++];
        return StorageStatus::Ok;
    }

    void CloseDir() override {
        dir_open_   = false;
        dir_cursor_ = 0u;
        entries_.clear();
    }

    StorageStatus OpenFileRead(const char* path, uint32_t& out_size) override {
        CloseFile();
        if (!mounted_ || !path || !fs::exists(path)) return StorageStatus::NotFound;
        in_.open(path, std::ios::binary);
        if (!in_.is_open()) return StorageStatus::IoError;
        out_size = static_cast<uint32_t>(fs::file_size(path));
        return StorageStatus::Ok;
    }

    StorageStatus ReadFile(void* dst, size_t bytes, size_t& out_read) override {
        out_read = 0u;
        if (!in_.is_open()) return StorageStatus::IoError;
        in_.read(static_cast<char*>(dst), static_cast<std::streamsize>(bytes));
        out_read = static_cast<size_t>(in_.gcount());
        return StorageStatus::Ok;
    }

    StorageStatus EnsureDir(const char* path) override {
        if (!mounted_ || !path) return StorageStatus::IoError;
        std::error_code ec;
        fs::create_directories(path, ec);
        return ec ? StorageStatus::IoError : StorageStatus::Ok;
    }

    StorageStatus OpenFileWrite(const char* path) override {
        CloseFile();
        if (!mounted_ || !path) return StorageStatus::IoError;
        out_.open(path, std::ios::binary | std::ios::trunc);
        return out_.is_open() ? StorageStatus::Ok : StorageStatus::IoError;
    }

    StorageStatus WriteFile(const void* src, size_t bytes, size_t& out_written) override {
        out_written = 0u;
        if (!out_.is_open()) return StorageStatus::IoError;
        out_.write(static_cast<const char*>(src), static_cast<std::streamsize>(bytes));
        if (!out_.good()) return StorageStatus::IoError;
        out_written = bytes;
        return StorageStatus::Ok;
    }

    StorageStatus DeleteFile(const char* path) override {
        if (!mounted_ || !path) return StorageStatus::IoError;
        std::error_code ec;
        if (!fs::exists(path)) return StorageStatus::NotFound;
        fs::remove(path, ec);
        return ec ? StorageStatus::IoError : StorageStatus::Ok;
    }

    void CloseFile() override {
        if (in_.is_open()) in_.close();
        if (out_.is_open()) out_.close();
    }

    bool mounted_ = true;

  private:
    std::vector<DirEntry> entries_;
    size_t                dir_cursor_ = 0u;
    bool                  dir_open_   = false;
    std::ifstream         in_;
    std::ofstream         out_;
};

void WriteFakePrx(const fs::path& path,
                  const char* id,
                  const char* name,
                  const char* version,
                  uint32_t category) {
    std::vector<uint8_t> payload(512u, 0x22u);
    PerennisImageHeader  ihdr{};
    ihdr.magic           = PERENNIS_IMAGE_HEADER_MAGIC;
    ihdr.abi_version     = PERENNIS_ABI_VERSION;
    ihdr.struct_size     = sizeof(PerennisImageHeader);
    ihdr.image_base      = PERENNIS_PLUGIN_SLOT_BASE;
    ihdr.image_load_size = static_cast<uint32_t>(payload.size());
    ihdr.bss_start       = PERENNIS_PLUGIN_SLOT_BASE + static_cast<uint32_t>(payload.size());
    ihdr.bss_size        = 32u;
    ihdr.entry_fn_addr   = PERENNIS_PLUGIN_SLOT_BASE + sizeof(PerennisImageHeader) + 1u;
    std::memcpy(payload.data(), &ihdr, sizeof(ihdr));

    PerennisPrxHeader hdr{};
    hdr.magic          = PERENNIS_PRX_MAGIC;
    hdr.format_version = PERENNIS_PRX_FORMAT_VERSION;
    hdr.header_size    = PERENNIS_PRX_HEADER_SIZE;
    hdr.abi_version    = PERENNIS_ABI_VERSION;
    hdr.target_arch    = PERENNIS_ARCH_CORTEX_M7_FPV5_D16;
    hdr.target_flags   = PERENNIS_TARGET_FLAG_FIXED_OVERLAY;
    std::strcpy(hdr.plugin_id, id);
    std::strcpy(hdr.name, name);
    std::strcpy(hdr.author, "Test");
    std::strcpy(hdr.version_str, version);
    hdr.category       = category;
    hdr.load_address   = ihdr.image_base;
    hdr.entry_address  = ihdr.entry_fn_addr;
    hdr.payload_offset = PERENNIS_PRX_HEADER_SIZE;
    hdr.payload_size   = ihdr.image_load_size;
    hdr.bss_address    = ihdr.bss_start;
    hdr.bss_size       = ihdr.bss_size;
    hdr.payload_crc32  = perennis_crc32(payload.data(), payload.size());
    hdr.header_crc32   = perennis_crc32(reinterpret_cast<const uint8_t*>(&hdr), offsetof(PerennisPrxHeader, header_crc32));

    std::ofstream out(path, std::ios::binary);
    out.write(reinterpret_cast<const char*>(&hdr), sizeof(hdr));
    out.write(reinterpret_cast<const char*>(payload.data()), static_cast<std::streamsize>(payload.size()));
}

void PumpSilence(void* ctx) {
    auto* rt = static_cast<HostRuntime*>(ctx);
    float z[48]{}, ol[48]{}, orr[48]{};
    const float* in[2]  = {z, z};
    float*       out[2] = {ol, orr};
    rt->ProcessAudio(in, out, 2u, 48u);
}

// -----------------------------------------------------------------------------
// Fault-injection & ABI v1.0 mock plugins
// -----------------------------------------------------------------------------
struct FaultConfig {
    bool     fail_create   = false;
    bool     fail_activate = false;
    bool     alloc_fast    = false;
    bool     alloc_sdram   = false;
    size_t   alloc_bytes   = 0u;
    uint32_t destroy_calls = 0u;
    float    param_val     = 0.5f;
};

FaultConfig g_fault{};

int32_t FaultCreate(const PerennisHostApi* host, const PerennisCreateArgs*, void** out_inst) {
    if (g_fault.alloc_fast) {
        if (!host->alloc_fast(host->host_context, g_fault.alloc_bytes, 16u)) {
            return PERENNIS_ERR_OUT_OF_FAST_RAM;
        }
    }
    if (g_fault.alloc_sdram) {
        if (!host->alloc_sdram(host->host_context, g_fault.alloc_bytes, 16u)) {
            return PERENNIS_ERR_OUT_OF_SDRAM;
        }
    }
    if (g_fault.fail_create) {
        return PERENNIS_ERR_INTERNAL;
    }
    *out_inst = &g_fault;
    return PERENNIS_OK;
}

void FaultDestroy(void*) { g_fault.destroy_calls++; }

int32_t FaultActivate(void*, float, uint32_t) {
    return g_fault.fail_activate ? PERENNIS_ERR_INTERNAL : PERENNIS_OK;
}

void FaultDeactivate(void*) {}
void FaultReset(void*) {}

int32_t FaultSetParam(void*, uint32_t id, float v) {
    if (id == 0u) {
        g_fault.param_val = v;
        return PERENNIS_OK;
    }
    return PERENNIS_ERR_INVALID_PARAM;
}

int32_t FaultGetParam(void*, uint32_t id, float* out) {
    if (id == 0u && out) {
        *out = g_fault.param_val;
        return PERENNIS_OK;
    }
    return PERENNIS_ERR_INVALID_PARAM;
}

void FaultProcess(void*, const PerennisAudioBuffer* audio) {
    for (uint32_t c = 0; c < audio->num_channels; ++c) {
        for (uint32_t i = 0; i < audio->num_frames; ++i) {
            audio->outputs[c][i] = audio->inputs[c][i];
        }
    }
}

const PerennisParamDesc kOneParam[] = {
    {0u, "Level", "LVL", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_LEVEL, PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.5f, 0.0f, 0u, nullptr},
};

PerennisPluginDescriptor MakeFaultDescriptor(uint32_t abi_ver = PERENNIS_ABI_VERSION,
                                             uint32_t struct_sz = sizeof(PerennisPluginDescriptor)) {
    PerennisPluginDescriptor d{};
    d.abi_version              = abi_ver;
    d.struct_size              = struct_sz;
    d.plugin_id                = "test.fault_mock";
    d.name                     = "Fault Mock";
    d.author                   = "Test";
    d.version_str              = "1.0.0";
    d.category                 = PERENNIS_CAT_UTILITY;
    d.audio_io_caps            = PERENNIS_IO_STEREO;
    d.flags                    = PERENNIS_PLUGIN_FLAG_NONE;
    d.param_count              = 1u;
    d.params                   = kOneParam;
    d.vtable.create            = &FaultCreate;
    d.vtable.destroy           = &FaultDestroy;
    d.vtable.activate          = &FaultActivate;
    d.vtable.deactivate        = &FaultDeactivate;
    d.vtable.reset             = &FaultReset;
    d.vtable.set_parameter     = &FaultSetParam;
    d.vtable.get_parameter     = &FaultGetParam;
    d.vtable.process           = &FaultProcess;
    return d;
}

struct MockClock {
    uint32_t now_us       = 1000u;
    uint32_t step_per_call = 200u;
};

uint32_t MockTimeUs(void* ctx) {
    auto* c   = static_cast<MockClock*>(ctx);
    uint32_t v = c->now_us;
    c->now_us += c->step_per_call;
    return v;
}

} // namespace

int main() {
    const fs::path tmp = fs::temp_directory_path() / "perennis_test_hardening";
    fs::remove_all(tmp);
    fs::create_directories(tmp / "EFFECTS");
    fs::create_directories(tmp / "PRESETS");
    fs::create_directories(tmp / "MAPPINGS");

    PosixRwStorage storage;

    // =========================================================================
    // 1. Malformed Descriptors & ABI v1.0 Backward Compatibility
    // =========================================================================
    {
        // Null descriptor
        assert(ValidatePluginDescriptor(nullptr) == ValidationError::InvalidDescriptorPointer);

        // ABI v1.0 descriptor (smaller struct_size without on_action) MUST load cleanly!
        PerennisPluginDescriptor v10 = MakeFaultDescriptor(PERENNIS_MAKE_ABI_VERSION(1u, 0u), PERENNIS_DESCRIPTOR_SIZE_V1_0);
        assert(ValidatePluginDescriptor(&v10) == ValidationError::Ok);
        assert(!DescriptorSupportsActions(&v10));

        // ABI v2.0 major mismatch rejected
        PerennisPluginDescriptor v20 = MakeFaultDescriptor(PERENNIS_MAKE_ABI_VERSION(2u, 0u));
        assert(ValidatePluginDescriptor(&v20) == ValidationError::IncompatibleAbi);

        // Path-traversal plugin_id rejected
        PerennisPluginDescriptor bad_id = MakeFaultDescriptor();
        bad_id.plugin_id                = "../evil";
        assert(ValidatePluginDescriptor(&bad_id) == ValidationError::InvalidMetadata);
        assert(!IsValidPluginId("../evil"));
        assert(!IsValidPluginId("a/b"));
        assert(IsValidPluginId("completedfx.tesseract_v1-2"));

        // Duplicate param IDs rejected
        const PerennisParamDesc dup_params[2] = {
            {7u, "A", "A", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_GENERIC, 0u, 0.0f, 1.0f, 0.5f, 0.0f, 0u, nullptr},
            {7u, "B", "B", "", PERENNIS_PARAM_FLOAT, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_GENERIC, 0u, 0.0f, 1.0f, 0.5f, 0.0f, 0u, nullptr},
        };
        PerennisPluginDescriptor dup_d = MakeFaultDescriptor();
        dup_d.param_count              = 2u;
        dup_d.params                   = dup_params;
        assert(ValidatePluginDescriptor(&dup_d) == ValidationError::InvalidParamDescriptor);

        // NaN default & out-of-range default rejected
        PerennisParamDesc bad_p = kOneParam[0];
        bad_p.default_value     = std::numeric_limits<float>::quiet_NaN();
        PerennisPluginDescriptor nan_d = MakeFaultDescriptor();
        nan_d.params                   = &bad_p;
        assert(ValidatePluginDescriptor(&nan_d) == ValidationError::InvalidParamDescriptor);

        bad_p.default_value = 2.5f; // > max 1.0
        assert(ValidatePluginDescriptor(&nan_d) == ValidationError::InvalidParamDescriptor);

        // Enum with missing labels rejected
        PerennisParamDesc bad_enum = kOneParam[0];
        bad_enum.type              = PERENNIS_PARAM_ENUM;
        bad_enum.enum_count        = 3u;
        bad_enum.enum_labels       = nullptr;
        nan_d.params               = &bad_enum;
        assert(ValidatePluginDescriptor(&nan_d) == ValidationError::InvalidParamDescriptor);

        // Native overlay pointer bounds check rejects out-of-slot descriptor/vtable pointers
        OverlayLimits bounds{};
        PerennisPluginDescriptor host_desc = MakeFaultDescriptor();
        assert(ValidatePluginDescriptor(&host_desc, &bounds) == ValidationError::InvalidDescriptorPointer);
    }

    // =========================================================================
    // 2. Lifecycle Failure Injection, Quiesce Timeout, Telemetry & Stress Switching
    // =========================================================================
    std::vector<uint8_t> fast_ram(PERENNIS_PLUGIN_FAST_RAM_SIZE, 0u);
    std::vector<uint8_t> sdram(2u * 1024u * 1024u, 0u);
    MockClock            clock{};

    const std::string effects_dir  = (tmp / "EFFECTS").string();
    const std::string presets_dir  = (tmp / "PRESETS").string();
    const std::string mappings_dir = (tmp / "MAPPINGS").string();

    HostRuntime::Config cfg{};
    cfg.sample_rate                     = 48000.0f;
    cfg.block_size                      = 48u;
    cfg.num_channels                    = 2u;
    cfg.hw_profile                      = HardwareProfileId::Terrarium;
    cfg.effects_dir                     = effects_dir.c_str();
    cfg.presets_dir                     = presets_dir.c_str();
    cfg.mappings_dir                    = mappings_dir.c_str();
    cfg.quiesce_max_polls               = 10u;
    cfg.loader_cfg.fast_ram_base        = fast_ram.data();
    cfg.loader_cfg.fast_ram_size        = fast_ram.size();
    cfg.loader_cfg.sdram_base           = sdram.data();
    cfg.loader_cfg.sdram_size           = sdram.size();
    cfg.loader_cfg.platform.user_ctx    = &clock;
    cfg.loader_cfg.platform.get_time_us = &MockTimeUs;

    HostRuntime rt;
    rt.Init(cfg, &storage);

    // 2a. ABI v1.0 plugin loads and runs cleanly
    {
        g_fault = FaultConfig{};
        PerennisPluginDescriptor v10 = MakeFaultDescriptor(PERENNIS_MAKE_ABI_VERSION(1u, 0u), PERENNIS_DESCRIPTOR_SIZE_V1_0);
        assert(rt.SwitchToDirectDescriptor(&v10, &PumpSilence, &rt) == LoadError::Ok);
        assert(rt.Loader().IsLoaded());
        assert(rt.Loader().MemoryTelemetry().last_load_time_us == 200u);
    }

    // 2b. Quiesce timeout when audio callback is stalled (wait_fn does NOT pump audio)
    {
        auto stall_wait = [](void*) {};
        assert(rt.Engine().State() != AudioEngineState::QuiescedForSwap);
        // Pump to Active first
        for (int i = 0; i < 20; ++i) PumpSilence(&rt);
        assert(rt.Engine().State() == AudioEngineState::Active);

        const LoadError err = rt.SwitchToDirectDescriptor(perennis_desktop_entry_gain(), stall_wait, nullptr);
        assert(err == LoadError::QuiesceTimeout);
        // Active plugin MUST still be loaded and recovered back to Active!
        assert(rt.Loader().IsLoaded());
        assert(std::strcmp(rt.ActivePluginId(), "test.fault_mock") == 0);
        assert(rt.Engine().State() == AudioEngineState::Active);
    }

    // 2c. Create failure, Activate failure (destroy called + arenas reclaimed), and OOM failure
    {
        PerennisPluginDescriptor fd = MakeFaultDescriptor();

        // create() fails after allocating Fast RAM -> arena MUST be reclaimed to 0
        g_fault             = FaultConfig{};
        g_fault.alloc_fast  = true;
        g_fault.alloc_bytes = 4096u;
        g_fault.fail_create = true;
        assert(rt.SwitchToDirectDescriptor(&fd, &PumpSilence, &rt) == LoadError::CreateFailed);
        assert(!rt.Loader().IsLoaded());
        assert(rt.Loader().FastRamArena().Used() == 0u);

        // activate() fails -> destroy() MUST be called and arenas reclaimed
        g_fault               = FaultConfig{};
        g_fault.alloc_fast    = true;
        g_fault.alloc_sdram   = true;
        g_fault.alloc_bytes   = 8192u;
        g_fault.fail_activate = true;
        assert(rt.SwitchToDirectDescriptor(&fd, &PumpSilence, &rt) == LoadError::ActivateFailed);
        assert(g_fault.destroy_calls == 1u);
        assert(!rt.Loader().IsLoaded());
        assert(rt.Loader().FastRamArena().Used() == 0u);
        assert(rt.Loader().SdramArena().Used() == 0u);

        // Fast RAM OOM -> CreateFailed & clean recovery
        g_fault             = FaultConfig{};
        g_fault.alloc_fast  = true;
        g_fault.alloc_bytes = PERENNIS_PLUGIN_FAST_RAM_SIZE + 65536u;
        assert(rt.SwitchToDirectDescriptor(&fd, &PumpSilence, &rt) == LoadError::CreateFailed);
        assert(rt.Loader().FastRamArena().Used() == 0u);
    }

    // 2d. Telemetry: callback duration, CPU %, and audio overruns
    {
        assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_gain(), &PumpSilence, &rt) == LoadError::Ok);
        rt.ResetPeakTelemetry();

        // Simulate 250 us callback (25% of 1000 us budget)
        clock.step_per_call = 250u;
        PumpSilence(&rt);
        AudioEngineStats st = rt.Engine().Stats();
        assert(st.last_callback_us == 250u);
        assert(st.peak_callback_us == 250u);
        assert(std::fabs(st.cpu_load_peak_pct - 25.0f) < 1.0f);
        assert(st.audio_overruns == 0u);

        // Inject 1500 us overrun (> 1000 us block budget)
        clock.step_per_call = 1500u;
        PumpSilence(&rt);
        st = rt.Engine().Stats();
        assert(st.peak_callback_us == 1500u);
        assert(st.audio_overruns == 1u);
        clock.step_per_call = 100u;
    }

    // 2e. ParamQueue & ActionQueue overflow drop telemetry
    {
        for (int i = 0; i < 160; ++i) {
            rt.SetParameterDirect(0u, static_cast<float>(i) * 0.01f);
        }
        for (int i = 0; i < 45; ++i) {
            rt.SendAction(PERENNIS_ACTION_AUX_1, PERENNIS_ACTION_TAP, 1.0f);
        }
        const AudioEngineStats st = rt.Engine().Stats();
        assert(st.param_queue_drops > 0u);
        assert(st.action_queue_drops > 0u);
        PumpSilence(&rt);
    }

    // 2f. 120 repeated plugin switches -> zero leaks, arenas reclaim cleanly
    {
        const uint32_t switches_before = rt.Engine().Stats().switch_count;
        for (int i = 0; i < 120; ++i) {
            const PerennisPluginDescriptor* d =
                (i % 2 == 0) ? perennis_desktop_entry_gain() : perennis_desktop_entry_filter();
            assert(rt.SwitchToDirectDescriptor(d, &PumpSilence, &rt) == LoadError::Ok);
            PumpSilence(&rt);
        }
        assert(rt.Engine().Stats().switch_count == switches_before + 120u);
        rt.UnloadCurrent(&PumpSilence, &rt);
        assert(rt.Loader().FastRamArena().Used() == 0u);
        assert(rt.Loader().SdramArena().Used() == 0u);
    }

    // =========================================================================
    // 3. SD Library Management: Duplicates, Categories, Rescan Reconciliation
    // =========================================================================
    {
        WriteFakePrx(tmp / "EFFECTS" / "delay_old.prx", "acme.delay", "Echo Old", "1.0.0", PERENNIS_CAT_DELAY);
        WriteFakePrx(tmp / "EFFECTS" / "delay_new.prx", "acme.delay", "Echo New", "1.2.0", PERENNIS_CAT_DELAY);
        WriteFakePrx(tmp / "EFFECTS" / "rev_a.prx", "acme.reverb", "Hall Reverb", "0.9.0", PERENNIS_CAT_REVERB);
        WriteFakePrx(tmp / "EFFECTS" / "mod_a.prx", "acme.phaser", "Mobius Strip", "1.0.0", PERENNIS_CAT_MODULATION);

        assert(rt.RescanEffects() == StorageStatus::Ok);
        const EffectIndex& idx = rt.Index();
        assert(idx.Count() == 3u);
        assert(idx.Stats().duplicate_count == 1u);
        assert(idx.QuarantinedCount() == 1u);
        assert(idx.QuarantinedAt(0)->reason == ValidationError::DuplicatePluginId);

        // Higher semver (1.2.0 "Echo New") must win deterministically regardless of directory order!
        const int32_t delay_pos = idx.FindById("acme.delay");
        assert(delay_pos >= 0);
        assert(std::strcmp(idx.At(static_cast<size_t>(delay_pos))->header.version_str, "1.2.0") == 0);

        // Category filtering
        assert(idx.CountByCategory(PERENNIS_CAT_DELAY) == 1u);
        assert(idx.CountByCategory(PERENNIS_CAT_REVERB) == 1u);
        assert(idx.CountByCategory(PERENNIS_CAT_MODULATION) == 1u);
        assert(idx.CountByCategory(PERENNIS_CAT_DISTORTION) == 0u);
        assert(std::strcmp(idx.AtCategory(PERENNIS_CAT_REVERB, 0)->header.plugin_id, "acme.reverb") == 0);

        // Rescan reconciliation: load perennis.gain directly, add a matching fake PRX so it appears in index,
        // then add an earlier-alphabetical PRX to shift indices and verify ActiveIndex() tracks the shift!
        assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_gain(), &PumpSilence, &rt) == LoadError::Ok);
        WriteFakePrx(tmp / "EFFECTS" / "gain.prx", "perennis.gain", "Gain Stage", "0.1.0", PERENNIS_CAT_DYNAMICS);
        assert(rt.RescanEffects() == StorageStatus::Ok);
        const int32_t idx_before = rt.ActiveIndex();
        assert(idx_before >= 0);

        WriteFakePrx(tmp / "EFFECTS" / "aaa.prx", "acme.aaa", "AAA First", "1.0.0", PERENNIS_CAT_UTILITY);
        assert(rt.RescanEffects() == StorageStatus::Ok);
        assert(rt.ActiveIndex() == idx_before + 1);

        // Remove gain.prx -> active_index_ becomes -1 safely while plugin remains loaded
        fs::remove(tmp / "EFFECTS" / "gain.prx");
        assert(rt.RescanEffects() == StorageStatus::Ok);
        assert(rt.ActiveIndex() == -1);
        assert(std::strcmp(rt.ActivePluginId(), "perennis.gain") == 0);
    }

    // =========================================================================
    // 4. Parameter Pages, Momentary vs Latching Buttons, Footswitch Tracker
    // =========================================================================
    {
        // GenericSeed (2 knobs) binding Tesseract (6 float knobs across page 0 & page 1) -> >= 3 pages
        ControlMapper mapper;
        mapper.ConfigureHardware(GetHardwareProfile(HardwareProfileId::GenericSeed));
        mapper.BindPlugin(perennis_desktop_entry_tesseract(), true);
        assert(mapper.PageCount() >= 3u);
        assert(mapper.ActivePage() == 0u);
        const uint32_t p0_k0 = mapper.KnobBinding(0)->param_id;
        mapper.NextPage(true);
        assert(mapper.ActivePage() == 1u);
        const uint32_t p1_k0 = mapper.KnobBinding(0)->param_id;
        assert(p0_k0 != p1_k0);
        assert(mapper.KnobBinding(0)->pickup_locked); // pickup re-engaged on page change

        // Momentary vs latching switch button
        const PerennisParamDesc sw_params[2] = {
            {0u, "Latch", "LAT", "", PERENNIS_PARAM_BOOL, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_MODE, PERENNIS_PARAM_FLAG_AUTOMATABLE, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
            {1u, "Mom",   "MOM", "", PERENNIS_PARAM_BOOL, PERENNIS_CURVE_LINEAR, PERENNIS_ROLE_FREEZE, PERENNIS_PARAM_FLAG_AUTOMATABLE | PERENNIS_PARAM_FLAG_MOMENTARY, 0.0f, 1.0f, 0.0f, 1.0f, 0u, nullptr},
        };
        PerennisPluginDescriptor sw_d = MakeFaultDescriptor();
        sw_d.param_count              = 2u;
        sw_d.params                   = sw_params;

        mapper.ConfigureHardware(GetHardwareProfile(HardwareProfileId::Terrarium));
        mapper.BindPlugin(&sw_d, false);
        ControlEvent ev{};
        // Latching: press -> 1.0, release -> no event, press -> 0.0
        assert(mapper.UpdateSwitchButton(0u, true, ev) && ev.value == 1.0f);
        assert(!mapper.UpdateSwitchButton(0u, false, ev));
        assert(mapper.UpdateSwitchButton(0u, true, ev) && ev.value == 0.0f);
        assert(!mapper.UpdateSwitchButton(0u, false, ev));
        // Momentary: press -> 1.0, release -> 0.0
        assert(mapper.UpdateSwitchButton(1u, true, ev) && ev.value == 1.0f);
        assert(mapper.UpdateSwitchButton(1u, false, ev) && ev.value == 0.0f);

        // FootswitchTracker: tap, hold, and FS1+FS2 combo without single-tap misfire
        FootswitchTracker fs;
        fs.Init(250u);
        ActionUpdate evs[8]{};

        // Short tap on FS2 (100 ms)
        uint32_t n = fs.Update(false, true, 1000u, evs, 8u);
        assert(n == 1u && evs[0].action_id == PERENNIS_ACTION_AUX_1 && evs[0].event_type == PERENNIS_ACTION_PRESS);
        n = fs.Update(false, false, 1100u, evs, 8u);
        assert(n == 2u && evs[0].event_type == PERENNIS_ACTION_RELEASE && evs[1].event_type == PERENNIS_ACTION_TAP);

        // Hold on FS2 (300 ms) -> fires HOLD, release does NOT emit TAP
        n = fs.Update(false, true, 2000u, evs, 8u);
        assert(n == 1u && evs[0].event_type == PERENNIS_ACTION_PRESS);
        n = fs.Update(false, true, 2300u, evs, 8u);
        assert(n == 1u && evs[0].event_type == PERENNIS_ACTION_HOLD);
        n = fs.Update(false, false, 2400u, evs, 8u);
        assert(n == 1u && evs[0].event_type == PERENNIS_ACTION_RELEASE);

        // Dual-footswitch combo (FS1+FS2) -> emits COMBO_PRESS, release emits COMBO_RELEASE and NO single TAPs!
        n = fs.Update(true, false, 3000u, evs, 8u);
        n = fs.Update(true, true, 3020u, evs, 8u);
        bool saw_combo_press = false;
        for (uint32_t i = 0; i < n; ++i) {
            if (evs[i].action_id == PERENNIS_ACTION_COMBO_1_2 && evs[i].event_type == PERENNIS_ACTION_PRESS) {
                saw_combo_press = true;
            }
        }
        assert(saw_combo_press);
        n = fs.Update(false, false, 3100u, evs, 8u);
        for (uint32_t i = 0; i < n; ++i) {
            assert(evs[i].event_type != PERENNIS_ACTION_TAP);
        }
    }

    // =========================================================================
    // 5. SD-Backed Presets & Persistent Per-Effect Control Mappings
    // =========================================================================
    {
        assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_filter(), &PumpSilence, &rt) == LoadError::Ok);
        assert(rt.SetParameterDirect(0u, 2345.0f)); // Cutoff
        assert(rt.SetParameterDirect(1u, 0.72f));   // Resonance
        assert(rt.SetParameterDirect(4u, 1.0f));    // BP mode

        assert(rt.SavePreset(2u, "Warm Mid") == PresetStatus::Ok);

        // List slots
        PresetSlotInfo slots[kMaxPresetSlots]{};
        assert(rt.ListPresets(slots) == PresetStatus::Ok);
        assert(slots[2].occupied && std::strcmp(slots[2].name, "Warm Mid") == 0);
        assert(!slots[0].occupied);

        // Change parameters, then recall preset slot 2
        assert(rt.SetParameterDirect(0u, 500.0f));
        assert(rt.SetParameterDirect(4u, 0.0f));
        assert(rt.LoadPreset(2u) == PresetStatus::Ok);
        assert(std::fabs(rt.Controls().CurrentValue(0u) - 2345.0f) < 1.0f);
        assert(std::fabs(rt.Controls().CurrentValue(1u) - 0.72f) < 0.01f);
        assert(std::fabs(rt.Controls().CurrentValue(4u) - 1.0f) < 0.01f);

        // Corrupt the preset file -> PresetStore rejects with Corrupted
        const fs::path prs_path = tmp / "PRESETS" / "perennis.filter" / "slot_02.prs";
        {
            std::ofstream f(prs_path, std::ios::binary | std::ios::app);
            f << "X";
        }
        assert(rt.LoadPreset(2u) == PresetStatus::Corrupted);

        // Delete preset
        assert(rt.DeletePreset(2u) == PresetStatus::Ok);
        assert(rt.LoadPreset(2u) == PresetStatus::NotFound);

        // Persistent per-effect control mapping override
        assert(rt.RemapKnob(0u, 1u)); // Bind Knob 0 to param 1 (Resonance)
        assert(rt.Controls().KnobBinding(0u)->param_id == 1u);
        assert(rt.SaveControlMapping() == MappingStoreStatus::Ok);

        // Switch away and back -> custom mapping auto-loads from SD!
        assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_gain(), &PumpSilence, &rt) == LoadError::Ok);
        assert(rt.SwitchToDirectDescriptor(perennis_desktop_entry_filter(), &PumpSilence, &rt) == LoadError::Ok);
        assert(rt.Controls().KnobBinding(0u)->param_id == 1u);

        // Reset custom mapping restores semantic default
        assert(rt.ResetControlMapping() == MappingStoreStatus::Ok);
        assert(rt.Controls().KnobBinding(0u)->param_id != 1u);
    }

    fs::remove_all(tmp);
    std::printf("test_hardening_and_faults: PASS\n");
    return 0;
}
