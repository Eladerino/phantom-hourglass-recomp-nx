// Microphone sample generation for the DS emulation core (melon_platform.cpp).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "mic_sample_data.hpp"

namespace ntr {

// Produces 47.6 kHz signed 16-bit PCM microphone samples from either the embedded 8 kHz blow recording
// ([kSampleStart, kSampleEnd), trimming the silent lead-in and tail) or low-frequency blow-turbulence noise
// (unlike Nyquist white noise, DS blow checks expect sustained low-frequency oscillation while still triggering
// volume-based shout checks).
class MicGenerator {
public:
    static constexpr uint32_t kSampleStart = 6270;
    static constexpr uint32_t kSampleEnd = 361800;
    static_assert(kSampleStart < kSampleEnd && kSampleEnd <= mic_sample::kSampleCount);

    int read(int16_t* data, int maxlength, bool sample_active, bool blow_active) {
        if (!data || maxlength <= 0) return 0;
        if (sample_active) {
            was_active_ = true;
            for (int i = 0; i < maxlength; i++) {
                data[i] = int16_t((int(mic_sample::kSamples[source_pos_]) - 128) << 8);
                rate_phase_ += mic_sample::kSampleRate;
                while (rate_phase_ >= 47619) {
                    rate_phase_ -= 47619;
                    source_pos_++;
                    if (source_pos_ >= kSampleEnd) source_pos_ = kSampleStart;
                }
            }
            return maxlength;
        }
        // Reset to the blow attack so the next press triggers immediately without a silent delay.
        source_pos_ = kSampleStart;
        rate_phase_ = 0;

        if (blow_active) {
            was_active_ = true;
            for (int i = 0; i < maxlength; i++) {
                if (hold_left_ <= 0) {
                    seed_ = seed_ * 1664525u + 1013904223u;
                    sign_ = -sign_;
                    hold_left_ = 34 + int((seed_ >> 24) % 24u);  // ~5-9 samples at 8 kHz, matching DS blow turbulence
                    const int mag = 22000 + int((seed_ >> 16) & 0x1FFFu);
                    current_ = int16_t(sign_ * mag);
                }
                hold_left_--;
                data[i] = current_;
            }
            return maxlength;
        }

        hold_left_ = 0;
        if (was_active_) {
            // Flush a short silence tail once on release so melonDS's CurSample resets to 0 instead of sticking.
            was_active_ = false;
            const int n = std::min(maxlength, 64);
            std::memset(data, 0, size_t(n) * sizeof(int16_t));
            return n;
        }
        return 0;
    }

private:
    uint32_t source_pos_ = kSampleStart;
    uint32_t rate_phase_ = 0;
    uint32_t seed_ = 0x12345678u;
    int sign_ = 1;
    int hold_left_ = 0;
    int16_t current_ = 0;
    bool was_active_ = false;
};

}  // namespace ntr
