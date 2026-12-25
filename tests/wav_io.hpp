#pragma once

#include <perennis/runtime/host_runtime.hpp>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <string>
#include <vector>

namespace perennis::test_harness {

struct WavAudio {
    uint32_t           sample_rate  = 48000u;
    uint16_t           num_channels = 2u;
    std::vector<float> left;
    std::vector<float> right;

    size_t NumFrames() const { return left.size(); }

    void Resize(size_t frames, uint32_t sr = 48000u, uint16_t ch = 2u) {
        sample_rate  = sr;
        num_channels = ch;
        left.assign(frames, 0.0f);
        right.assign(frames, 0.0f);
    }
};

struct SignalMetrics {
    float    rms_l         = 0.0f;
    float    rms_r         = 0.0f;
    float    peak_l        = 0.0f;
    float    peak_r        = 0.0f;
    float    dc_offset_l   = 0.0f;
    float    dc_offset_r   = 0.0f;
    uint32_t nan_inf_count = 0u;
};

namespace detail {

inline void WriteU16LE(std::ofstream& f, uint16_t v) {
    const uint8_t b[2] = {static_cast<uint8_t>(v & 0xFFu), static_cast<uint8_t>((v >> 8u) & 0xFFu)};
    f.write(reinterpret_cast<const char*>(b), 2);
}

inline void WriteU32LE(std::ofstream& f, uint32_t v) {
    const uint8_t b[4] = {
        static_cast<uint8_t>(v & 0xFFu),
        static_cast<uint8_t>((v >> 8u) & 0xFFu),
        static_cast<uint8_t>((v >> 16u) & 0xFFu),
        static_cast<uint8_t>((v >> 24u) & 0xFFu),
    };
    f.write(reinterpret_cast<const char*>(b), 4);
}

inline uint16_t ReadU16LE(const uint8_t* p) {
    return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8u);
}

inline uint32_t ReadU32LE(const uint8_t* p) {
    return static_cast<uint32_t>(p[0]) |
           (static_cast<uint32_t>(p[1]) << 8u) |
           (static_cast<uint32_t>(p[2]) << 16u) |
           (static_cast<uint32_t>(p[3]) << 24u);
}

} // namespace detail

/** Write 16-bit PCM or 32-bit IEEE float stereo/mono WAV file */
inline bool WriteWavFile(const std::string& path, const WavAudio& wav, bool float32 = false) {
    if (wav.num_channels < 1u || wav.num_channels > 2u || wav.sample_rate == 0u) {
        return false;
    }
    const size_t frames = wav.left.size();
    if (wav.num_channels == 2u && wav.right.size() != frames) {
        return false;
    }

    std::ofstream f(path, std::ios::binary);
    if (!f.is_open()) {
        return false;
    }

    const uint16_t audio_format    = float32 ? 3u : 1u;
    const uint16_t bits_per_sample = float32 ? 32u : 16u;
    const uint16_t block_align     = static_cast<uint16_t>(wav.num_channels * (bits_per_sample / 8u));
    const uint32_t byte_rate       = wav.sample_rate * block_align;
    const uint32_t data_bytes      = static_cast<uint32_t>(frames * block_align);
    const uint32_t riff_size       = 36u + data_bytes;

    f.write("RIFF", 4);
    detail::WriteU32LE(f, riff_size);
    f.write("WAVE", 4);

    // fmt chunk
    f.write("fmt ", 4);
    detail::WriteU32LE(f, 16u);
    detail::WriteU16LE(f, audio_format);
    detail::WriteU16LE(f, wav.num_channels);
    detail::WriteU32LE(f, wav.sample_rate);
    detail::WriteU32LE(f, byte_rate);
    detail::WriteU16LE(f, block_align);
    detail::WriteU16LE(f, bits_per_sample);

    // data chunk
    f.write("data", 4);
    detail::WriteU32LE(f, data_bytes);

    for (size_t i = 0; i < frames; ++i) {
        for (uint16_t ch = 0; ch < wav.num_channels; ++ch) {
            const float s = (ch == 0u) ? wav.left[i] : wav.right[i];
            if (float32) {
                uint32_t bits = 0u;
                std::memcpy(&bits, &s, sizeof(bits));
                detail::WriteU32LE(f, bits);
            } else {
                const float clamped = std::max(-1.0f, std::min(1.0f, std::isfinite(s) ? s : 0.0f));
                const int16_t pcm   = static_cast<int16_t>(std::lround(clamped * 32767.0f));
                detail::WriteU16LE(f, static_cast<uint16_t>(pcm));
            }
        }
    }

    return f.good();
}

