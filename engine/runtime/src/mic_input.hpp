// Microphone sample generation for the DS emulation core (melon_platform.cpp).
#pragma once

#include <algorithm>
#include <cstdint>
#include <cstring>

#include "mic_sample_data.hpp"

namespace ntr {

// Produces 47.6 kHz signed 16-bit PCM microphone samples: a shout, the embedded 8 kHz blow recording
// ([kSampleStart, kSampleEnd), trimming the silent lead-in and tail), or low-frequency turbulence noise.
//
// A shout and a blow are different sounds to the games, and each fails the other's check. Phantom Hourglass (ov000
// 020d863c, the loudness: the mean square of the last 128 8-bit samples, 0..16129; main 02015740, the blow strength:
// 0..255 from how often the wave crosses the middle) asks a shout for loudness with no blow in it: Eddo's Salvage Arm
// (ov028 02170140) halves what he heard on every frame the blow strength is over 60, and sells at 6000, cheaper at
// 10000 and cheapest at 14000. The blow recording is a blow (strength ~100) and only 6000 loud once halved: "I didn't
// hear anything". The shout is the turbulence noise's slow square wave (strength 0) at full scale: loudness 16129.
class MicGenerator {
public:
    static constexpr uint32_t kSampleStart = 6270;
    static constexpr uint32_t kSampleEnd = 361800;
    static_assert(kSampleStart < kSampleEnd && kSampleEnd <= mic_sample::kSampleCount);

    static constexpr int kShoutLevel = 32767;  // full scale, as a real microphone clips when shouted into

    int read(int16_t* data, int maxlength, bool sample_active, bool blow_active, bool shout_active = false) {
        if (!data || maxlength <= 0) return 0;
        if (shout_active) {  // (first: a shout with a blow in it is not heard as a shout)
            source_pos_ = kSampleStart;
            rate_phase_ = 0;
            noise(data, maxlength, true);
            return maxlength;
        }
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
            noise(data, maxlength, false);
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
    // A square wave of random half periods (~5-9 samples at 8 kHz), at a random level or, loud, at full scale.
    void noise(int16_t* data, int n, bool loud) {
        was_active_ = true;
        if (loud != loud_) loud_ = loud, hold_left_ = 0;  // (the level changes at once)
        for (int i = 0; i < n; i++) {
            if (hold_left_ <= 0) {
                seed_ = seed_ * 1664525u + 1013904223u;
                sign_ = -sign_;
                hold_left_ = 34 + int((seed_ >> 24) % 24u);
                const int mag = loud ? kShoutLevel : 22000 + int((seed_ >> 16) & 0x1FFFu);
                current_ = int16_t(sign_ * mag);
            }
            hold_left_--;
            data[i] = current_;
        }
    }

    uint32_t source_pos_ = kSampleStart;
    uint32_t rate_phase_ = 0;
    uint32_t seed_ = 0x12345678u;
    int sign_ = 1;
    int hold_left_ = 0;
    int16_t current_ = 0;
    bool was_active_ = false;
    bool loud_ = false;
};

}  // namespace ntr
