// Measures the claims Corpsewall is built on, against a synthetic palm-muted chug.
//
// Tests wall.h directly. The two parameter mappings are copied from Corpsewall.cpp rather than
// shared, so if those are edited this file has to follow - the numbers below are meaningless
// if it drifts out of step.
//
// build: c++ -O2 -std=c++17 -I../src wall_test.cpp -o wall_test

#include "../src/wall.h"

#include <cmath>
#include <cstdio>
#include <vector>
#include <algorithm>
#include <cstdlib>

static constexpr float SR = 44100.0f;

static float scatterMs(float pct) { return 2.0f + pct * 0.28f; }
static float driftCents(float pct) { return pct * 0.18f; }

// A palm-muted chug: a hard pick transient over a decaying low tone, repeated on the 16th.
static std::vector<float> chug(float bpm, float seconds, int* onsetsOut)
{
    const int n = (int)(seconds * SR);
    std::vector<float> x((size_t)n, 0.0f);
    const float step = 60.0f / bpm / 4.0f;             // one 16th
    const int stride = (int)(step * SR);
    int count = 0;
    wall::Rng rng; rng.seed(7);
    for (int start = 0; start + stride < n; start += stride, ++count)
    {
        const float f0 = 82.41f;                        // low E
        for (int i = 0; i < stride; ++i)
        {
            const float t = (float)i / SR;
            const float body = std::sin(2.0f * wall::kPi * f0 * t) * std::exp(-t * 26.0f);
            const float pick = rng.bi() * std::exp(-t * 900.0f);   // the attack
            x[(size_t)(start + i)] += 0.6f * body + 0.5f * pick;
        }
    }
    if (onsetsOut) *onsetsOut = count;
    return x;
}

static float rms(const std::vector<float>& v)
{
    double s = 0.0;
    for (float x : v) s += (double)x * x;
    return (float)std::sqrt(s / (double)(v.size() ? v.size() : 1));
}

static float correlation(const std::vector<float>& a, const std::vector<float>& b)
{
    double sa = 0, sb = 0, sab = 0;
    for (size_t i = 0; i < a.size(); ++i) { sa += a[i]*a[i]; sb += b[i]*b[i]; sab += a[i]*b[i]; }
    const double d = std::sqrt(sa * sb);
    return d > 0 ? (float)(sab / d) : 0.0f;
}

struct Run { std::vector<float> v[4]; int onsets; };

static Run render(const std::vector<float>& in, float spreadPct, float driftPct,
                  float atkPct, float tonePct, int nv, float sense)
{
    Run r; r.onsets = 0;
    wall::Onset det; det.setSampleRate(SR);
    wall::Voice voice[4];
    const float scatter = scatterMs(spreadPct), cents = driftCents(driftPct);
    for (int v = 0; v < nv; ++v)
    {
        voice[v].setSampleRate(SR, 0x9e3779b9u * (uint32_t)(v + 1) + 0x85ebca6bu);
        voice[v].setCharacter(tonePct * 0.01f, v, nv);
        voice[v].setBase(9.0f + 7.0f * (float)v);
        voice[v].setDrift(cents, 3.0f + 2.0f * scatter * 0.1f);
        r.v[v].resize(in.size());
    }
    for (size_t i = 0; i < in.size(); ++i)
    {
        if (det.tick(in[i], sense))
        {
            ++r.onsets;
            for (int v = 0; v < nv; ++v) voice[v].strike(scatter, atkPct * 0.01f);
        }
        for (int v = 0; v < nv; ++v) r.v[v][i] = voice[v].tick(in[i]);
    }
    return r;
}

