// Corpsewall - Corpsesoniq
//
// SPDX-License-Identifier: MIT
//
// One take, four players.
//
//            .-> voice 1 (early, dark)   -> pan L
//   in ------+-> voice 2 (late, bright)  -> pan R    -> mix with dry -> out
//            +-> voice 3 (...)           -> pan L'
//            '-> voice 4 (...)           -> pan R'
//
// A wall of guitars is four passes of the same riff, hard-panned, that disagree slightly about
// when each note starts and exactly what pitch it is. On a DAW you get that by asking the
// player to do it again. On an MPC the riff was sampled or recorded once, so copying it to two
// tracks and panning them sums straight back to the centre and buys you nothing.
//
// The engine is in wall.h; the short version is that every voice re-rolls its timing and its
// picking on each detected pick attack and holds still in between, which is what separates
// this from a chorus. See wall.h for why that matters.

#include "mpc_plugin.h"
#include "wall.h"

#include <algorithm>
#include <cstdio>
#include <string>

class Corpsewall : public mpc::Plugin
{
public:
    // Parameter order is permanent once anyone has a project saved: new ones go on the end.
    enum { kOutput = 0, kMix, kSpread, kDrift, kAttack, kTone, kWidth,
           kVoices, kSense, kMono, kPedal, kLamp, kNumParams };

    static mpc::PluginInfo makeInfo()
    {
        mpc::PluginInfo i;
        i.name = "Corpsewall";
        i.vendor = "Corpsesoniq";
        i.uniqueId = MPC_FOURCC('C', 'w', 'a', 'l');
        i.version = 1200;
        i.isInstrument = false;
        i.numInputs = 2;
        i.numOutputs = 2;
        i.tailSamples = 4096;   // the longest a voice can lag the dry
        return i;
    }

