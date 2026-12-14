// wall.h - the variation engine inside Corpsewall.
//
// SPDX-License-Identifier: MIT
//
// The plugin makes one take sound like four. The thing that separates that from a chorus is
// not the delay line - it is WHEN the voices change.
//
// A chorus moves every voice continuously, on an LFO. Every note therefore gets the same
// treatment, the movement is periodic, and the ear hears modulation. Four real players differ
// per NOTE and then hold roughly still inside it: the second guitarist's pick lands four
// milliseconds late on this chug and two early on the next one, and in between nothing
// oscillates. So everything here hangs off a transient detector: on each pick attack every
// voice draws new numbers and holds them until the next one.
//
// Pitch is the one thing that does move inside a note, because fretting pressure wanders. It
// is modelled as a bounded random walk on the delay, which is also physically right: a pitch
// error IS the derivative of a timing error, so one random walk gives both and they cannot
// disagree with each other.
//
// Realtime rules: no allocation, no locks, no transcendental functions per sample.

#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>

namespace wall
{

static constexpr float kPi = 3.14159265358979f;
static constexpr int kMaxVoices = 4;

// A tail decaying towards zero is a denormal factory, and on ARM a denormal multiply costs
// far more than a normal one (docs/NOTES.md, 2026-12-10).
inline float undenorm(float x) { return (x > -1e-20f && x < 1e-20f) ? 0.0f : x; }

// --------------------------------------------------------------------------------------------
// xorshift, so every voice can have its own stream and a given voice is reproducible.
class Rng
{
public:
    void seed(uint32_t s) { s_ = s ? s : 0x6d2b79f5u; }
    uint32_t next() { s_ ^= s_ << 13; s_ ^= s_ >> 17; s_ ^= s_ << 5; return s_; }
    float uni() { return (float)(next() >> 8) * (1.0f / 16777216.0f); }   // 0..1
    float bi() { return uni() * 2.0f - 1.0f; }                            // -1..1

private:
    uint32_t s_ = 0x6d2b79f5u;
};

// --------------------------------------------------------------------------------------------
class OnePole
{
public:
    void setCutoff(float hz, float sr)
    {
        if (hz < 20.0f) hz = 20.0f;
        const float nyq = 0.49f * sr;
        if (hz > nyq) hz = nyq;
        a_ = 1.0f - std::exp(-2.0f * kPi * hz / sr);
    }
    void clear() { z_ = 0.0f; }
    float lp(float x) { z_ = undenorm(z_ + (x - z_) * a_); return z_; }
    float hp(float x) { return x - lp(x); }

private:
    float a_ = 0.5f, z_ = 0.0f;
};

// --------------------------------------------------------------------------------------------
// Fractional delay, cubic. Cubic rather than linear because the read pointer is always
// creeping: linear interpolation is a lowpass whose corner moves with the fractional part, so
// a drifting voice would also be quietly wobbling in brightness.
template <int CAP>
class Line
{
public:
    void clear() { std::memset(buf_, 0, sizeof buf_); w_ = 0; }

    void write(float v) { buf_[w_] = undenorm(v); w_ = (w_ + 1) & (CAP - 1); }