// A riff with dynamics: accented downbeats, ghosted in between, over a little amp hiss. If
// SENSE does nothing here it does nothing anywhere, and the knob is dead weight.
static std::vector<float> dynamicRiff(float bpm, float seconds, int* hard, int* soft)
{
    const int n = (int)(seconds * SR);
    std::vector<float> x((size_t)n, 0.0f);
    const int stride = (int)(60.0f / bpm / 4.0f * SR);
    wall::Rng rng; rng.seed(11);
    int h = 0, s2 = 0;
    for (int start = 0, k = 0; start + stride < n; start += stride, ++k)
    {
        const bool accent = (k % 4) == 0;
        const float amp = accent ? 1.0f : 0.22f;
        if (accent) ++h; else ++s2;
        for (int i = 0; i < stride; ++i)
        {
            const float t = (float)i / SR;
            const float body = std::sin(2.0f * wall::kPi * 82.41f * t) * std::exp(-t * 26.0f);
            const float pick = rng.bi() * std::exp(-t * 900.0f);
            x[(size_t)(start + i)] += amp * (0.6f * body + 0.5f * pick);
        }
    }
    for (int i = 0; i < n; ++i) x[(size_t)i] += rng.bi() * 0.002f;   // amp hiss
    if (hard) *hard = h;
    if (soft) *soft = s2;
    return x;
}

// A distorted power chord (root, fifth, octave saws through a hard tanh), either re-picked on a
// grid or held. This is the material 1.1.0's detector failed on: a clipped chord is near a
// square wave, and each of its edges looked like a pick to a 1.5 ms envelope.
static float sawStep(float& ph, float hz) { ph += hz / SR; ph -= std::floor(ph); return 2.0f * ph - 1.0f; }
static std::vector<float> distorted(float root, float bpm, float perBeat, float seconds,
                                    float decay, bool held, int* notes)
{
    const int n = (int)(seconds * SR);
    std::vector<float> x((size_t)n, 0.0f);
    wall::Rng rng; rng.seed(3);
    float ph[3] = {0.0f, 0.3f, 0.6f};
    const float mul[3] = {1.0f, 1.4983f, 2.0f};
    const int stride = held ? n + 1 : (int)(60.0f / bpm / perBeat * SR);
    int c = 0;
    for (int s = 0; s < n; s += stride, ++c)
    {
        const int len = std::min(stride, n - s);
        for (int i = 0; i < len; ++i)
        {
            const float t = (float)i / SR;
            float v = 0.0f;
            for (int k = 0; k < 3; ++k) v += sawStep(ph[k], root * mul[k] * (1.0f + 0.0006f * (float)k));
            const float env = std::exp(-t * decay) * (1.0f - std::exp(-t * 600.0f));
            const float pick = rng.bi() * std::exp(-t * 700.0f);
            x[(size_t)(s + i)] = 0.5f * std::tanh(10.0f * (0.3f * v * env + 0.4f * pick * env + 0.01f * rng.bi()));
        }
    }
    if (notes) *notes = c;
    return x;
}

static int countOnsets(const std::vector<float>& x, float sense)
{
    wall::Onset det; det.setSampleRate(SR);
    int c = 0;
    for (float v : x) if (det.tick(v, sense)) ++c;
    return c;
}

