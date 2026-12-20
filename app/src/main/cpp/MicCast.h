#pragma once
// PENEBAL (MicCast) v3: suara mic "bulat, berisi, jelas, menyatu" seperti suara streamer / siaran.
//
// Rahasianya BUKAN dobel / delay. Yang dilakukan studio: DUA JALUR dari satu mic dijumlahkan TANPA delay, lalu direkat:
//   jalur 1 = suara asli (jernih, tidak disentuh),
//   jalur 2 = "mic badan": pita 90 Hz - 520 Hz (filter orde-1: fase tidak pernah membatalkan suara asli) dikompres KERAS (suara kecil ikut terangkat, tetap rata), dihangatkan (saturasi lembut),
//             lalu dicampur di bawah suara asli (kompresi paralel ala New York),
//   lalu satu kompresor lembut "perekat" di hasil campuran supaya dua jalur terdengar SATU suara yang bulat.
// Karena kedua jalur berasal dari sumber & fase yang sama (nol delay), hasilnya menyatu, tidak terdengar seperti dua suara / gema.
//
// Tiga knob (kunci lama dipertahankan: mcast.padat = ISI, mcast.hangat = HANGAT, mcast.jernih = BULAT):
//   ISI     0..1  seberapa banyak "mic badan" dicampur (maks -1 dB di bawah suara asli) + EQ dada halus (rak 150 Hz +3 dB, bukit 250 Hz +2 dB).
//   HANGAT  0..1  kehangatan jalur badan: saturasi lembut asimetris (harmonik genap) + rak atas 7 kHz turun maks 2,5 dB.
//   BULAT   0..1  kompresor perekat di hasil campuran: rasio 1,6:1 .. 3:1, makeup sampai +1,5 dB, puncak dibulatkan.
//
// Anti-robotik: tanpa delay / modulasi / pitch; saturasi bekerja pada jalur yang levelnya SUDAH rata (drive tetap, tidak ada
// pembagian per sampel); kompresor memakai lutut lembut 8-10 dB, attack 4-12 ms, release 120-160 ms; lantai senyap dikunci
// (noise tidak ikut terangkat).
//
// Posisi di KaraokeEngine::onAudioReady (tidak berubah): ... -> EQ mic -> NGUK + DENSITY -> [processBass] -> STUDIO (limiter) -> KERAS + SILK
//   -> [processDouble: tidak dipakai lagi, selalu 0 (API dipertahankan)].  Semua per-sample = NOL latency.

#include <atomic>
#include <cmath>
#include <algorithm>
#include "MicStudio.h"   // Biquad, fastTanh

namespace studio {

// Filter orde-1 (6 dB/oktaf): fase tidak pernah melewati +-90 derajat -> bila dijumlahkan dengan sinyal asli TIDAK ada pembatalan (comb / lubang).
struct OnePoleLp {
    float a = 0.1f, z = 0.0f;
    void set(float fs, float f) { a = 1.0f - std::exp(-2.0f * (float) M_PI * f / fs); }
    inline float lp(float x) { z += a * (x - z); return z; }
    inline float hp(float x) { z += a * (x - z); return x - z; }
    void reset() { z = 0.0f; }
};

class MicCast {
public:
    void prepare(int sampleRate) {
        sr_ = sampleRate > 0 ? (float) sampleRate : 48000.0f;
        mixStep_ = 1.0f / (0.015f * sr_);
        bHp_.set(sr_, 90.0f);
        bLp_.set(sr_, 520.0f);
        bOutLp_.set(sr_, 3000.0f);                  // harmonik hasil saturasi tidak boleh sampai ke desis
        bOutHp_.set(sr_, 60.0f);                    // buang DC dari bias asimetris
        bAtk_ = 1.0f - std::exp(-1.0f / (0.004f * sr_));
        bRel_ = 1.0f - std::exp(-1.0f / (0.140f * sr_));
        gAtk_ = 1.0f - std::exp(-1.0f / (0.012f * sr_));
        gRel_ = 1.0f - std::exp(-1.0f / (0.160f * sr_));
        gainSm_ = 1.0f - std::exp(-1.0f / (0.001f * sr_));   // haluskan gain 1 ms (tanpa zipper)
        appliedIsi_ = appliedWarm_ = -1.0f;
        resetStates();
        mix_ = 0.0f;
    }

