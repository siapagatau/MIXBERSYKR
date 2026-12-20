// Uji PC untuk cpp/MicCast.h v3 (PENEBAL: dua jalur tanpa delay + kompresor perekat).
// Build: g++ -std=c++17 -O2 -I app/src/main/cpp tools/test_miccast.cpp -o /tmp/test_miccast && /tmp/test_miccast
#define _USE_MATH_DEFINES
#include <cstdio>
#include <cmath>
#include <vector>
#include <random>
#include <algorithm>
#include <chrono>
#include "MicCast.h"
using namespace studio;

static const float SR = 48000.0f;
static double rms(const std::vector<float>& v, size_t a, size_t b) { double s = 0; for (size_t i = a; i < b; ++i) s += (double) v[i] * v[i]; return std::sqrt(s / (b - a)); }
static double tone(const std::vector<float>& v, double f, size_t a, size_t b) {
    double sr = 0, si = 0;
    for (size_t i = a; i < b; ++i) { double ph = 2 * M_PI * f * i / SR; sr += v[i] * std::cos(ph); si += v[i] * std::sin(ph); }
    return 2.0 * std::sqrt(sr * sr + si * si) / (b - a) / std::sqrt(2.0);
}
static double db(double x) { return 20 * std::log10(x + 1e-12); }
static double g_f0 = 120.0;
static double harmDb(const std::vector<float>& v, double f1, double f2, size_t a, size_t b) {
    double e = 0; for (int h = 1; h < 80; ++h) { double f = g_f0 * h; if (f < f1 || f > f2) continue; double t = tone(v, f, a, b); e += t * t; }
    return 10 * std::log10(e + 1e-18);
}
// suara tipis: F0, harmonik menurun, bawah 220 Hz hilang, amplop silabel 4 Hz
static std::vector<float> thinVoice(float f0, float amp, int n, double sylDepth = 0.35) {
    std::vector<float> x(n);
    for (int i = 0; i < n; ++i) {
        double t = i / SR, s = 0;
        for (int h = 1; h <= 70; ++h) {
            double f = f0 * h; if (f > 8000) break;
            double a = 1.0 / (h * (h < 8 ? 0.9 : 1.6));
            double hp = f / std::sqrt(f * f + 220.0 * 220.0);
            s += a * hp * std::sin(2 * M_PI * f * t);
        }
        double env = (1.0 - sylDepth) + sylDepth * (0.5 + 0.5 * std::sin(2 * M_PI * 4 * t - 1.5)) * 2.0 * 0.5 + sylDepth * 0.5;
        x[i] = (float) (amp * 0.35 * s * env);
    }
    return x;
}
static void normRms(std::vector<float>& x, double targetDb) { double r = 0; for (float v : x) r += (double) v * v; r = std::sqrt(r / x.size()); double g = std::pow(10.0, targetDb / 20.0) / r; for (float& v : x) v = (float) (v * g); }
static std::vector<float> run(const std::vector<float>& in, bool en, float isi, float hangat, float bulat) {
    MicCast c; c.prepare(48000); c.setParams(en, isi, hangat, bulat);
    std::vector<float> out(in.size()); size_t i = 0;
    while (i < in.size()) {
        size_t blk = std::min<size_t>(192, in.size() - i);
        c.beginBlock();
        for (size_t k = 0; k < blk; ++k, ++i) out[i] = c.processBass(in[i]);
    }
    return out;
}
// rentang dinamis (p95 - p5 dari rms 50 ms, dB)
static double dynRange(const std::vector<float>& v, size_t a, size_t b) {
    std::vector<double> l; for (size_t s = a; s + 2400 <= b; s += 2400) l.push_back(db(rms(v, s, s + 2400)));
    std::sort(l.begin(), l.end()); return l[(size_t) (l.size() * 0.95)] - l[(size_t) (l.size() * 0.05)];
}