int main()
{
    bool failed = false;
    int expected = 0;
    const std::vector<float> in = chug(140.0f, 4.0f, &expected);

    std::printf("== onset detection (140 bpm 16ths, %d picks in 4 s) ==\n", expected);
    for (float sense : {0.3f, 0.6f, 0.9f})
    {
        Run r = render(in, 38, 30, 35, 45, 4, sense);
        std::printf("   sense %.1f -> %3d onsets  (%+d)\n", sense, r.onsets, r.onsets - expected);
    }

    int nh = 0, ns = 0;
    const std::vector<float> dyn = dynamicRiff(140.0f, 4.0f, &nh, &ns);
    std::printf("\n== does SENSE discriminate? (%d accents, %d ghost notes) ==\n", nh, ns);
    for (float sense : {0.0f, 0.25f, 0.5f, 0.75f, 1.0f})
    {
        Run r = render(dyn, 38, 30, 35, 45, 4, sense);
        std::printf("   sense %4.2f -> %3d onsets   %s\n", sense, r.onsets,
            r.onsets <= nh + 2 ? "(accents only)" : (r.onsets >= nh + ns - 2 ? "(everything)" : "(in between)"));
    }

    {   // sustained material must not re-roll constantly, or a held note warbles
        const int n = (int)(3.0f * SR);
        std::vector<float> hold((size_t)n);
        wall::Rng rg; rg.seed(5);
        for (int i = 0; i < n; ++i)
        {
            const float t = (float)i / SR;
            hold[(size_t)i] = 0.4f * (std::sin(2.0f*wall::kPi*146.8f*t) + 0.5f*std::sin(2.0f*wall::kPi*293.7f*t))
                              * (1.0f - std::exp(-t * 30.0f)) + rg.bi() * 0.002f;
        }
        std::printf("\n== sustained note: re-rolls over 3 s (fewer is better) ==\n");
        for (float sense : {0.25f, 0.6f, 1.0f})
        {
            Run r = render(hold, 38, 30, 35, 45, 4, sense);
            std::printf("   sense %4.2f -> %d\n", sense, r.onsets);
        }
    }

    std::printf("\n== decorrelation: do the voices stop agreeing as SPREAD opens? ==\n");
    for (float sp : {0.0f, 20.0f, 38.0f, 70.0f, 100.0f})
    {
        Run r = render(in, sp, 30, 35, 45, 4, 0.6f);
        const float c01 = correlation(r.v[0], r.v[1]);
        std::printf("   spread %5.1f%% (%.1f ms) -> voice0 vs voice1 correlation %.3f\n",
                    sp, scatterMs(sp), c01);
    }

    std::printf("\n== mono collapse: what the wall loses when summed ==\n");
    for (float sp : {0.0f, 20.0f, 38.0f, 70.0f, 100.0f})
    {
        Run r = render(in, sp, 30, 35, 45, 4, 0.6f);
        std::vector<float> L(in.size(), 0.0f), R(in.size(), 0.0f), M(in.size(), 0.0f);
        const float pan[4] = { -1.0f, 1.0f, -0.62f, 0.62f };
        float gl[4], gr[4];
        for (int v = 0; v < 4; ++v)
        {
            const float a = (pan[v] + 1.0f) * 0.25f * wall::kPi;
            gl[v] = std::cos(a); gr[v] = std::sin(a);
        }
        for (size_t i = 0; i < in.size(); ++i)
        {
            for (int v = 0; v < 4; ++v) { L[i] += r.v[v][i] * gl[v]; R[i] += r.v[v][i] * gr[v]; }
            M[i] = 0.5f * (L[i] + R[i]);
        }
        const float st = std::sqrt(0.5f * (rms(L)*rms(L) + rms(R)*rms(R)));
        std::printf("   spread %5.1f%% -> stereo %.4f, mono %.4f, loss %5.2f dB\n",
                    sp, st, rms(M), 20.0f * std::log10(rms(M) / (st > 0 ? st : 1e-9f)));
    }

    std::printf("\n== drift stays inside the knob (measured from the delay's own motion) ==\n");
    for (float dr : {0.0f, 30.0f, 60.0f, 100.0f})
    {
        // A silent-but-nonzero input: what is wanted is the read pointer's velocity, so feed a
        // steady tone and track the voice's delay through its own API surface instead.
        wall::Voice v; v.setSampleRate(SR, 0x9e3779b9u);
        v.setBase(16.0f);
        v.setDrift(driftCents(dr), 3.0f);
        v.strike(0.0f, 0.0f);
        for (int i = 0; i < (int)(0.5f * SR); ++i) v.tick(0.0f);   // settle past the crossfade
        // Run it and watch where a known impulse comes out, sampled over time.
        float worst = 0.0f, prevLag = -1.0f;
        for (int blockIdx = 0; blockIdx < 40; ++blockIdx)
        {
            // find the lag by sending an impulse and locating the peak
            wall::Voice probe = v;   // copy: same state, so the lag measured is the live one
            int peak = 0; float best = 0.0f;
            for (int i = 0; i < 4096; ++i)
            {
                const float y = probe.tick(i == 0 ? 1.0f : 0.0f);
                if (std::fabs(y) > best) { best = std::fabs(y); peak = i; }
            }
            if (prevLag >= 0.0f)
            {
                const float dLag = ((float)peak - prevLag) / 4096.0f;     // samples per sample
                const float cents = 1200.0f * std::log2(1.0f / (1.0f - dLag));
                if (std::fabs(cents) > worst) worst = std::fabs(cents);
            }
            prevLag = (float)peak;
            for (int i = 0; i < 4096; ++i) v.tick(0.0f);
        }
        std::printf("   drift knob %5.1f%% (limit %.2f cents) -> measured peak %.2f cents  %s\n",
                    dr, driftCents(dr), worst,
                    worst <= driftCents(dr) * 1.35f + 0.05f ? "ok" : "OVER");
    }

    {
        std::printf("\n== distorted guitar: re-rolls should match the notes played ==\n");
        int nE = 0, nB = 0;
        const auto chugE = distorted(82.41f, 140.0f, 4.0f, 4.0f, 30.0f, false, &nE);
        const auto chugB = distorted(61.74f, 140.0f, 4.0f, 4.0f, 30.0f, false, &nB);
        const auto holdE = distorted(82.41f, 0, 1, 4.0f, 0.6f, true, nullptr);
        const auto holdD = distorted(73.42f, 0, 1, 4.0f, 0.6f, true, nullptr);
        const auto holdB = distorted(61.74f, 0, 1, 4.0f, 0.6f, true, nullptr);
        bool ok = true;
        for (float sense : {0.3f, 0.6f, 1.0f})
        {
            const int a = countOnsets(chugE, sense), b = countOnsets(chugB, sense);
            const int e = countOnsets(holdE, sense), d = countOnsets(holdD, sense), bb = countOnsets(holdB, sense);
            std::printf("   sense %.1f -> chug E %d/%d, chug B %d/%d, held E %d, held D %d, held B %d (want 1)\n",
                        sense, a, nE, b, nB, e, d, bb);
            if (e > 2 || d > 2 || bb > 2 || std::abs(a - nE) > 2 || std::abs(b - nB) > 2) ok = false;
        }
        std::printf("   %s\n", ok ? "ok" : "FAIL");
        if (!ok) failed = true;
    }
    {
        // No voice may read closer than its floor. Below 2 samples the cubic read reaches the
        // oldest slot in the ring, and 1.1.0 clamped negative draws to 1 sample.
        std::printf("\n== delay floor: lowest tap position over 60 s of chug, per SPREAD ==\n");
        int dummy = 0;
        const auto x = distorted(82.41f, 140.0f, 4.0f, 60.0f, 30.0f, false, &dummy);
        bool ok = true;
        for (float sp : {0.0f, 38.0f, 62.0f, 100.0f})
        {
            wall::Onset det; det.setSampleRate(SR);
            wall::Voice v[4];
            const float sc = scatterMs(sp);
            for (int k = 0; k < 4; ++k)
            {
                v[k].setSampleRate(SR, 0x9e3779b9u * (uint32_t)(k + 1) + 0x85ebca6bu);
                v[k].setCharacter(0.45f, k, 4);
                v[k].setBase(11.0f + 1.5f * (float)k);
                v[k].setDrift(driftCents(30), 3.0f + 2.0f * sc * 0.1f);
            }
            float lo = 1e9f;
            for (float s : x)
            {
                if (det.tick(s, 0.6f)) for (auto& vv : v) vv.strike(sc, 0.35f);
                for (auto& vv : v) { vv.tick(s); lo = std::min(lo, vv.lowest()); }
            }
            std::printf("   spread %5.1f%% -> lowest tap %.1f samples (floor 44.1)\n", sp, lo);
            if (lo < 44.0f) ok = false;
        }
        std::printf("   %s\n", ok ? "ok" : "FAIL");
        if (!ok) failed = true;
    }
    return failed ? 1 : 0;
}