    // isi / hangat / bulat = 0..1 (Kotlin memetakan nama; arti nilai di MicCast.kt). Param ke-4 = BULAT (dulu LEBAR).
    void setParams(bool enabled, float isi, float hangat, float bulat) {
        enabled_.store(enabled, std::memory_order_relaxed);
        isi_.store(clamp(isi, 0.0f, 1.0f), std::memory_order_relaxed);
        hangat_.store(clamp(hangat, 0.0f, 1.0f), std::memory_order_relaxed);
        bulat_.store(clamp(bulat, 0.0f, 1.0f), std::memory_order_relaxed);
    }

    // Sekali per callback.
    void beginBlock() {
        isiT_ = isi_.load(std::memory_order_relaxed);
        warmT_ = hangat_.load(std::memory_order_relaxed);
        bulatT_ = bulat_.load(std::memory_order_relaxed);
        isiB_ += (isiT_ - isiB_) * 0.25f;
        warmB_ += (warmT_ - warmB_) * 0.25f;
        bulatB_ += (bulatT_ - bulatB_) * 0.25f;
        if (std::fabs(isiB_ - isiT_) < 0.002f) isiB_ = isiT_;
        if (std::fabs(warmB_ - warmT_) < 0.002f) warmB_ = warmT_;
        if (std::fabs(bulatB_ - bulatT_) < 0.002f) bulatB_ = bulatT_;
        if (isiB_ != appliedIsi_) {
            bodyLs_.lowShelf(sr_, 150.0f, kEqShelfDb * isiB_, 0.7f);
            bodyPk_.peaking(sr_, 250.0f, kEqPeakDb * isiB_, 0.8f);
            appliedIsi_ = isiB_;
        }
        if (warmB_ != appliedWarm_) {
            warmHs_.highShelf(sr_, 7000.0f, kWarmTopDb * warmB_, 0.7f);
            appliedWarm_ = warmB_;
        }
        if (!enabled_.load(std::memory_order_relaxed) && mix_ <= 0.0f && wasActive_) {
            resetStates();
            wasActive_ = false;
        }
    }

    inline float processBass(float x) {
        const bool on = enabled_.load(std::memory_order_relaxed);
        if (on) { mix_ += mixStep_; if (mix_ > 1.0f) mix_ = 1.0f; }
        else    { mix_ -= mixStep_; if (mix_ < 0.0f) mix_ = 0.0f; }
        if (mix_ <= 0.0f) return x;
        wasActive_ = true;
        const float isi = isiB_, warm = warmB_, bulat = bulatB_;

        float y = x;
        if (isi > 0.002f) {
            y = bodyPk_.process(bodyLs_.process(y));                 // EQ dada halus

            // ---- jalur 2: "mic badan" = pita 90 Hz - 1,1 kHz, kompresi keras, saturasi lembut ----
            const float s = bLp_.lp(bHp_.hp(x));
            const float g = compGain(bEnv_, s, bAtk_, bRel_, kBThr, kBRatio, kBKnee, kBMakeup, bG_);
            float c = s * g;
            if (warm > 0.002f) {
                const float d = 1.0f + 3.0f * warm;                  // levelnya sudah rata -> drive tetap
                const float k = 0.10f + 0.12f * warm;                // asimetri kecil -> harmonik genap (hangat)
                const float sat = (fastTanh(d * c * kSatIn + k) - fastTanh(k)) / (d * kSatIn * (1.0f - fastTanh(k) * fastTanh(k)));
                c = sat;
            }
            c = bOutLp_.lp(bOutHp_.hp(c));
            y += c * (kBodyMix * isi);                               // dijumlahkan, nol delay
        }

        // ---- perekat: kompresor lembut di hasil campuran ----
        if (bulat > 0.002f) {
            const float ratio = 1.6f + 1.4f * bulat;
            const float g = compGain(gEnv_, y, gAtk_, gRel_, kGThr, ratio, kGKnee, kGMakeup * bulat, gG_);
            y *= g;
        }
        if (warm > 0.002f) y = warmHs_.process(y);
        return x + (y - x) * mix_;
    }