    float read(float d) const
    {
        // Cubic needs one sample either side of the pair it interpolates. Under 2 samples the
        // "newer" neighbour is the slot about to be overwritten, which holds the OLDEST audio in
        // the ring - 371 ms ago. Never ask for that.
        if (d < 2.0f) d = 2.0f;
        if (d > CAP - 4.0f) d = CAP - 4.0f;
        const int di = (int)d;
        const float f = d - (float)di;
        const int i0 = (w_ - di + 1) & (CAP - 1);
        const int i1 = (w_ - di) & (CAP - 1);
        const int i2 = (w_ - di - 1) & (CAP - 1);
        const int i3 = (w_ - di - 2) & (CAP - 1);
        const float y0 = buf_[i0], y1 = buf_[i1], y2 = buf_[i2], y3 = buf_[i3];
        const float a = 0.5f * (y3 - y0) + 1.5f * (y1 - y2);
        const float b = y0 - 2.5f * y1 + 2.0f * y2 - 0.5f * y3;
        const float c = 0.5f * (y2 - y0);
        return ((a * f + b) * f + c) * f + y1;
    }

private:
    float buf_[CAP] = {};
    int w_ = 0;
};

// --------------------------------------------------------------------------------------------
// Onset detector: the energy of the last 20 ms against the 20 ms before it.
//
// 1.1.0 compared a 1.5 ms envelope with a 150 ms average. That works on a clean pick, and on
// distorted guitar it falls apart: a clipped chord is close to a square wave, every cycle of it
// has two hard edges, and a 1.5 ms envelope sees each edge as a fresh pick. A held E5 through
// a high-gain amp fired the detector 128 times in 4 s - once every 31 ms, which is the hold
// time, so it was firing as fast as it was allowed to. Every firing re-rolled every voice and
// crossfaded it to a new timing, so a sustained chord came out as a stuttering granular smear.
// That is the "buffer not cycling" Eric heard on hardware, and it came and went because it
// needed sustained, saturated material: tight palm mutes never showed it.
//
// The fix is a window at least one cycle of the lowest note long. 20 ms covers a low B
// (16 ms) and drop A (18 ms), so the per-cycle edges average out and a held chord reads as
// steady, while a new pick still doubles the energy of the window it lands in. Squared energy
// rather than a rectified level, so a real attack stands further clear of the ripple.
//
// Measured against held distorted chords in E, D and B (want 1), distorted 16th chugs in E
// and B (38 notes), the clean chug (37) and the accent/ghost riff (10 of 37 at low SENSE):
// every case lands on its expected count at SENSE 0.3, 0.6 and 1.0. A ringing chord
// re-strummed under heavy gain mostly does not re-roll; the level barely moves, so the
// voices hold, which sounds like players holding - the right way for it to fail.
class Onset
{
public:
    void setSampleRate(float sr)
    {
        sr_ = sr;
        hp_.setCutoff(900.0f, sr);
        win_ = (int)(0.020f * sr);
        if (win_ < 16) win_ = 16;
        if (2 * win_ > kRing - 1) win_ = (kRing - 1) / 2;
        inv_ = 1.0f / (float)win_;
        peakFall_ = 1.0f - std::exp(-1.0f / (1.2f * sr));   // peak memory ~1.2 s, about a bar
        clear();
    }
    void clear()
    {
        hp_.clear();
        std::memset(ring_, 0, sizeof ring_);
        w_ = 0; hold_ = 0; resum_ = 0;
        now_ = prev_ = 0.0; peak_ = 0.0f;
    }

    // sensitivity: 1 = anything, 0 = only hard hits. Returns true on the sample an onset starts.
    bool tick(float x, float sensitivity)
    {
        const float h = hp_.hp(x);
        const float e = h * h;
        // Two adjacent windows kept as running sums: a sample enters "now", moves into "prev"
        // win_ samples later, and leaves win_ after that.
        const float mid = ring_[(w_ - win_) & (kRing - 1)];
        const float old = ring_[(w_ - 2 * win_) & (kRing - 1)];
        now_ += (double)e - mid;
        prev_ += (double)mid - old;
        ring_[w_] = e;
        w_ = (w_ + 1) & (kRing - 1);
        // Running sums drift with rounding over hours. Rebuild them exactly once a second.
        if (++resum_ >= (int)sr_) resum();
        if (now_ < 0.0) now_ = 0.0;
        if (prev_ < 0.0) prev_ = 0.0;

        const float en = (float)now_ * inv_, ep = (float)prev_ * inv_;
        // A running peak, fast up and slow down, so "loud for this performance" has a meaning.
        if (en > peak_) peak_ = en;
        else peak_ = undenorm(peak_ + (en - peak_) * peakFall_);

        if (hold_ > 0) { --hold_; return false; }
        // The rise decides whether something started; a floor under the running peak decides
        // whether it was played hard enough to count. At full sensitivity the floor is out of
        // the way and every note re-rolls, which is what a rhythm part wants. Wound down, only
        // accents re-roll and the voices hold through a phrase.
        const float need = 2.5f + (1.0f - sensitivity) * 6.0f;
        const float f = (1.0f - sensitivity) * 0.5f;
        if (en > ep * need && en > 4.0e-8f && en >= peak_ * f * f)
        {
            hold_ = (int)(0.030f * sr_);   // 30 ms: a 16th at 150 bpm is 100 ms apart
            return true;
        }
        return false;
    }

private:
    void resum()
    {
        resum_ = 0;
        double a = 0.0, b = 0.0;
        for (int i = 1; i <= win_; ++i) a += ring_[(w_ - i) & (kRing - 1)];
        for (int i = win_ + 1; i <= 2 * win_; ++i) b += ring_[(w_ - i) & (kRing - 1)];
        now_ = a; prev_ = b;
    }

