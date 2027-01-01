// nebulae v1.36  (nebulae_engine.h)
// nebulae v1.32  (nebulae_engine.h)
// Nebulae v2 granular looper -- engine top level.
// NO hardware dependencies. Buffers are injected by the caller so this compiles on
// host and on Daisy (where they live in SDRAM).
#pragma once
#include "nebulae_dsp.h"

namespace neb {

constexpr int   TAIL_SAMPLES  = 12000;   // kmaxdelay, 250 ms @ 48k
constexpr float COPY_SECTION  = 4.0f;    // instr 2 copies in 4-second sections

// ---------------- phase-skewed sine LFO ----------------
// s > 0.5 stretches the rise so the fall squeezes near the end of phase.
// s = 0.5 is a plain sine.
class Lfo {
public:
    void  Init(float sr) { sr_=sr; ph_=0.0; }
    void  SetSkew(float s) { skew_ = s<0.05f?0.05f:(s>0.95f?0.95f:s); }
    // curve < 1 pushes the output toward its extremes, so the LFO leaves centre quickly
    // and lingers near the peaks: a swell rather than a rocking motion. curve = 1 is the
    // plain warped sine. Zero crossings and the +/-1 peaks are preserved either way, so
    // depth still means what it says.
    void  SetCurve(float g) { curve_ = g<0.2f?0.2f:(g>3.0f?3.0f:g); }
    float Tick(float hz, int n);     // advance n samples, return value at the END
    float Value() const { return last_; }
private:
    float sr_=48000.f, skew_=0.65f, curve_=1.0f, last_=0.f; double ph_=0.0;
};

// ---------------- one-pole pot smoother ----------------
// The module uses encoders on Speed and Pitch, which have no jitter; a pot does.
// ~20 Hz removes ADC noise for about 8 ms of lag, imperceptible by hand.
// NO deadband -- that would add stiction the real module does not have.
class PotSmoother {
public:
    void  Init(float sr, int block, float hz = 20.0f);
    float Process(float raw);
    void  Reset(float v) { z_ = v; primed_ = true; }
private:
    float a_ = 0.2f, z_ = 0.0f; bool primed_ = false;
};

// ---------------- DC blocker ----------------
// The Terrarium biases audio to VREF at IC1.1 and drives the Seed input directly, with
// no coupling cap in that path. Passthrough hides it (output cap C3 blocks DC on the way
// out) but the recorder stores it, and a DC term through a 2048-point FFT and through
// grain windows is catastrophic. Must be removed before the buffer.
class DcBlock {
public:
    void Init(float sr, float hz = 12.0f) { R_ = 1.0f - (6.2831853f*hz/sr); x1_=y1_=0.0f; }
    inline float Process(float x) { float y = x - x1_ + R_*y1_; x1_ = x; y1_ = y; return y; }
private:
    float R_ = 0.9985f, x1_ = 0.f, y1_ = 0.f;
};

// ---------------- catch / pickup pot (deviation D8) ----------------
class CatchPot {
public:
    void  Init(float initA, float initB, float initC = 0.5f);
    void  SetPage(int page);                 // 0 = primary, 1 = shift, 2 = shift + FS1 held
    float Update(float raw);
    int   CatchDir() const { return dir_; }  // -1 turn CCW, +1 turn CW, 0 caught
    // Restore pages 1 and 2 to their init values and mark them uncaught. Page 0 is left
    // alone: resetting it would strand all six knobs and the pedal would ignore every
    // control until each was physically swept.
    void  ResetAlt();
    // Let go of the PRIMARY parameter: it takes value v and ignores the knob until the
    // knob is swept back through v. This is how a pot does what the module does with an
    // endless encoder when an overdub ends and Speed and Pitch jump back to normal.
    void  Release(float v) { val_[0] = v; caught_[0] = false; left_caught_[0] = false; }
private:
    static constexpr int NP = 3;
    float val_[NP], init_[NP], last_, park_[NP];
    bool  caught_[NP], have_last_, left_caught_[NP];
    int   page_, dir_;
    // Give-up takeover, pages 1 and 2 only. Catch alone strands a parameter whose stored
    // value sits at an extreme: the knob has to travel all the way there to pick it up,
    // so the control reads as dead. Tracking how far the knob has moved since the page
    // change lets it stop waiting after a modest nudge and take over where it is, ramped
    // so there is no click. Page 0 keeps pure catch, because the panel legend makes knob
    // position meaningful there and a jump would break that.
    float entry_, moved_;          // knob at page entry, and total travel since
    float ramp_;                   // 0..1 crossfade from old value to knob on takeover
    bool  gaveup_;
};

// ---------------- double-buffered recorder ----------------
class Recorder {
public:
    enum Done { NONE = 0, TAKE, LAYER, PRINT };
    void Init(float* bufA, float* bufB, int capacity, float sr);
    void SetSource(bool mix) { src_mix_ = mix; }   // SW2
    // Empty buffer: records from 0, length set by where you stop.
    void StartTake();
    // Layer at normal speed: one pass round [base, base+region), entering at offset, so
    // every sample lands where it was heard. Loop length never changes.
    void StartLayer(int base, int region, int offset);
    // Overdub at any other speed: the pass is written out AS HEARD, straight through from
    // base for `len` samples. A slowed pass is longer than the loop, so the loop grows to
    // hold it, as the module does. It never shrinks.
    void StartPrint(int base, int len);
    void Stop();
    void Clear();
    bool recording()   const { return mode_ != IDLE; }
    bool overdubbing() const { return mode_ == LAY || mode_ == PRT; }
    int  length()      const { return reclength_; }
    LoopView view()    const { return LoopView{B_, reclength_, tail_, open_}; }
    Done TakeDone()          { Done d = done_; done_ = NONE; return d; }
    int  since()       const { return since_; }    // samples between the end and block end
    int  base()        const { return base_; }
    // loop = engine output without the live input; ain = live input at overdub level
    void Process(const float* loop, const float* ain, int n);
    void ServiceCopy();
private:
    enum Mode { IDLE, FRESH, LAY, PRT };
    void FinishOverdub(int since);
    float *A_, *B_; float sr_;
    int   cap_, reclength_, tail_;
    Mode  mode_; Done done_;
    int   base_, region_, off_, off0_, written_, since_;
    int   cbase_, clen_, coff_, cleft_;            // A -> B copy, circular in its region
    bool  capturing_, open_, src_mix_, crossed_;
};

// ---------------- control surface state ----------------
struct Controls {
    float pot[6];    // raw 0..1, POT1..POT6
    bool  shift;     // SW1  SHIFT
    bool  page3;     // SHIFT up + FS1 held : tertiary page
    bool  bpf_lfo;   // page-3 latch: LFO 2 also modulates the bandpass
    bool  mute_bypass; // page-3 SW4 latch: bypass outputs silence, not the input
    bool  src_mix;   // SW2  SRC    : true = MIX (records output mix) / false = IN
    bool  expo;      // SW3  EXPO   : true = expodec window / false = stock RampDown
    bool  freeze;    // SW4  FREEZE : true = playhead held (kspeed = 0)
    bool  record;    // FS2
    bool  bypass;    // FS1
};

// ---------------- engine ----------------
class Engine {
public:
    void Init(float sr, float* bufA, float* bufB, int capacity);
    void Process(const float* in, float* out, int n, Controls& c);
    Recorder& rec() { return rec_; }
    void ClearBuffer() { rec_.Clear(); phase_ = 0.0; }
    void ResetAltParams();          // secondary + tertiary back to power-on defaults
    int  CatchDir(int which) const { return catch_[which].CatchDir(); }
    float speed()   const { return speed_; }
    float pitch()   const { return pitch_; }
    float inGain()  const { return in_gain_; }
    float outGain() const { return out_gain_; }
    float lfo()     const { return lfo_prev_; }
    float depth()   const { return held_depth_; }
private:
    void ReleaseSpeedPitch();
    float sr_; float *A_, *B_; int cap_;
    Mincer      pv_;
    Granular    gr_;
    RmsLimiter  rms_;
    Recorder    rec_;
    Lfo         lfo_, lfo2_;     // lfo_ = read position, lfo2_ = loop size
    FreqShift   fsh_;
    BarberPhaser bph_;
    Bandpass     bpf_;
    PotSmoother sm_[6];
    DcBlock     dc_;
    // [0]=POT1 start/rate  [1]=POT3 size/window  [2]=POT4 density/overlap
    // [3]=POT6 blend/depth [4]=POT2 speed/inlvl  [5]=POT5 pitch/outlvl
    CatchPot    catch_[6];
    float bank_[W_BANK][WIN_LEN+1];
    float wmix_[WIN_LEN+1];
    double phase_;
    float use_start_ = 0.0f, use_size_ = 1.0f, use_speed_ = 0.5f;  // held while recording
    float voc_gp_ = 0.0f, dry_gp_ = 0.0f, grn_gp_ = 0.0f;          // last block's blend
    bool  blend_primed_ = false;
    float mute_g_ = 1.0f;   // exactly 1.0f unless a muted bypass is being held
    float held_start_, held_size_, held_dens_, held_ovl_, held_spray_, held_blend_;
    float held_rate_, held_depth_, held_speed_, held_inlvl_, held_pitch_, held_outlvl_;
    float held_rate2_, held_depth2_;               // page 3: size LFO rate / depth
    float held_bpf_, held_prand_;                  // page 3: bandpass freq, grain pitch rand
    float held_fshift_, held_fsmix_;               // page 3: freq shift amount / mix
    float lfo2_prev_;
    float lfo_prev_;
    float speed_, pitch_, in_gain_, out_gain_;
    bool  last_shift_;
    double *tpos_;
    float *ppos_, *voc_, *grn_, *ing_, *pre_, *rfeed_;
    int    scratch_n_;
};

} // namespace neb