/** Read 16-bit PCM or 32-bit IEEE float mono/stereo WAV file */
inline bool ReadWavFile(const std::string& path, WavAudio& out_wav) {
    std::ifstream f(path, std::ios::binary | std::ios::ate);
    if (!f.is_open()) {
        return false;
    }
    const std::streamsize file_sz = f.tellg();
    if (file_sz < 44) {
        return false;
    }
    std::vector<uint8_t> raw(static_cast<size_t>(file_sz));
    f.seekg(0, std::ios::beg);
    f.read(reinterpret_cast<char*>(raw.data()), file_sz);
    if (!f.good()) {
        return false;
    }

    if (std::memcmp(raw.data(), "RIFF", 4) != 0 || std::memcmp(raw.data() + 8, "WAVE", 4) != 0) {
        return false;
    }

    uint16_t audio_format    = 0u;
    uint16_t num_channels    = 0u;
    uint32_t sample_rate     = 0u;
    uint16_t bits_per_sample = 0u;
    bool     have_fmt        = false;

    const uint8_t* data_ptr  = nullptr;
    uint32_t       data_size = 0u;

    size_t pos = 12u;
    while (pos + 8u <= raw.size()) {
        const uint8_t* hdr = raw.data() + pos;
        const uint32_t csz = detail::ReadU32LE(hdr + 4);
        pos += 8u;
        if (pos + csz > raw.size()) {
            return false;
        }
        if (std::memcmp(hdr, "fmt ", 4) == 0 && csz >= 16u) {
            audio_format    = detail::ReadU16LE(raw.data() + pos + 0u);
            num_channels    = detail::ReadU16LE(raw.data() + pos + 2u);
            sample_rate     = detail::ReadU32LE(raw.data() + pos + 4u);
            bits_per_sample = detail::ReadU16LE(raw.data() + pos + 14u);
            have_fmt        = true;
        } else if (std::memcmp(hdr, "data", 4) == 0) {
            data_ptr  = raw.data() + pos;
            data_size = csz;
        }
        pos += csz + (csz & 1u);
    }

    if (!have_fmt || !data_ptr || num_channels < 1u || num_channels > 2u || sample_rate == 0u) {
        return false;
    }
    const bool is_pcm16   = (audio_format == 1u && bits_per_sample == 16u);
    const bool is_float32 = (audio_format == 3u && bits_per_sample == 32u);
    if (!is_pcm16 && !is_float32) {
        return false;
    }

    const size_t bytes_per_sample = bits_per_sample / 8u;
    const size_t frame_bytes      = bytes_per_sample * num_channels;
    const size_t frames           = data_size / frame_bytes;

    out_wav.Resize(frames, sample_rate, num_channels);
    for (size_t i = 0; i < frames; ++i) {
        const uint8_t* frame = data_ptr + i * frame_bytes;
        float          ch[2] = {0.0f, 0.0f};
        for (uint16_t c = 0; c < num_channels; ++c) {
            const uint8_t* sp = frame + c * bytes_per_sample;
            if (is_pcm16) {
                const int16_t pcm = static_cast<int16_t>(detail::ReadU16LE(sp));
                ch[c]             = static_cast<float>(pcm) / 32768.0f;
            } else {
                const uint32_t bits = detail::ReadU32LE(sp);
                std::memcpy(&ch[c], &bits, sizeof(float));
            }
        }
        out_wav.left[i]  = ch[0];
        out_wav.right[i] = (num_channels == 2u) ? ch[1] : ch[0];
    }
    return true;
}

/** Generate standard test signals */
inline WavAudio GenerateImpulse(size_t frames, uint32_t sr = 48000u, float amp = 0.9f, size_t offset = 64u) {
    WavAudio w;
    w.Resize(frames, sr, 2u);
    if (offset < frames) {
        w.left[offset]  = amp;
        w.right[offset] = amp;
    }
    return w;
}

inline WavAudio GenerateSine(size_t frames, float freq_hz, float amp = 0.5f, uint32_t sr = 48000u) {
    WavAudio w;
    w.Resize(frames, sr, 2u);
    constexpr float kTwoPi = 6.28318530717958647692f;
    for (size_t i = 0; i < frames; ++i) {
        const float s = amp * std::sin(kTwoPi * freq_hz * static_cast<float>(i) / static_cast<float>(sr));
        w.left[i]     = s;
        w.right[i]    = s;
    }
    return w;
}