    static constexpr int kRing = 4096;     // two 20 ms windows at up to 96 kHz
    float ring_[kRing] = {};
    int w_ = 0, win_ = 882, hold_ = 0, resum_ = 0;
    double now_ = 0.0, prev_ = 0.0;
    float sr_ = 44100.0f, inv_ = 1.0f / 882.0f, peak_ = 0.0f, peakFall_ = 0.0f;
    OnePole hp_;
};

// --------------------------------------------------------------------------------------------
// One imagined player.
//
// Holds what is fixed about them (their amp, their side of the room) and what they do
// differently every note (when they land, how hard they pick, where their fretting hand sits).
class Voice
{
public:
    void setSampleRate(float sr, uint32_t seed)
    {
        sr_ = sr;
        rng_.seed(seed);
        line_.clear();
        tone_.clear();
        body_.clear();
        atk_.clear();
        delayA_ = delayB_ = 0.0f;
        xfade_ = 1.0f;
        xfadeInc_ = 1.0f;
        walk_ = walkTo_ = 0.0f;
        walkLeft_ = 0;
        env_ = 1.0f;
        envTo_ = 1.0f;
        envRate_ = 1.0f;
    }

    // Fixed character: stands in for a different amp and mic placement per pass. Set once, not
    // re-rolled, because a player's rig does not change between notes - only their playing does.
    void setCharacter(float spread, int index, int count)
    {
        const float t = count > 1 ? (float)index / (float)(count - 1) : 0.5f;
        // Voices fan out around the source: one darker and thicker, one brighter and thinner.
        const float tilt = (t - 0.5f) * 2.0f * spread;
        tone_.setCutoff(6500.0f * std::pow(2.0f, tilt * 0.9f), sr_);
        body_.setCutoff(90.0f * std::pow(2.0f, -tilt * 0.7f), sr_);
        gain_ = std::pow(10.0f, (-tilt * 1.2f) / 20.0f);
    }

    // Where this player sits before any scatter. The four stay close together: real takes of
    // the same riff land within a few milliseconds of each other, and a voice parked 30 ms out
    // is a slapback rather than a second guitarist. SPREAD is what separates them.
    void setBase(float ms)
    {
        base_ = ms * 0.001f * sr_;
        floor_ = kFloorMs * 0.001f * sr_;
        if (delayA_ <= 0.0f) { delayA_ = delayB_ = base_; }
    }

    // The lowest tap this voice read on its last tick, for the test harness.
    float lowest() const { return lowest_; }

    float cur() const { return xfade_ < 1.0f
        ? delayA_ + (delayB_ - delayA_) * xfade_ : delayA_; }

    // A new note. scatterMs is how far apart the players may land; attackVar how much their
    // picking differs.
    //
    // The new timing is taken by a second read pointer and crossfaded to, NOT by sliding the
    // existing one. Sliding is what a chorus does, and it is wrong here: moving a read pointer
    // 10 ms in the 28 ms it takes to settle is a 40% pitch excursion - a warble on every note.
    // Two taps and a short crossfade move the timing with no pitch consequence at all, and the
    // crossfade is masked because it happens under the pick attack that triggered it.
    void strike(float scatterMs, float attackVar)
    {
        if (xfade_ < 1.0f) delayA_ = cur();     // a note during a crossfade: start from here
        // SPREAD is wider than the base offset (12.6 ms of scatter round an 11 ms base at the
        // default), so a draw can land before time zero. 1.1.0 clamped those to one sample,
        // which parked the voice on top of the dry and let the cubic read reach stale audio.
        // Fold them back off the floor instead, so the spread stays the shape it was drawn as.
        delayB_ = base_ + rng_.bi() * scatterMs * 0.001f * sr_;
        if (delayB_ < floor_) delayB_ = floor_ + (floor_ - delayB_);
        xfade_ = 0.0f;
        xfadeInc_ = 1.0f / (0.009f * sr_);      // 9 ms, inside the attack
        // Per-note pick: a couple of dB either way, and a softer or harder onset.
        envTo_ = 1.0f;
        env_ = 1.0f + rng_.bi() * attackVar * 0.6f;
        const float ms = 4.0f + rng_.uni() * 18.0f * attackVar;
        envRate_ = 1.0f - std::exp(-1.0f / (ms * 0.001f * sr_));
        atk_.setCutoff(2500.0f + rng_.uni() * 9000.0f, sr_);
    }

