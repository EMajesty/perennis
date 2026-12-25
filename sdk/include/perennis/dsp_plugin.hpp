#pragma once

#include <perennis/abi.h>
#include <perennis/memory_map.h>

#include <cstddef>
#include <cstdint>
#include <new>

namespace perennis {

/**
 * Convenience non-virtual C++ base class for Perennis DSP plugins.
 *
 * Subclasses implement pure DSP logic and declare parameters via a static
 * PerennisParamDesc table. Instances are placement-constructed inside the
 * host-provided fast internal RAM arena so plugins never touch heap malloc/free.
 * Keeping this base non-virtual prevents the Itanium C++ ABI from emitting a
 * deleting destructor (D0 -> operator delete -> free()).
 */
class DspPluginBase {
  public:
    ~DspPluginBase() = default;

    PerennisStatus Activate(float sample_rate, uint32_t max_block_size) {
        sample_rate_    = sample_rate;
        max_block_size_ = max_block_size;
        return PERENNIS_OK;
    }
    void     Deactivate() {}
    void     ProcessBackground() {}
    uint32_t GetStatusLeds(float* /*out_led_values*/, uint32_t /*max_leds*/) const {
        return 0;
    }
    PerennisStatus OnAction(uint32_t /*action_id*/, uint32_t /*event_type*/, float /*value*/) {
        return PERENNIS_ERR_UNSUPPORTED_ACTION;
    }

  protected:
    float    sample_rate_    = 48000.0f;
    uint32_t max_block_size_ = 48u;

    template <typename T>
    static T* AllocFast(const PerennisHostApi& host, size_t count = 1u) {
        if (!host.alloc_fast) {
            return nullptr;
        }
        void* p = host.alloc_fast(host.host_context, sizeof(T) * count, alignof(T) > 8u ? alignof(T) : 8u);
        return static_cast<T*>(p);
    }

    template <typename T>
    static T* AllocSdram(const PerennisHostApi& host, size_t count = 1u) {
        if (!host.alloc_sdram) {
            return nullptr;
        }
        void* p = host.alloc_sdram(host.host_context, sizeof(T) * count, PERENNIS_CACHE_LINE_SIZE);
        return static_cast<T*>(p);
    }
};

template <typename PluginT>
struct PluginAdapter {
    static int32_t Create(const PerennisHostApi* host, const PerennisCreateArgs* args, void** out_instance) {
        if (!host || !args || !out_instance || !host->alloc_fast) {
            return PERENNIS_ERR_INVALID_ARG;
        }
        if (PERENNIS_ABI_GET_MAJOR(host->abi_version) != PERENNIS_ABI_MAJOR) {
            return PERENNIS_ERR_UNSUPPORTED_ABI;
        }
        void* mem = host->alloc_fast(host->host_context, sizeof(PluginT), alignof(PluginT) > 8u ? alignof(PluginT) : 8u);
        if (!mem) {
            return PERENNIS_ERR_OUT_OF_FAST_RAM;
        }
        PluginT* inst = new (mem) PluginT();
        PerennisStatus st = inst->Init(*host, *args);
        if (st != PERENNIS_OK) {
            inst->~PluginT();
            *out_instance = nullptr;
            return st;
        }
        *out_instance = inst;
        return PERENNIS_OK;
    }

    static void Destroy(void* instance) {
        if (!instance) {
            return;
        }
        static_cast<PluginT*>(instance)->~PluginT();
    }

    static int32_t Activate(void* instance, float sample_rate, uint32_t max_block_size) {
        if (!instance) {
            return PERENNIS_ERR_INVALID_ARG;
        }
        return static_cast<PluginT*>(instance)->Activate(sample_rate, max_block_size);
    }

    static void Deactivate(void* instance) {
        if (instance) {
            static_cast<PluginT*>(instance)->Deactivate();
        }
    }

    static void Reset(void* instance) {
        if (instance) {
            static_cast<PluginT*>(instance)->Reset();
        }
    }

    static int32_t SetParameter(void* instance, uint32_t param_id, float value) {
        if (!instance) {
            return PERENNIS_ERR_INVALID_ARG;
        }
        return static_cast<PluginT*>(instance)->SetParameter(param_id, value);
    }