    /** Tidak dipakai lagi (dobel dihapus di v3): selalu 0. API dipertahankan supaya KaraokeEngine tidak berubah. */
    inline void processDouble(float, float& wl, float& wr) { wl = 0.0f; wr = 0.0f; }

    void publish() {}
    float getReductionDb() const { return 0.0f; }

private:
    static float clamp(float v, float lo, float hi) { return std::fmax(lo, std::fmin(hi, v)); }
    static inline float smooth01(float t) { t = t < 0.0f ? 0.0f : (t > 1.0f ? 1.0f : t); return t * t * (3.0f - 2.0f * t); }

    // Kompresor feed-forward lutut lembut. Mengembalikan gain linear (sudah dihaluskan 1 ms). Makeup naik penuh hanya di atas lantai senyap
    // (-66..-58 dBFS): noise tidak ikut terangkat.
    inline float compGain(float& env, float in, float atk, float rel, float thrDb, float ratio, float kneeDb, float makeupDb, float& gSm) const {
        const float a = std::fabs(in);
        env += ((a > env) ? atk : rel) * (a - env);
        const float lvl = 8.685890f * std::log(env + 1.0e-9f);       // dBFS
        const float over = lvl - thrDb;
        float gr = 0.0f;                                             // dB (<= 0)
        const float slope = 1.0f / ratio - 1.0f;
        if (2.0f * over > kneeDb) gr = slope * over;
        else if (2.0f * over > -kneeDb) { const float t = over + 0.5f * kneeDb; gr = slope * t * t / (2.0f * kneeDb); }
        const float fade = smooth01((lvl + 66.0f) * (1.0f / 8.0f));
        const float gDb = gr + makeupDb * fade;
        const float target = std::exp(gDb * 0.1151293f);
        gSm += (target - gSm) * gainSm_;
        return gSm;
    }

    void resetStates() {
        bodyLs_.reset(); bodyPk_.reset(); warmHs_.reset();
        bHp_.reset(); bLp_.reset(); bOutLp_.reset(); bOutHp_.reset();
        bEnv_ = gEnv_ = 0.0f; bG_ = gG_ = 1.0f;
        isiB_ = isiT_; warmB_ = warmT_; bulatB_ = bulatT_;
        appliedIsi_ = appliedWarm_ = -1.0f;
    }

    // ---- konstanta (ditetapkan lewat uji PC: tools/test_miccast.cpp) ----
    static constexpr float kEqShelfDb = 3.0f;      // ISI penuh
    static constexpr float kEqPeakDb = 2.0f;
    static constexpr float kWarmTopDb = -2.5f;
    static constexpr float kBThr = -38.0f;         // jalur badan: ambang dBFS
    static constexpr float kBRatio = 4.0f;
    static constexpr float kBKnee = 10.0f;
    static constexpr float kBMakeup = 13.5f;       // satu dengan: sinyal -20 dBFS kira-kira keluar sama, suara kecil naik
    static constexpr float kBodyMix = 1.30f;       // ISI penuh: jalur badan ~ +1 dB di atas suara asli (dicampur di bawah suara asli pada ISI .6)
    static constexpr float kSatIn = 3.5f;
    static constexpr float kGThr = -22.0f;         // perekat
    static constexpr float kGKnee = 8.0f;
    static constexpr float kGMakeup = 1.5f;

    std::atomic<bool> enabled_{false};
    std::atomic<float> isi_{0.60f}, hangat_{0.35f}, bulat_{0.45f};

    float isiT_ = 0.60f, warmT_ = 0.35f, bulatT_ = 0.45f;
    float isiB_ = 0.60f, warmB_ = 0.35f, bulatB_ = 0.45f;
    float appliedIsi_ = -1.0f, appliedWarm_ = -1.0f;
    float sr_ = 48000.0f;
    float mix_ = 0.0f, mixStep_ = 0.0014f;
    bool wasActive_ = false;

    Biquad bodyLs_, bodyPk_, warmHs_;
    OnePoleLp bHp_, bLp_, bOutLp_, bOutHp_;
    float bEnv_ = 0.0f, gEnv_ = 0.0f, bG_ = 1.0f, gG_ = 1.0f;
    float bAtk_ = 0.05f, bRel_ = 0.001f, gAtk_ = 0.05f, gRel_ = 0.001f, gainSm_ = 0.02f;
};

} // namespace studio