    // driftCents bounds how fast the walk may move, which IS the pitch error: a delay changing
    // by r samples per sample shifts pitch by a factor of (1 - r).
    void setDrift(float cents, float ms)
    {
        walkRate_ = (std::pow(2.0f, cents / 1200.0f) - 1.0f);
        walkRange_ = ms * 0.001f * sr_;
    }

    // A voice that is switched out (bypass, or TWO voices) still has to hear the input, or
    // its line holds whatever was playing when it stopped and replays that the moment it comes
    // back. Writing is one store; the filters and taps are what cost.
    void feed(float x) { line_.write(x); }

    float tick(float x)
    {
        // Pitch: a bounded random walk whose speed IS the cents limit. This is the only thing
        // that moves a read pointer continuously, which is why it is the only thing that can
        // bend pitch - and bending it a few cents is exactly the point.
        if (--walkLeft_ <= 0)
        {
            walkTo_ = rng_.bi() * walkRange_;
            walkLeft_ = (int)((0.2f + rng_.uni() * 0.4f) * sr_);
        }
        const float step = walkTo_ - walk_;
        const float lim = walkRate_;
        walk_ += std::max(-lim, std::min(lim, step * 0.0005f));

        line_.write(x);
        // The walk can still carry a tap below the floor: hold it there. While held the pitch
        // is exact, which is the harmless direction to be wrong in.
        const float dA = std::max(delayA_ + walk_, floor_);
        const float dB = std::max(delayB_ + walk_, floor_);
        lowest_ = xfade_ < 1.0f ? std::min(dA, dB) : dA;
        float y;
        if (xfade_ < 1.0f)
        {
            // Linear, not equal-power: both taps carry the same source a few milliseconds
            // apart, so they are strongly correlated and a linear fade holds level. An
            // equal-power curve would bulge in the middle instead. It is also two multiplies
            // rather than a sine per sample.
            y = line_.read(dA) * (1.0f - xfade_) + line_.read(dB) * xfade_;
            xfade_ += xfadeInc_;
            if (xfade_ >= 1.0f) { delayA_ = delayB_; xfade_ = 1.0f; }
        }
        else y = line_.read(dA);

        // This note's pick, settling back to neutral.
        env_ += (envTo_ - env_) * envRate_;
        y = atk_.lp(y) * (1.0f - envBlend_) + y * envBlend_;
        y *= env_;

        // This player's rig.
        y = tone_.lp(y);
        y = y - body_.lp(y) * 0.35f;
        return y * gain_;
    }

private:
    float sr_ = 44100.0f;
    Rng rng_;
    Line<16384> line_;          // 16384 at 48 kHz is 341 ms, far more than needed
    OnePole tone_, body_, atk_;
    static constexpr float kFloorMs = 1.0f;   // no voice lands closer than this to the dry
    float floor_ = 44.1f, lowest_ = 0.0f;
    float base_ = 0.0f, delayA_ = 0.0f, delayB_ = 0.0f;
    float xfade_ = 1.0f, xfadeInc_ = 1.0f;
    float walk_ = 0.0f, walkTo_ = 0.0f, walkRate_ = 0.0f, walkRange_ = 0.0f;
    int walkLeft_ = 0;
    float env_ = 1.0f, envTo_ = 1.0f, envRate_ = 1.0f;
    float gain_ = 1.0f;
    static constexpr float envBlend_ = 0.55f;  // how much of the pick filter is heard
};

// A series resistor and a capacitor to ground. Four voices of asymmetric shaping can leave a
// small offset, and there is no reason to send it on.
class DCBlock
{
public:
    void setSampleRate(float sr) { r_ = 1.0f - (2.0f * kPi * 10.0f / sr); clear(); }
    void clear() { x1_ = y1_ = 0.0f; }
    float tick(float x)
    {
        const float y = x - x1_ + r_ * y1_;
        x1_ = x; y1_ = undenorm(y);
        return y1_;
    }
private:
    float r_ = 0.999f, x1_ = 0.0f, y1_ = 0.0f;
};

} // namespace wall