    Corpsewall() : mpc::Plugin(makeInfo())
    {
        using namespace mpc;
        // Parameter 0 is nudged by the host on every load, so it is the one that only changes
        // level.
        addParam(floatParam("out", "Output", 0.0f, 100.0f, 70.0f, "%", 0));
        addParam(floatParam("mix", "Mix", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(floatParam("spread", "Spread", 0.0f, 100.0f, 38.0f, "%", 0));
        addParam(floatParam("drift", "Drift", 0.0f, 100.0f, 30.0f, "%", 0));
        addParam(floatParam("attack", "Attack", 0.0f, 100.0f, 35.0f, "%", 0));
        addParam(floatParam("tone", "Tone", 0.0f, 100.0f, 45.0f, "%", 0));
        addParam(floatParam("width", "Width", 0.0f, 100.0f, 100.0f, "%", 0));
        addParam(choiceParam("voices", "Voices", {"TWO", "FOUR"}, 1));
        addParam(floatParam("sense", "Sense", 0.0f, 100.0f, 60.0f, "%", 0));
        // A momentary mono sum. Four decorrelated copies hard-panned comb-filter when summed,
        // which is how a wall of guitars collapses on a phone. You want to hear that while
        // setting SPREAD, not afterwards.
        addParam(choiceParam("mono", "Mono", {"STEREO", "MONO"}, 0));
        addParam(choiceParam("pedal", "Pedal", {"BYPASS", "ON"}, 1));
        // Driven by the plugin: flashes on each detected pick. SENSE is otherwise set blind -
        // with this you can watch the detector and turn the knob until it stops firing on the
        // ghost notes, which is the only way to judge it without hearing the result first.
        addParam(intParam("lamp", "Lamp", 0, 32, 0, ""));

        if (numParams() != kNumParams) mpc::log("Corpsewall: parameter count mismatch");
        addPrograms();
    }

    void prepare(double sampleRate, int /*maxBlock*/) override
    {
        sr_ = (float)sampleRate;
        for (int v = 0; v < wall::kMaxVoices; ++v)
        {
            // Fixed seeds: the same settings give the same wall every time the project opens.
            voice_[v].setSampleRate(sr_, 0x9e3779b9u * (uint32_t)(v + 1) + 0x85ebca6bu);
        }
        onset_.setSampleRate(sr_);
        dcL_.setSampleRate(sr_);
        dcR_.setSampleRate(sr_);
        outSm_ = mixSm_ = 0.0f;
        onSm_ = get(kPedal) >= 0.5f ? 1.0f : 0.0f;
        lamp_ = 0.0f;
        lastLamp_ = -1;
        lastVoices_ = -1;
        lastTone_ = -1.0f;
    }

    // Called after a state load. The lamp is driven by the plugin, so its internal level is
    // not in the saved chunk - and without this the first block after a load overwrites the
    // restored parameter from whatever was left in memory, which is a state round-trip
    // failure and, on the device, a lamp that lies for a moment about what it is showing.
    void reset() override
    {
        lamp_ = get(kLamp) * (1.0f / 32.0f);
        lastLamp_ = (int)(get(kLamp) + 0.5f);
        // And leave the restored value alone for 100 ms. The host reads parameters back
        // straight after a load; a pick landing in the first few blocks would otherwise
        // overwrite the value it is about to read. 1.2.0's detector fires on a rise within a
        // window rather than against a 150 ms average, so it reacts sooner after a load than
        // 1.1.0's did, and the simulator's round-trip caught it doing so.
        lampQuiet_ = (int)(0.1f * sr_);
    }

    bool formatValue(int index, float plainValue, std::string& out) override
    {
        // Spread and drift are the two a player would want in real units.
        if (index == kSpread)
        {
            char b[32];
            std::snprintf(b, sizeof b, "%.1f ms", (double)scatterMs(plainValue));
            out = b;
            return true;
        }
        if (index == kDrift)
        {
            char b[32];
            std::snprintf(b, sizeof b, "%.1f cents", (double)driftCents(plainValue));
            out = b;
            return true;
        }
        return false;
    }

    void process(mpc::ProcessContext& ctx) override
    {
        const int n = ctx.numFrames;
        if (n <= 0 || ctx.numOutputs < 1) return;

        float* outL = ctx.outputs[0];
        float* outR = ctx.numOutputs > 1 ? ctx.outputs[1] : ctx.outputs[0];
        const float* inL = (ctx.numInputs > 0 && ctx.inputs) ? ctx.inputs[0] : nullptr;
        const float* inR = (ctx.numInputs > 1 && ctx.inputs) ? ctx.inputs[1] : inL;

        const int nv = get(kVoices) >= 0.5f ? 4 : 2;
        const float tone = get(kTone) * 0.01f;
        if (nv != lastVoices_ || tone != lastTone_)
        {
            for (int v = 0; v < nv; ++v) voice_[v].setCharacter(tone, v, nv);
            lastVoices_ = nv;
            lastTone_ = tone;
        }

        const float scatter = scatterMs(get(kSpread));
        const float cents = driftCents(get(kDrift));
        const float atkVar = get(kAttack) * 0.01f;
        const float sense = get(kSense) * 0.01f;
        const float width = get(kWidth) * 0.01f;
        const bool mono = get(kMono) >= 0.5f;
        const bool on = get(kPedal) >= 0.5f;

        float panL[wall::kMaxVoices], panR[wall::kMaxVoices];
        for (int v = 0; v < nv; ++v)
        {
            // Base offsets fan out: real second and third takes do not sit on top of the first.
            voice_[v].setBase(11.0f + 1.5f * (float)v);
            voice_[v].setDrift(cents, 3.0f + 2.0f * scatter * 0.1f);

            // Pan is worked out once per block. Width is a knob, not an audio signal, and a
            // sine per voice per sample is exactly the cost this device cannot carry.
            // -1, +1, -0.62, +0.62, narrowed by WIDTH; equal-power, so the wall does not get
            // louder as it closes up.
            const float pos = ((v & 1) ? 1.0f : -1.0f) * (v < 2 ? 1.0f : 0.62f) * width;
            const float a = (pos + 1.0f) * 0.25f * kPiF;
            panL[v] = std::cos(a);
            panR[v] = std::sin(a);
        }

        const float outTgt = gainFrom(get(kOutput));
        const float mixTgt = get(kMix) * 0.01f;
        const float sm = 1.0f - std::exp(-1.0f / (0.004f * sr_));
        const float onTgt = on ? 1.0f : 0.0f;
        lampFall_ = 1.0f - std::exp(-1.0f / (0.15f * sr_));

        for (int i = 0; i < n; ++i)
        {
            const float dryL = inL ? inL[i] : 0.0f;
            const float dryR = inR ? inR[i] : dryL;
            const float mid = 0.5f * (dryL + dryR);

            outSm_ += (outTgt - outSm_) * sm;
            mixSm_ += (mixTgt - mixSm_) * sm;

            // One detector on the source, so every voice re-rolls on the same note. They
            // disagree about how to play it, not about when it happened.
            if (onset_.tick(mid, sense))
            {
                for (int v = 0; v < nv; ++v) voice_[v].strike(scatter, atkVar);
                lamp_ = 1.0f;
            }
            lamp_ -= lamp_ * lampFall_;   // ~150 ms, long enough to see at a 16th-note rate

            // The pedal fades over ~10 ms rather than switching. A hard switch between the dry
            // and a wall that lags it by 11-30 ms is a click at best.
            onSm_ += (onTgt - onSm_) * sm;
            if (onSm_ < 1.0e-4f && !on)
            {
                // Fully bypassed: the voices only listen, so their lines are current when the
                // pedal comes back. In 1.1.0 they stopped writing here, and switching back on
                // replayed a slice of whatever was playing when it was switched off.
                onSm_ = 0.0f;
                for (int v = 0; v < wall::kMaxVoices; ++v) voice_[v].feed(mid);
                dcL_.tick(dryL);
                dcR_.tick(dryR);
                outL[i] = dryL;
                if (outR != outL) outR[i] = dryR;
                continue;
            }

            float wetL = 0.0f, wetR = 0.0f;
            for (int v = 0; v < nv; ++v)
            {
                const float y = voice_[v].tick(mid);
                wetL += y * panL[v];
                wetR += y * panR[v];
            }
            // Voices switched out by TWO keep listening, for the same reason as bypass.
            for (int v = nv; v < wall::kMaxVoices; ++v) voice_[v].feed(mid);
            const float norm = (nv == 4) ? 0.62f : 0.82f;
            wetL *= norm;
            wetR *= norm;

            float l = dryL + (wetL - dryL) * mixSm_;
            float r = dryR + (wetR - dryR) * mixSm_;
            if (mono) { const float m = 0.5f * (l + r); l = m; r = m; }

            l = dcL_.tick(l) * outSm_;
            r = dcR_.tick(r) * outSm_;
            outL[i] = dryL + (l - dryL) * onSm_;
            if (outR != outL) outR[i] = dryR + (r - dryR) * onSm_;
        }

        // Writing the parameter is not enough to move anything: the MPC draws the lamp from
        // its own copy, so the host has to be told it changed. Dark when bypassed, which makes
        // it the on light too.
        const int lamp = on ? (int)(lamp_ * 32.0f + 0.5f) : 0;
        if (lampQuiet_ > 0) lampQuiet_ -= n;
        else if (lamp != lastLamp_)
        {
            lastLamp_ = lamp;
            set(kLamp, (float)lamp);
            notifyHostParameterChanged(kLamp);
        }
    }

private:
    static constexpr float kPiF = 3.14159265358979f;

    // 0..100 to how far apart the players land. Below about 8 ms it reads as one thick guitar;
    // past 30 it stops being a double and starts being a slapback.
    static float scatterMs(float pct) { return 2.0f + pct * 0.28f; }

    // 0..100 to cents of fretting-hand wander. Past ~12 it stops sounding like players and
    // starts sounding like a tape machine in trouble, which is occasionally what you want.
    static float driftCents(float pct) { return pct * 0.18f; }

    // Unity at the default position, about +6 dB above it.
    static float gainFrom(float pct) { const float g = pct * (1.0f / 70.0f); return g * g; }

    void addPrograms()
    {
        auto p = [&](const char* name, float out, float mix, float spread, float drift,
                     float attack, float tone, float width, float voices, float sense)
        {
            addProgram(name, { out, mix, spread, drift, attack, tone, width, voices, sense,
                               0.0f, 1.0f, 0.0f });
        };
        //                        out  mix  spr  drf  atk  ton  wid  vce  sns
        p("Rhythm Wall",           70, 100,  38,  30,  35,  45, 100,   1,  60);
        p("Tight Chug",            70, 100,  22,  18,  28,  32, 100,   1,  72);
        p("Two Takes",             70, 100,  34,  26,  38,  40, 100,   0,  60);
        p("Wide Open",             70, 100,  62,  42,  45,  60, 100,   1,  55);
        p("Behind The Beat",       70, 100,  80,  34,  52,  48, 100,   1,  48);
        p("Doubled Lead",          70,  70,  26,  36,  30,  28,  70,   0,  65);
        p("Clean Shimmer",         70,  85,  30,  52,  22,  55,  90,   1,  52);
        p("Thickener",             68,  48,  16,  22,  20,  24,  55,   0,  68);
        p("Chorus Of The Damned",  70, 100,  92,  78,  60,  72, 100,   1,  44);
        p("Vocal Stack",           70,  80,  52,  48,  44,  38,  85,   1,  50);
        p("Bass Double",           70,  60,  12,  10,  18,  18,  45,   0,  70);
        p("Mono Check",            70, 100,  38,  30,  35,  45, 100,   1,  60);
    }

    float sr_ = 44100.0f;
    wall::Voice voice_[wall::kMaxVoices];
    wall::Onset onset_;
    wall::DCBlock dcL_, dcR_;
    float outSm_ = 0.0f, mixSm_ = 0.0f, onSm_ = 1.0f, lamp_ = 0.0f, lampFall_ = 0.0f;
    int lastLamp_ = -1, lastVoices_ = -1, lampQuiet_ = 0;
    float lastTone_ = -1.0f;
};

MPC_PLUGIN_ENTRY(Corpsewall)
