// nebulae v1.36  (nebulae_dsp.h)
// nebulae v1.32  (nebulae_dsp.h)
// Nebulae v2 granular looper -- portable DSP core.
// NO Daisy/hardware dependencies. Host-compilable for validation against
// the Python reference oracle. See Nebulae_Engine_Port_Notes.md.
#pragma once
#include <cstdint>
#include <cstddef>

namespace neb {

constexpr int   WIN_LEN    = 512;          // giwindowtablesize
constexpr int   FFT_N      = 2048;         // ifftlivesize
constexpr int   DECIM      = 4;            // idecimlive
constexpr int   HOP        = FFT_N / DECIM;// 512
constexpr int   MAX_GRAINS = 10;           // imax_grains
constexpr float GRAIN_AMP  = 0.45f;        // iamp
constexpr float RMS_CEIL   = 0.20f;
constexpr float LN32       = 3.4657359028f;

// ---------- window bank (index order = Window knob sweep, CCW -> CW) ----------
enum WinId { W_GAUSSIAN=0, W_BLKHARRIS, W_EXPODEC, W_BARTLETT, W_RAMPUP, W_SINC, W_RECT,
             W_COUNT, W_RAMPDOWN = W_COUNT, W_BANK };   // slot 2 is expodec OR rampdown
// Builds all 8 tables: the 7 sweep positions plus the stock RampDown alternative
// for slot 2. Switching EXPO at runtime is then a table pick, not a rebuild.
void  BuildWindows(float bank[W_BANK][WIN_LEN+1]);
void  WinMix(const float bank[W_BANK][WIN_LEN+1], float knob, bool use_expodec,
             float out[WIN_LEN+1]);

// ---------- how the engines read the loop ----------
// Stock keeps the recording in a 300 s table with 250 ms of live input captured past the
// stop point, and both engines read straight on into it at the seam. Wrapping to the top
// of the loop instead splices two unrelated waveforms inside one FFT frame, which is a
// level dip and a smear on every pass.
//   open  = a real tail exists: before 0 reads silence and past the end reads the tail,
//           exactly as the stock table does.
//   !open = the loop is circular (an overdub has gone all the way round), so its own top
//           IS the natural continuation and wrapping is correct.
// Past the end of the tail stock reads silence. Long grains would drop out there, so the
// tail fades into the loop instead. Vocoder frames never reach that far.
struct LoopView {
    const float* b; int len, tail; bool open;
    static constexpr int FADE = 1200;
    inline float At(int i) const {
        if ((unsigned)i < (unsigned)len) return b[i];
        if (i < 0) { if (open) return 0.0f; i %= len; return b[i < 0 ? i+len : i]; }
        const int k = i - len;
        if (open && k < tail) {
            const int left = tail - k;
            if (left >= FADE) return b[i];
            const float w = (float)left/(float)FADE;
            return b[i]*w + b[k%len]*(1.0f-w);
        }
        return b[k%len];
    }
};

// ---------- real FFT, Csound packing: [DC, Nyq, re1, im1, ... ] ----------
class RFFT {
public:
    void Init();
    void Forward(float* d);   // in-place, length N -> Csound packing
    void Inverse(float* d);   // in-place, Csound packing -> length N
private:
    float cs_[FFT_N], sn_[FFT_N];
    int   rev_[FFT_N];
    float re_[FFT_N], im_[FFT_N];
    void  Cfft(float* re, float* im, bool inverse);
};

// ---------- phase vocoder (Csound mincer, mono variant) ----------
class Mincer {
public:
    void  Init(float sr);
    // time is double: at 120 s a float only resolves about a third of a sample, enough to
    // land on the wrong side of a hop boundary and read a frame twice.
    void  Process(const double* time_sec, const LoopView& lv,
                  float pitch, float amp, float* out, int n);
private:
    float sr_, win_[FFT_N];
    float fwin_[FFT_N+2], bwin_[FFT_N+2], prev_[FFT_N+2];
    float outframe_[DECIM*FFT_N];
    int   framecnt_[DECIM], cnt_, curframe_;
    RFFT  fft_;
};

// ---------- granular (partikkel subset) ----------
struct Grain {
    double phase, delta, envphase, envinc;
    int    stop; uint32_t order; bool active;
};
class Granular {
public:
    void Init(float sr);
    void Process(const LoopView& lv, const float* samplepos,
                 float grainfreq, float grainsize_ms, float pitch,
                 const float* window, float* out, int n, float spray = 0.0f,
                 float pitchrand = 0.0f);
private:
    float    sr_; double grainphase_; uint32_t order_, rng_;
    inline float Rnd();   // uniform -1..1
    Grain    g_[MAX_GRAINS];
    void KillOldest();
};

// RMS limiter: identity below RMS_CEIL, attenuation above. NOT a leveler.
class RmsLimiter {
public:
    void Init(float sr, float hp = 10.0f);
    void Process(float* sig, int n);
private:
    float b_, gprev_; double acc_;
};

// ---------- Bode-style frequency shifter ----------
// Hilbert transform via two cascaded 4-section allpass chains (Niemitalo coefficients,
// as used by SuperNova and by Mutable's shifter), giving I/Q in quadrature, then
// single-sideband modulation against a quadrature oscillator. One sideband only, which
// is what gives frequency shifting its inharmonic character as opposed to ring mod.
class FreqShift {
public:
    void  Init(float sr);
    void  Process(float* buf, int n, float hz, float mix = 1.0f);
private:
    struct AP2 { float c=0.f, x1=0.f, x2=0.f, y1=0.f, y2=0.f;
                 inline float P(float x){ float y = c*x - x2 + c*y2; x2=x1; x1=x; y2=y1; y1=y; return y; } };
    AP2   i_[4], q_[4];
    float z1_=0.f;
    float sr_=48000.f, ph_=0.f, wet_=0.f, hz_=0.f;
};

// ---------- barber-pole phaser ----------
// Shepard illusion applied to notches. NCH parallel allpass chains sweep the same
// exponential range with their LFO phases staggered, and each chain is amplitude-windowed
// by a raised cosine so it is silent at both ends of its travel. As one chain fades out at
// the top another is fading in at the bottom, so the notches appear to climb forever with
// no audible reversal. This is the structure that gives true notches; a frequency shifter
// in a feedback loop produces a barber-pole FLANGE instead.
class BarberPhaser {
public:
    void Init(float sr);
    // rate_hz: sweep speed. feedback: 0..0.95, resonance. mix: 0..1 dry to wet.
    void Process(float* buf, int n, float rate_hz, float feedback, float mix);
private:
    // 3 chains at window power 2 is the sweet spot: the staggered squared cosines still
    // sum to an exact constant (zero handover ripple) while fewer simultaneous chains stop
    // them filling in each others notches. 10 stages deepens them further.
    // Measured at one sweep position: 4 chains / 6 stages / pow 1 gave 14.8 dB notches,
    // 3 chains / 10 stages / pow 2 gives 17.7 to 27 dB across the sweep.
    static constexpr int NCH = 3;      // parallel chains
    static constexpr int NAP = 10;     // allpass stages per chain
    struct AP1 { float a=0.f, z=0.f;
                 inline float P(float x){ float y = a*x + z; z = x - a*y; return y; } };
    AP1   ap_[NCH][NAP];
    float fb_[NCH];
    float sr_=48000.f, ph_=0.f, mix_=0.f;
};

// ---------- sweepable bandpass (TPT state variable, 12 dB/oct) ----------
// Sits last in the chain, before output gain. Topology-preserving transform SVF: stable
// at any cutoff, no coefficient blowup near Nyquist, and the bandpass tap is naturally
// 2-pole. Low Q by design, so it colours rather than whistles.
class Bandpass {
public:
    void Init(float sr) { sr_ = sr; ic1_ = ic2_ = 0.0f; f_ = 900.0f; mix_ = 0.0f; }
    void Process(float* buf, int n, float hz, float mix);
private:
    float sr_ = 48000.f, ic1_ = 0.f, ic2_ = 0.f, f_ = 900.f, mix_ = 0.f;
};

// ---------- control laws ----------
float KnobSpeed(float pot);     // D5 remap: detent -> +1x
float KnobPitch(float pot);     // D6 remap: detent -> unity
float LawSpeed(float g, bool freeze);
float LawPitch(float g);
float LawDensity(float g);
float LawGrainSizeMs(float overlap, float grainfreq);
void  LawLoop(float g_start, float g_size, double buflen_sec, double* start, double* size);
void  LawBlendLive(float g, float* voc, float* dry, float* grain);

} // namespace neb