inline WavAudio GenerateGuitarChordBurst(size_t frames, uint32_t sr = 48000u, float burst_sec = 0.35f) {
    WavAudio w;
    w.Resize(frames, sr, 2u);
    constexpr float kTwoPi   = 6.28318530717958647692f;
    const float     freqs[4] = {196.00f, 246.94f, 293.66f, 392.00f}; // G major triad + octave
    const size_t    burst_n  = std::min(frames, static_cast<size_t>(burst_sec * static_cast<float>(sr)));
    for (size_t i = 0; i < burst_n; ++i) {
        const float t   = static_cast<float>(i) / static_cast<float>(sr);
        const float env = std::min(1.0f, t / 0.005f) * std::exp(-t * 5.5f);
        float       s   = 0.0f;
        for (float f : freqs) {
            s += 0.18f * std::sin(kTwoPi * f * t) + 0.06f * std::sin(kTwoPi * 2.0f * f * t);
        }
        w.left[i]  = s * env;
        w.right[i] = s * env;
    }
    return w;
}

inline WavAudio GenerateLogChirp(size_t frames, float f0_hz, float f1_hz, float amp = 0.45f, uint32_t sr = 48000u) {
    WavAudio w;
    w.Resize(frames, sr, 2u);
    constexpr float kTwoPi = 6.28318530717958647692f;
    const double    T      = static_cast<double>(frames) / static_cast<double>(sr);
    const double    k      = std::log(static_cast<double>(f1_hz) / static_cast<double>(f0_hz)) / std::max(T, 1e-6);
    for (size_t i = 0; i < frames; ++i) {
        const double t     = static_cast<double>(i) / static_cast<double>(sr);
        const double phase = kTwoPi * static_cast<double>(f0_hz) * (std::exp(k * t) - 1.0) / k;
        const float  s     = amp * static_cast<float>(std::sin(phase));
        w.left[i]          = s;
        w.right[i]         = s;
    }
    return w;
}

inline SignalMetrics ComputeMetrics(const WavAudio& w, size_t start_frame = 0u, size_t end_frame = 0u) {
    SignalMetrics m{};
    const size_t  n = w.NumFrames();
    if (n == 0u || start_frame >= n) {
        return m;
    }
    const size_t stop = (end_frame == 0u || end_frame > n) ? n : end_frame;
    if (stop <= start_frame) {
        return m;
    }

    double sum_sq_l = 0.0;
    double sum_sq_r = 0.0;
    double sum_l    = 0.0;
    double sum_r    = 0.0;
    size_t valid_n  = 0u;

    for (size_t i = start_frame; i < stop; ++i) {
        const float l = w.left[i];
        const float r = w.right[i];
        if (!std::isfinite(l) || !std::isfinite(r)) {
            ++m.nan_inf_count;
            continue;
        }
        const float al = std::fabs(l);
        const float ar = std::fabs(r);
        if (al > m.peak_l) m.peak_l = al;
        if (ar > m.peak_r) m.peak_r = ar;
        sum_sq_l += static_cast<double>(l) * l;
        sum_sq_r += static_cast<double>(r) * r;
        sum_l += l;
        sum_r += r;
        ++valid_n;
    }

    if (valid_n > 0u) {
        const double inv = 1.0 / static_cast<double>(valid_n);
        m.rms_l          = static_cast<float>(std::sqrt(sum_sq_l * inv));
        m.rms_r          = static_cast<float>(std::sqrt(sum_sq_r * inv));
        m.dc_offset_l    = static_cast<float>(sum_l * inv);
        m.dc_offset_r    = static_cast<float>(sum_r * inv);
    }
    return m;
}

/** Process an entire WavAudio buffer offline through HostRuntime, invoking ProcessBackground periodically */
inline WavAudio RenderOffline(perennis::runtime::HostRuntime& rt,
                              const WavAudio& input,
                              uint32_t block_size = 48u,
                              uint32_t bg_interval_blocks = 8u) {
    WavAudio out;
    out.Resize(input.NumFrames(), input.sample_rate, 2u);

    std::vector<float> in_l(block_size, 0.0f);
    std::vector<float> in_r(block_size, 0.0f);
    std::vector<float> out_l(block_size, 0.0f);
    std::vector<float> out_r(block_size, 0.0f);

    const float* in_ptrs[2]  = {in_l.data(), in_r.data()};
    float*       out_ptrs[2] = {out_l.data(), out_r.data()};

    size_t   pos   = 0u;
    uint32_t block = 0u;
    while (pos < input.NumFrames()) {
        const uint32_t n = static_cast<uint32_t>(std::min<size_t>(block_size, input.NumFrames() - pos));
        for (uint32_t i = 0; i < n; ++i) {
            in_l[i] = input.left[pos + i];
            in_r[i] = input.right[pos + i];
        }
        rt.ProcessAudio(in_ptrs, out_ptrs, 2u, n);
        for (uint32_t i = 0; i < n; ++i) {
            out.left[pos + i]  = out_l[i];
            out.right[pos + i] = out_r[i];
        }
        if (bg_interval_blocks > 0u && (block % bg_interval_blocks) == 0u) {
            rt.ProcessBackground();
        }
        pos += n;
        ++block;
    }
    return out;
}

} // namespace perennis::test_harness