    static int32_t GetParameter(void* instance, uint32_t param_id, float* out_value) {
        if (!instance || !out_value) {
            return PERENNIS_ERR_INVALID_ARG;
        }
        return static_cast<PluginT*>(instance)->GetParameter(param_id, *out_value);
    }

    static void Process(void* instance, const PerennisAudioBuffer* audio) {
        if (instance && audio) {
            static_cast<PluginT*>(instance)->Process(*audio);
        }
    }

    static void ProcessBackground(void* instance) {
        if (instance) {
            static_cast<PluginT*>(instance)->ProcessBackground();
        }
    }

    static uint32_t GetStatusLeds(void* instance, float* out_led_values, uint32_t max_leds) {
        if (!instance || !out_led_values || max_leds == 0u) {
            return 0u;
        }
        return static_cast<PluginT*>(instance)->GetStatusLeds(out_led_values, max_leds);
    }

    static int32_t OnAction(void* instance, uint32_t action_id, uint32_t event_type, float value) {
        if (!instance) {
            return PERENNIS_ERR_INVALID_ARG;
        }
        return static_cast<PluginT*>(instance)->OnAction(action_id, event_type, value);
    }

    static constexpr PerennisPluginVTable MakeVTable() {
        return PerennisPluginVTable{
            &Create,
            &Destroy,
            &Activate,
            &Deactivate,
            &Reset,
            &SetParameter,
            &GetParameter,
            &Process,
            &ProcessBackground,
            &GetStatusLeds,
            &OnAction,
        };
    }
};

} // namespace perennis

/*
 * Native ARM target export macro:
 * Statically emits PerennisImageHeader in ".perennis_header" at PERENNIS_PLUGIN_SLOT_BASE
 * using linker relocations (zero .init_array dynamic constructors).
 */
#if defined(PERENNIS_PLUGIN_ARM_TARGET)

#define PERENNIS_EXPORT_PLUGIN(PluginClass, DescriptorExpr)                                      \
    extern "C" const PerennisPluginDescriptor* perennis_plugin_entry(void) {                     \
        static const PerennisPluginDescriptor kDesc = (DescriptorExpr);                          \
        return &kDesc;                                                                           \
    }                                                                                            \
    __asm__(                                                                                     \
        ".section .perennis_header, \"a\", %progbits\n"                                          \
        ".balign 32\n"                                                                           \
        ".global perennis_image_header\n"                                                        \
        "perennis_image_header:\n"                                                               \
        "  .word 0x584E5250\n"                                                                   \
        "  .word 0x00010001\n"                                                                   \
        "  .word 64\n"                                                                           \
        "  .word 0\n"                                                                            \
        "  .word _perennis_image_start\n"                                                        \
        "  .word _perennis_image_load_size\n"                                                    \
        "  .word _perennis_bss_start\n"                                                          \
        "  .word _perennis_bss_size\n"                                                           \
        "  .word _perennis_init_array_start\n"                                                   \
        "  .word _perennis_init_array_end\n"                                                     \
        "  .word _perennis_fini_array_start\n"                                                   \
        "  .word _perennis_fini_array_end\n"                                                     \
        "  .word _perennis_sdram_bss_start\n"                                                    \
        "  .word _perennis_sdram_bss_size\n"                                                     \
        "  .word perennis_plugin_entry\n"                                                        \
        "  .word 0\n"                                                                            \
        ".previous\n"                                                                            \
    );

#elif defined(PERENNIS_PLUGIN_DESKTOP_SYMBOL)

#define PERENNIS_EXPORT_PLUGIN(PluginClass, DescriptorExpr)                                      \
    extern "C" const PerennisPluginDescriptor* PERENNIS_PLUGIN_DESKTOP_SYMBOL(void) {            \
        static const PerennisPluginDescriptor kDesc = (DescriptorExpr);                          \
        return &kDesc;                                                                           \
    }

#else

#define PERENNIS_EXPORT_PLUGIN(PluginClass, DescriptorExpr)                                      \
    extern "C" const PerennisPluginDescriptor* perennis_plugin_entry(void) {                     \
        static const PerennisPluginDescriptor kDesc = (DescriptorExpr);                          \
        return &kDesc;                                                                           \
    }

#endif