int main() {
    int fails = 0;
    auto check = [&](bool ok, const char* msg) { printf("  [%s] %s\n", ok ? "OK" : "GAGAL", msg); if (!ok) ++fails; };
    const int N = (int) (SR * 4);
    const size_t A = (size_t) (SR * 1.0), B = (size_t) N;
    const float PI_ = 0.60f, PH = 0.35f, PB = 0.45f;   // PREMIUM

    printf("1. OFF = identitas, tanpa NaN\n");
    { auto x = thinVoice(120, 0.5f, N); auto y = run(x, false, 1, 1, 1); double m = 0; bool nan = false;
      for (int i = 0; i < N; ++i) { m = std::fmax(m, std::fabs(x[i] - y[i])); if (std::isnan(y[i])) nan = true; }
      check(m == 0.0 && !nan, "OFF persis sama dengan masukan"); }

    printf("2. Menyatu: respons frekuensi mulus (tidak ada lubang comb / dua suara)\n");
    {
        double mn = 1e9, mx = -1e9; double fmn = 0, fmx = 0;
        for (double f = 80; f <= 4000; f *= 1.06) {
            std::vector<float> x(N); for (int i = 0; i < N; ++i) x[i] = 0.05f * std::sin(2 * M_PI * f * i / SR);   // -29 dBFS rms
            auto y = run(x, true, PI_, PH, PB);
            double gdb = db(tone(y, f, A, B)) - db(tone(x, f, A, B));
            if (gdb < mn) { mn = gdb; fmn = f; } if (gdb > mx) { mx = gdb; fmx = f; }
        }
        printf("     respons 80 Hz - 4 kHz: terendah %+.1f dB @%.0f Hz, tertinggi %+.1f dB @%.0f Hz\n", mn, fmn, mx, fmx);
        check(mn > -2.0, "tidak ada lubang lebih dalam dari -2 dB");
        check(mx > 2.0 && mx < 10.0, "ada isi di low-mid: puncak +2..+10 dB");
    }

    printf("3. Suara tipis jadi berisi\n");
    {
        g_f0 = 120; auto x = thinVoice(120, 0.35f, N); normRms(x, -26.0);
        auto y = run(x, true, PI_, PH, PB);
        double body = harmDb(y, 100, 500, A, B) - harmDb(x, 100, 500, A, B);
        double mid = harmDb(y, 500, 3000, A, B) - harmDb(x, 500, 3000, A, B);
        double top = harmDb(y, 3000, 8000, A, B) - harmDb(x, 3000, 8000, A, B);
        printf("     badan 100-500 Hz %+.1f dB, tengah %+.1f dB, atas %+.1f dB\n", body, mid, top);
        check(body > 3.0, "badan 100-500 Hz naik > 3 dB (PREMIUM; HANGAT lebih)");
        check(mid < body - 1.5, "tengah naik lebih kecil dari badan (tidak nasal)");
        check(top < 1.0 && top > -4.0, "atas tidak naik (maks +1 dB), turun halus");
    }

    printf("4. Rata & bulat: naik-turun level mengecil, tidak memompa\n");
    {
        // suara dengan level naik-turun lebar (ramp 6 dB / 1 dtk)
        g_f0 = 125; std::vector<float> x(N); auto base = thinVoice(125, 1.0f, N, 0.0);
        for (int i = 0; i < N; ++i) x[i] = base[i] * (0.08f + 0.17f * (0.5f + 0.5f * std::sin(2 * M_PI * 0.9 * i / SR)));
        auto y = run(x, true, PI_, PH, PB);
        double d0 = dynRange(x, A, B), d1 = dynRange(y, A, B);
        printf("     rentang dinamis: %.1f dB -> %.1f dB\n", d0, d1);
        check(d1 < d0 - 1.0, "rentang dinamis mengecil > 1 dB");
        check(d1 > d0 * 0.4, "tidak digepengkan berlebihan (tetap natural)");
        // steady vowel: riak level
        auto s = thinVoice(125, 0.5f, N, 0.0); auto ys = run(s, true, PI_, PH, PB);
        double mn = 1e9, mx = -1e9; for (size_t t = A; t + 2400 <= B; t += 2400) { double v = db(rms(ys, t, t + 2400)); mn = std::fmin(mn, v); mx = std::fmax(mx, v); }
        printf("     vokal tetap: riak level %.2f dB\n", mx - mn);
        check(mx - mn < 0.5, "vokal tetap: riak level < 0,5 dB (tanpa pumping)");
    }

    printf("5. Noise lantai tidak terangkat\n");
    {
        std::mt19937 g(1); std::normal_distribution<float> nd(0, 1);
        std::vector<float> x(N); for (int i = 0; i < N; ++i) x[i] = 0.0004f * nd(g);   // ~ -68 dBFS
        auto y = run(x, true, PI_, PH, PB);
        double d = db(rms(y, A, B)) - db(rms(x, A, B));
        printf("     noise -68 dBFS: %+.1f dB\n", d);
        check(d < 3.0, "noise naik < 3 dB");
        for (int i = 0; i < N; ++i) x[i] = 0.0016f * nd(g);   // ~ -56 dBFS (desis ruangan)
        y = run(x, true, PI_, PH, PB); d = db(rms(y, A, B)) - db(rms(x, A, B));
        printf("     noise -56 dBFS: %+.1f dB\n", d);
        check(d < 8.0, "noise -56 dBFS naik < 8 dB");
    }

    printf("6. HANGAT halus, bukan distorsi (sinus 200 Hz, -24 dBFS)\n");
    {
        std::vector<float> x(N); for (int i = 0; i < N; ++i) x[i] = 0.08f * std::sin(2 * M_PI * 200 * i / SR);
        auto y = run(x, true, PI_, 0.6f, 0.0f);
        double f1 = tone(y, 200, A, B), f2 = tone(y, 400, A, B), f3 = tone(y, 600, A, B);
        printf("     2f %.1f dB, 3f %.1f dB relatif dasar\n", db(f2 / f1), db(f3 / f1));
        check(db(f2 / f1) < -20 && db(f3 / f1) < -22, "harmonik di bawah -20 dB (hangat, bukan kasar)");
    }

    printf("7. Puncak dijaga\n");
    {
        g_f0 = 115; auto x = thinVoice(115, 0.6f, N); normRms(x, -26.0); auto y = run(x, true, PI_, PH, PB);
        double pk0 = 0, pk1 = 0; for (size_t i = A; i < B; ++i) { pk0 = std::fmax(pk0, std::fabs(x[i])); pk1 = std::fmax(pk1, std::fabs(y[i])); }
        printf("     puncak %+.1f dB, rms %+.1f dB\n", db(pk1 / pk0), db(rms(y, A, B) / rms(x, A, B)));
        check(db(pk1 / pk0) < 5.0, "puncak naik < 5 dB (limiter studio menjaga sisanya)");
    }

    printf("8. Tanpa klik / NaN saat ON/OFF dan geser knob\n");
    {
        auto x = thinVoice(130, 0.4f, N);
        MicCast c; c.prepare(48000); c.setParams(false, PI_, PH, PB);
        double maxStep = 0; float prev = 0; bool nan = false;
        for (int i = 0; i < N; ) {
            c.beginBlock();
            if (i == N / 4) c.setParams(true, PI_, PH, PB);
            if (i == N / 2) c.setParams(true, 1.0f, 1.0f, 1.0f);
            if (i == 3 * N / 4) c.setParams(false, 1.0f, 1.0f, 1.0f);
            for (int k = 0; k < 192 && i < N; ++k, ++i) {
                float o = c.processBass(x[i]); float l, r; c.processDouble(o, l, r); o += l + r;
                if (std::isnan(o)) nan = true; maxStep = std::fmax(maxStep, std::fabs(o - prev)); prev = o;
            }
        }
        double inStep = 0; for (int i = 1; i < N; ++i) inStep = std::fmax(inStep, std::fabs(x[i] - x[i - 1]));
        printf("     loncatan maks %.4f (masukan %.4f)\n", maxStep, inStep);
        check(!nan, "tanpa NaN"); check(maxStep < inStep * 2.5, "tanpa klik");
    }

    printf("9. CPU\n");
    {
        auto x = thinVoice(120, 0.4f, N); auto t0 = std::chrono::steady_clock::now(); run(x, true, PI_, PH, PB);
        double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        printf("     %.1f ms untuk 4 dtk audio = %.2f%% satu core PC\n", ms, ms / 4000.0 * 100);
        check(ms / 4000.0 < 0.03, "CPU < 3% satu core PC");
    }
    printf("\n%s (%d gagal)\n", fails ? "ADA YANG GAGAL" : "SEMUA LULUS", fails);
    return fails ? 1 : 0;
}
