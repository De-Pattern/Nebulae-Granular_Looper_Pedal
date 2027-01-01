// nebulae v1.36  (nebulae_engine.cpp)
// nebulae v1.32  (nebulae_engine.cpp)
#include "nebulae_engine.h"
#include <cmath>
#include <cstring>
#include <cstdlib>
#include <algorithm>

namespace neb {

// ============================ PotSmoother ============================
void PotSmoother::Init(float sr, int block, float hz) {
    float fs = sr/(float)block;                       // control rate
    a_ = 1.0f - expf(-2.0f*(float)M_PI*hz/fs);
    if (a_ > 1.0f) a_ = 1.0f;
    z_ = 0.0f; primed_ = false;
}
float PotSmoother::Process(float raw) {
    if (!primed_) { z_ = raw; primed_ = true; return z_; }  // snap on first read
    z_ += a_*(raw - z_);
    return z_;
}

// ============================ Lfo ============================
float Lfo::Tick(float hz, int n) {
    ph_ += (double)hz*n/sr_;
    while (ph_ >= 1.0) ph_ -= 1.0;
    float p = (float)ph_, s = skew_;
    float w = (p < s) ? (p/(2.0f*s)) : (0.5f + (p-s)/(2.0f*(1.0f-s)));
    float v = sinf(2.0f*(float)M_PI*w);
    if (curve_ != 1.0f) v = (v < 0.0f ? -1.0f : 1.0f)*powf(fabsf(v), curve_);
    last_ = v;
    return last_;
}

// ============================ CatchPot ============================
void CatchPot::Init(float a, float b, float c) {
    val_[0]=a; val_[1]=b; val_[2]=c;
    init_[0]=a; init_[1]=b; init_[2]=c;
    for (int i=0;i<NP;++i){ caught_[i]=true; park_[i]=-1.0f; left_caught_[i]=false; }
    left_caught_[0]=true;                    // only the primary page starts live
    have_last_=false; last_=0.0f; page_=0; dir_=0;
    entry_=0.0f; moved_=0.0f; ramp_=1.0f; gaveup_=false;
}
void CatchPot::SetPage(int p) {
    if (p == page_) return;
    park_[page_]        = have_last_ ? last_ : -1.0f;  // where the knob sat when we left
    left_caught_[page_] = caught_[page_];              // ...and whether it was live
    page_ = p;
    // Resume without a re-catch ONLY if this page's parameter was already live when we
    // left it AND the knob has not moved since. Without the left_caught_ test, the second
    // and every later visit to the shift page would adopt the knob position outright --
    // the exact jump catch exists to prevent. Page 0 starts live, so flipping SHIFT and
    // back with untouched knobs still resumes the primaries instantly.
    bool unmoved = left_caught_[p] && (park_[p] >= 0.0f) && have_last_
                   && (fabsf(last_ - park_[p]) <= 0.01f);
    caught_[p] = unmoved;
    if (caught_[p]) val_[p] = last_;
    entry_ = last_; moved_ = 0.0f; gaveup_ = false;
    ramp_  = caught_[p] ? 1.0f : 0.0f;
    // Do NOT set have_last_ here. On the very first SetPage (booting with SHIFT already
    // up) no Update has run, so last_ is still 0.0 from Init -- and for any secondary
    // whose stored value is also 0.0, Update's crossing test (last_-val_)*d <= 0 fires
    // trivially and the parameter adopts the knob outright. Input Level could snap to 4x
    // at power-on. have_last_ must only become true after a real Update.
}
void CatchPot::ResetAlt() {
    for (int p = 1; p < NP; ++p) {
        val_[p]  = init_[p];
        caught_[p] = false;          // must be swept through again to pick up
        park_[p] = -1.0f;
        left_caught_[p] = false;
    }
}
float CatchPot::Update(float raw) {
    const int p = page_;
    // GIVE-UP THRESHOLD: 15% of knob travel. Beyond that the knob has clearly been grabbed
    // on purpose, so waiting for a crossing that may be 70% away serves no one.
    const float GIVEUP = 0.15f;
    const float RAMP   = 0.02f;          // ~25 ms at 94 blocks/s: a fast fade, not a click
    if (!caught_[p] && p > 0) {
        moved_ += fabsf(raw - (have_last_ ? last_ : raw));
        if (!gaveup_ && moved_ > GIVEUP) { gaveup_ = true; ramp_ = 0.0f; }
    }
    if (!caught_[p]) {
        // Tolerance is 2% of travel, not 0.2%. The pot smoother lags during a sweep, so a
        // stored value sitting at an extreme (Window and LFO depth both default to 0.0) is
        // approached from above and never actually reached -- and the crossing test below
        // cannot fire either, because you cannot cross 0.0 from above.
        float d = raw - val_[p];
        if (fabsf(d) < 0.02f) caught_[p] = true;
        else if (have_last_ && ((last_-val_[p]) * d) <= 0.0f) caught_[p] = true;
        if (caught_[p]) ramp_ = 1.0f;       // ordinary crossing: no ramp needed
        dir_ = (caught_[p] || gaveup_) ? 0 : (d > 0.0f ? -1 : +1);
    } else dir_ = 0;
    if (caught_[p]) { val_[p] = raw; ramp_ = 1.0f; }
    else if (gaveup_) {
        // Took over without a crossing. Ramp the stored value to the knob so the handover
        // is a fast fade rather than a step, then behave exactly like a caught pot.
        ramp_ += RAMP;
        if (ramp_ >= 1.0f) { ramp_ = 1.0f; caught_[p] = true; }
        val_[p] = val_[p] + (raw - val_[p])*ramp_;
    }
    last_ = raw; have_last_ = true;
    return val_[p];
}

// ============================ Recorder ============================
void Recorder::Init(float* a, float* b, int cap, float sr) {
    A_=a; B_=b; cap_=cap; sr_=sr; src_mix_=true;
    Clear();
    memset(A_,0,sizeof(float)*cap); memset(B_,0,sizeof(float)*cap);
}
void Recorder::Clear() {
    // O(1). Do NOT memset here -- this runs in the audio callback, and zeroing 46 MB of
    // SDRAM would blow the deadline by three orders of magnitude. reclength_ == 0 means
    // "empty"; nothing reads past it, so stale data is unreachable.
    reclength_=0; tail_=0; mode_=IDLE; done_=NONE;
    base_=region_=off_=off0_=written_=since_=0;
    cbase_=clen_=coff_=cleft_=0;
    capturing_=false; open_=false; crossed_=false;
}
void Recorder::StartTake() {
    Clear(); mode_ = FRESH;
}
void Recorder::StartLayer(int base, int region, int offset) {
    if (base < 0) base = 0;
    if (base > reclength_-1) base = reclength_-1;
    if (region > reclength_-base) region = reclength_-base;
    if (region < 1) region = 1;
    base_=base; region_=region; written_=0; crossed_=false; capturing_=false;
    off_ = offset % region; if (off_ < 0) off_ += region;
    off0_ = off_; mode_ = LAY;
}
void Recorder::StartPrint(int base, int len) {
    if (base < 0) base = 0;
    if (base > reclength_-1) base = reclength_-1;
    if (len > cap_-base) len = cap_-base;
    if (len < 1) len = 1;
    base_=base; region_=len; written_=0; off_=off0_=0; crossed_=false; capturing_=false;
    mode_ = PRT;
}
void Recorder::FinishOverdub(int since) {
    since_ = since;
    if (mode_ == LAY) {
        // Once the pass has been round the seam, the end of the loop runs into its own top.
        if (crossed_ && base_+region_ >= reclength_) open_ = false;
        cbase_=base_; clen_=region_; coff_=off0_; cleft_=written_;
        done_ = LAYER;
    } else {
        // Anything past the old tail was written to both buffers as it was recorded, since
        // nothing was reading there. Only the part under the old loop needs copying.
        const int shared = std::min(written_, std::max(0, reclength_+TAIL_SAMPLES-base_));
        if (base_+written_ > reclength_) { reclength_ = base_+written_; open_=false; tail_=0; }
        cbase_=base_; clen_=std::max(shared,1); coff_=0; cleft_=shared;
        done_ = PRINT;
    }
    mode_ = IDLE;
}
void Recorder::Stop() {
    if (mode_ == FRESH) {
        reclength_=off_; tail_=0; open_=true; capturing_=true;
        since_=0; done_=TAKE; mode_=IDLE;
    } else if (mode_ != IDLE) FinishOverdub(0);
}
void Recorder::Process(const float* loop, const float* ain, int n) {
    for (int i = 0; i < n; ++i) {
        // SW2 SRC. MIX = what the engines are playing plus what you play: sound-on-sound.
        // IN = clean input only. The loop signal arrives WITHOUT the live input in it, so
        // the input is recorded once, at one level, wherever Blend is set.
        const float x = src_mix_ ? loop[i] + ain[i] : ain[i];
        if (mode_ == FRESH) {
            // First take goes to both buffers. Nothing is playing yet, so there is no
            // playback to protect, and the loop is ready the instant you stop.
            if (off_ < cap_-1) { A_[off_]=x; B_[off_]=x; ++off_; }
            else { Stop(); since_ = n-1-i; capturing_=false; }
        } else if (mode_ == LAY) {
            A_[base_+off_] = x; ++written_;
            if (++off_ >= region_) { off_ = 0; crossed_ = true; }
            if (written_ >= region_) FinishOverdub(n-1-i);
        } else if (mode_ == PRT) {
            const int w = base_+off_;
            A_[w] = x; if (w >= reclength_+TAIL_SAMPLES) B_[w] = x;
            ++off_;
            if (++written_ >= region_) FinishOverdub(n-1-i);
        } else if (capturing_) {
            // 250 ms of live input past the loop end, into BOTH buffers. The engines read
            // on into this at the seam.
            const int w = reclength_ + tail_;
            if (tail_ < TAIL_SAMPLES && w < cap_) { A_[w]=ain[i]; B_[w]=ain[i]; ++tail_; }
            else capturing_ = false;
        }
    }
}
void Recorder::ServiceCopy() {
    if (cleft_ <= 0) return;
    // Bounded chunk per block so the copy can never cost a deadline. It begins where the
    // overdub began, which is where the playhead is now, and runs 8x faster than the
    // playhead, so the new layer is always in place before it is reached.
    int todo = std::min(4096, cleft_);                 // 16 kB per audio block
    while (todo > 0) {
        const int run = std::min(todo, clen_-coff_);
        memcpy(B_+cbase_+coff_, A_+cbase_+coff_, sizeof(float)*run);
        coff_ += run; if (coff_ >= clen_) coff_ = 0;
        cleft_ -= run; todo -= run;
    }
}

// ============================ Engine ============================
void Engine::Init(float sr, float* a, float* b, int cap) {
    sr_=sr; A_=a; B_=b; cap_=cap;
    pv_.Init(sr); gr_.Init(sr); rms_.Init(sr);
    rec_.Init(a,b,cap,sr);
    BuildWindows(bank_);
    WinMix(bank_, 0.0f, true, wmix_);
    lfo_.Init(sr);  lfo_.SetSkew(0.65f);
    // SIZE LFO shape: skew 0.35 mirrors LFO 1, so the rise is quick and the fall is long.
    // Curve 0.6 pushes the output toward its extremes, so instead of rocking evenly it
    // snaps away from centre, then blossoms and lingers before easing back. Bipolar, so
    // loop length swings both above and below wherever Size is set.
    lfo2_.Init(sr); lfo2_.SetSkew(0.35f); lfo2_.SetCurve(0.6f);
    fsh_.Init(sr);
    bph_.Init(sr);
    bpf_.Init(sr);
    dc_.Init(sr, 12.0f);
    for (int i = 0; i < 6; ++i) sm_[i].Init(sr, 512, 20.0f);

    //                 primary  shift   page3
    catch_[0].Init(0.0f,  0.0f,  0.5f);   // POT1: Start   / LFO Rate     / BANDPASS (0.5 = off)
    catch_[1].Init(1.0f,  0.0f,  0.0f);   // POT3: Size    / Grain Spray  / SIZE LFO DEPTH
    catch_[2].Init(0.55f, 0.5f,  1.0f);   // POT4: Density / Overlap      / SHIFT MIX (1.0 = full wet)
    catch_[3].Init(1.0f,  0.0f,  0.0f);   // POT6: Blend   / LFO Depth    / GRAIN PITCH RAND (0 = off)
    catch_[4].Init(0.5f,  0.5f,  0.0f);   // POT2: Speed   / Dub Level    / SIZE LFO RATE
                                          //       (dub 0.5 = unity on the 0.25x..4x curve)
    catch_[5].Init(0.5f,  0.0f,  0.5f);   // POT5: Pitch   / Output Level / FREQ SHIFT (0.5 = off)

    phase_=0.0; speed_=1.0f; pitch_=1.0f; last_shift_=false;
    held_start_=0.0f; held_size_=1.0f; held_dens_=0.55f; held_ovl_=0.5f;
    held_spray_=0.0f; held_blend_=1.0f;
    held_rate_=0.0f;  held_depth_=0.0f; held_speed_=0.5f; held_inlvl_=0.0f;
    held_pitch_=0.5f; held_outlvl_=0.0f;
    held_inlvl_=0.5f;   // unity overdub level
    held_rate2_=0.0f; held_depth2_=0.0f; lfo2_prev_=0.0f;
    held_bpf_=0.5f; held_prand_=0.0f; held_fshift_=0.5f; held_fsmix_=1.0f;
    lfo_prev_=0.0f; in_gain_=1.0f; out_gain_=1.0f;

    scratch_n_ = 512;
    tpos_=(double*)calloc(scratch_n_,sizeof(double));
    ppos_=(float*)calloc(scratch_n_,sizeof(float));
    voc_ =(float*)calloc(scratch_n_,sizeof(float));
    grn_ =(float*)calloc(scratch_n_,sizeof(float));
    ing_ =(float*)calloc(scratch_n_,sizeof(float));
    pre_ =(float*)calloc(scratch_n_,sizeof(float));
    rfeed_=(float*)calloc(scratch_n_,sizeof(float));
}

// The module snaps Speed and Pitch back to normal when an overdub ends, because both are now
// baked into the recording and applying them again would double them. Its knobs are endless
// encoders; ours have a position, so the knob lets go and is picked up again by turning it
// back through the centre detent. A knob already at centre never lets go.
void Engine::ReleaseSpeedPitch() {
    if (LawSpeed(KnobSpeed(held_speed_), false) != 1.0f) { catch_[4].Release(0.5f); held_speed_ = 0.5f; }
    if (LawPitch(KnobPitch(held_pitch_)) != 1.0f)        { catch_[5].Release(0.5f); held_pitch_ = 0.5f; }
}

void Engine::ResetAltParams() {
    for (int i = 0; i < 6; ++i) catch_[i].ResetAlt();
    // The held_ values mirror the catch outputs and are only refreshed on the page that
    // owns them, so a reset has to clear them directly or the old values persist until
    // you next visit that page.
    held_rate_ = 0.0f; held_inlvl_ = 0.5f; held_spray_ = 0.0f;
    held_ovl_  = 0.5f; held_outlvl_ = 0.0f; held_depth_ = 0.0f;
    held_rate2_ = 0.0f; held_depth2_ = 0.0f;
    held_bpf_   = 0.5f; held_prand_ = 0.0f; held_fshift_ = 0.5f; held_fsmix_ = 1.0f;
}

void Engine::Process(const float* in, float* out, int n, Controls& c) {
    if (n > scratch_n_) n = scratch_n_;
    rec_.SetSource(c.src_mix);
    for (int i = 0; i < 6; ++i) c.pot[i] = sm_[i].Process(c.pot[i]);

    const int page = c.page3 ? 2 : (c.shift ? 1 : 0);
    for (int i = 0; i < 6; ++i) catch_[i].SetPage(page);
    float p1 = catch_[0].Update(c.pot[0]);   // POT1: Start   / LFO Rate
    float p3 = catch_[1].Update(c.pot[2]);   // POT3: Size    / Window
    float p4 = catch_[2].Update(c.pot[3]);   // POT4: Density / Overlap
    float p6 = catch_[3].Update(c.pot[5]);   // POT6: Blend   / LFO Depth
    float p2 = catch_[4].Update(c.pot[1]);   // POT2: Speed   / Input Level
    float p5 = catch_[5].Update(c.pot[4]);   // POT5: Pitch   / Output Level

    // Panel: POT1 START | POT2 SPEED | POT3 SIZE(window)
    //        POT4 DENSITY(overlap) | POT5 PITCH | POT6 BLEND
    if (page == 0) { held_start_ = p1; held_speed_ = p2; held_size_ = p3;
                     held_dens_  = p4; held_pitch_ = p5; held_blend_ = p6; }
    else if (page == 1) { held_rate_  = p1; held_inlvl_ = p2; held_spray_ = p3;
                          held_ovl_   = p4; held_outlvl_= p5; held_depth_ = p6; }
    else                { /* page 3: SHIFT up + FS1 held. No panel labels. */
                          held_rate2_ = p2; held_depth2_ = p3;
                          held_bpf_   = p1; held_fsmix_ = p4; held_fshift_ = p5;
                          held_prand_ = p6; }

    // OVERDUB LEVEL (SHIFT+POT2). Scales ONLY the input as it is written to the buffer,
    // not what you monitor -- so you can balance a new layer against the existing loop
    // without changing what you hear. Centre = unity, CCW attenuates to 0.1x, CW boosts
    // to 4x. In MIX mode the existing loop arrives via `arec` and the new material via
    // `ing_`, so this is precisely the layer balance.
    in_gain_  = expf((held_inlvl_-0.5f)*2.0f*logf(4.0f)); // 0.25x .. 1x .. 4x, unity at CENTRE
    // OUTPUT LEVEL (SHIFT+POT5). Makeup only -- lifts signal and noise together and
    // cannot improve SNR. Its value is downstream gain staging.
    out_gain_ = expf(held_outlvl_*logf(8.0f));           // 1x .. 8x   (0 .. +18 dB)

    // The module locks Speed, Start and Size while recording, so the length of the pass is
    // known from its first sample. Knob moves made during a pass take effect when it ends.
    if (!rec_.recording()) {
        use_start_ = held_start_; use_size_ = held_size_; use_speed_ = held_speed_;
    }
    const float g_start   = use_start_;
    const float g_speed   = use_speed_;
    const float g_pitch   = held_pitch_;
    const float g_blend   = held_blend_;
    const float g_density = held_dens_;

    speed_ = LawSpeed(KnobSpeed(g_speed), c.freeze);
    pitch_ = LawPitch(KnobPitch(g_pitch));
    float gfreq = LawDensity(g_density);
    float gsize = LawGrainSizeMs(held_ovl_, gfreq);
    float voc_g, dry_g, grain_g;
    LawBlendLive(g_blend, &voc_g, &dry_g, &grain_g);
    // Window now lives entirely on the EXPO toggle -- POT3's shift slot became Grain
    // Spray. EXPO off = Bartlett (index 3, moderately sharp). EXPO on = Expodec (index 2,
    // sharp attack with an exponential tail).
    memcpy(wmix_, bank_[c.expo ? W_EXPODEC : W_BARTLETT], sizeof(float)*(WIN_LEN+1));

    const bool empty = (rec_.length() <= 0);
    int   blen     = empty ? cap_ : rec_.length();
    double blen_sec = (double)blen/sr_;
    double lstart, lsize;
    LawLoop(g_start, use_size_, blen_sec, &lstart, &lsize);
    const double phase0 = phase_;               // where this block starts playing from

    // LFO -> READ POSITION only. Loop start/size are computed BEFORE this, so loop
    // geometry and playback rate are untouched. At depth 0 output is bit-identical.
    const float lfo_hz  = 0.02f*expf(held_rate_*logf(2.0f/0.02f));   // 0.02 .. 2 Hz
    // UNIPOLAR 0..+1.0 of the loop, squared curve. Bipolar had the same peak-to-peak span
    // but pulled the read position behind the playhead; unipolar anchors the sweep at
    // Start and moves forward only.
    const float lfo_amt = held_depth_*held_depth_;
    const float lfo_a = lfo_prev_;
    const float lfo_b = lfo_.Tick(lfo_hz, n);
    lfo_prev_ = lfo_b;

    // SIZE LFO (page 3: POT2 rate, POT3 depth). Plain sine, bipolar. Multiplies loop
    // length by 2^(depth^2 * lfo), so full depth breathes between half and double length.
    // Multiplicative keeps the effect uniform across the Size knob's squared curve. The
    // phasor is normalised over the loop, so a changing length rescales rather than jumps.
    // Recording uses the UNMODULATED lsize: loop geometry for the buffer must not breathe.
    // SIZE LFO shape tracks its own rate. At the slow end the asymmetry is audible as
    // motion, so skew sits at 0.35 (quick rise, long sink). As the rate climbs that
    // shape stops reading as shape and just colours the wobble, so it eases toward 0.50,
    // a plain sine. One knob sets both.
    lfo2_.SetSkew(0.35f + held_rate2_*0.15f);
    const float lfo2_hz  = 0.02f*expf(held_rate2_*logf(2.0f/0.02f));
    const float lfo2_amt = held_depth2_*held_depth2_;
    const float lfo2_a = lfo2_prev_;
    const float lfo2_b = lfo2_.Tick(lfo2_hz, n);
    lfo2_prev_ = lfo2_b;

    for (int i = 0; i < n; ++i) {
        float l2  = lfo2_a + (lfo2_b-lfo2_a)*((float)(i+1)/(float)n);
        double lsz = lsize*exp2f(lfo2_amt*l2);
        double finc = ((1.0/lsz)*speed_)/sr_;
        phase_ += finc;
        while (phase_ >= 1.0) phase_ -= 1.0;
        while (phase_ <  0.0) phase_ += 1.0;
        float mix = lfo_a + (lfo_b-lfo_a)*((float)(i+1)/(float)n);  // smooth across block
        float uni = (mix + 1.0f)*0.5f;                              // -1..1 -> 0..1
        double mp = phase_ + uni*lfo_amt;
        mp -= floor(mp);                                           // wrap into [0,1)
        // One read position for both engines, as in the original: Start and Size bound the
        // grains exactly as they bound the vocoder. mincer wants seconds, partikkel wants a
        // fraction of the whole recording.
        tpos_[i] = lstart + mp*lsz;
        ppos_[i] = (float)(tpos_[i]/blen_sec);
    }

    // Skip the engine whose blend coefficient is exactly zero. Constant-power crossfade
    // means one side hits 0 at each extreme, and computing a grain cloud purely to
    // multiply it by zero is waste that displaced the vocoder's frame.
    // Blend glides across the block, as stock's interp does. Stepping it once per block is
    // a 94 Hz staircase whenever the knob or an LFO is moving it.
    if (!blend_primed_) { voc_gp_=voc_g; dry_gp_=dry_g; grn_gp_=grain_g; blend_primed_=true; }
    const float vg0 = voc_gp_, dg0 = dry_gp_, gg0 = grn_gp_;
    const float vgd = (voc_g-vg0)/(float)n, dgd = (dry_g-dg0)/(float)n, ggd = (grain_g-gg0)/(float)n;
    voc_gp_ = voc_g; dry_gp_ = dry_g; grn_gp_ = grain_g;
    const bool need_voc   = !empty && (voc_g   > 1e-4f || vg0 > 1e-4f);
    const bool need_grain = !empty && (grain_g > 1e-4f || gg0 > 1e-4f);
    const LoopView lv = rec_.view();

    if (need_voc) pv_.Process(tpos_, lv, pitch_, 1.0f, voc_, n);
    else          for (int i = 0; i < n; ++i) voc_[i] = 0.0f;

    if (need_grain) {
        gr_.Process(lv, ppos_, gfreq, gsize, pitch_, wmix_, grn_, n,
                    held_spray_, held_prand_);
        rms_.Process(grn_, n);
    } else          for (int i = 0; i < n; ++i) grn_[i] = 0.0f;

    for (int i = 0; i < n; ++i) {
        float d = dc_.Process(in[i]);            // DC removed BEFORE engine and recorder
        // Mix BEFORE output gain. The recorder must never see out_gain_ -- `out` feeds the
        // overdub path, so with output boosted every pass would write the loop back
        // louder and compound on itself. Output level is monitoring only.
        const float bk = (float)(i+1);
        float wet = voc_[i]*(vg0+vgd*bk) + grn_[i]*(gg0+ggd*bk);
        float pre = wet + d*(dg0+dgd*bk);
        // Soft-limit the recorded copy so the buffer itself cannot run away, and the
        // monitored copy separately so the codec cannot wrap. Constant-power crossfade
        // assumes uncorrelated sources; at unity speed/pitch the vocoder tracks dry
        // closely, so intermediate Blend can sum toward 1.41x.
        float ap = fabsf(pre);
        if (ap > 0.9f) pre = (pre > 0.0f ? 1.0f : -1.0f)*(0.9f + 0.1f*tanhf((ap-0.9f)/0.1f));
        pre_[i] = pre;
        // Record feed: the engines only. The live input is added once by the recorder. Taking
        // it from `pre` recorded your playing twice, up to +6 dB hot with Blend at centre.
        float aw = fabsf(wet);
        if (aw > 0.9f) wet = (wet > 0.0f ? 1.0f : -1.0f)*(0.9f + 0.1f*tanhf((aw-0.9f)/0.1f));
        rfeed_[i] = wet;

        ing_[i] = d*in_gain_;                    // overdub level, recorded copy only
    }

    // BARBER-POLE PHASER (page 3: POT4 speed, POT5 feedback, POT6 mix).
    // Four parallel six-stage allpass chains sweep the same exponential range with their
    // LFO phases staggered, each amplitude-windowed so it is silent at both ends of its
    // travel. Around 24 notches slide upward at once and never sweep back: as the top
    // group fades out a fresh group is already climbing from the bottom. The four
    // staggered raised cosines sum to exactly 2.0, so the handover has no amplitude
    // ripple at all. Applied to the pre-gain mix, so overdubs record it.
    if (c.record && !rec_.recording()) {
        if (empty) rec_.StartTake();
        else {
            const int base = (int)(lstart*sr_ + 0.5);
            const int reg  = std::max(1, (int)(lsize*sr_ + 0.5));
            if (speed_ == 1.0f || c.freeze) {
                // Normal speed: layer in place. Freeze keeps its one-loop-length pass.
                rec_.StartLayer(base, reg, (int)(phase0*reg));
            } else {
                // Any other speed: one full pass takes size/|speed|, and is written out as
                // heard. Half speed on a 4 s loop records 8 s.
                const double sp = std::max((double)fabsf(speed_), 1e-4);
                rec_.StartPrint(base, (int)std::min(reg/sp, (double)cap_));
            }
        }
    }
    if (!c.record && rec_.recording()) rec_.Stop();
    // RECORD TAP. Taken BEFORE the page-3 effects, so the buffer never contains freq
    // shift or bandpass. With the tap after them, an overdub recorded already-shifted
    // material and the next pass shifted it again: frequency shifting is not idempotent,
    // so layers drifted further out on every pass. Effects are now monitoring and
    // playback only, applied once, non-destructive.
    // Record source: loop playback + new input, INDEPENDENT of Blend. Stock scales the input
    // by the blend dry factor, which is 0.0 at both Blend extremes, so overdubbing at hard
    // CW or CCW never captured what you played. Deliberate deviation.
    rec_.Process(rfeed_, ing_, n);
    switch (rec_.TakeDone()) {
    case Recorder::TAKE:                        // first take: play it from the top
        phase_ = 0.0;
        break;
    case Recorder::PRINT: {                     // carry straight on from what was just heard
        double st, sz;
        LawLoop(held_start_, held_size_, (double)rec_.length()/sr_, &st, &sz);
        const double ph = ((double)(rec_.base()+rec_.since())/sr_ - st)/sz;
        phase_ = (ph >= 0.0 && ph < 1.0) ? ph : 0.0;
        ReleaseSpeedPitch();
        break; }
    case Recorder::LAYER:
        ReleaseSpeedPitch();
        break;
    default: break;
    }
    rec_.ServiceCopy();

    // FREQ SHIFT (page 3: POT5 amount, POT4 mix). Hilbert SSB, one sideband only, which
    // is what makes it inharmonic rather than ring mod. Dead zone at centre, then
    // exponential 0.5 Hz to 100 Hz each side: most of the travel sits in the 1 to 30 Hz
    // zone where sidebands colour the tone without destroying pitch.
    {
        float r  = (held_fshift_ - 0.5f)*2.0f;
        float ar = fabsf(r);
        float hz = 0.0f;
        if (ar > 0.03f) {
            float t = (ar - 0.03f)/0.97f;
            hz = 0.5f*expf(t*logf(200.0f));
            if (r < 0.0f) hz = -hz;
        }
        fsh_.Process(pre_, n, hz, held_fsmix_);
    }

    // BANDPASS (page 3: POT1). Last in the chain, before output gain. Centre is off; the
    // wet amount fades in over the first 15% of travel either side so there is no jump at
    // the dead zone. CCW sweeps down from 900 Hz to 120 Hz, CW up from 900 Hz to 6 kHz,
    // both exponential, so the knob tracks pitch rather than linear frequency.
    {
        float r  = (held_bpf_ - 0.5f)*2.0f;                    // -1 .. +1
        float ar = fabsf(r);
        if (ar > 0.03f) {
            float t  = (ar - 0.03f)/0.97f;                     // 0 .. 1 outside dead zone
            float hz = (r < 0.0f) ? 900.0f*expf(-t*logf(900.0f/120.0f))
                                  : 900.0f*expf( t*logf(6000.0f/900.0f));
            // LFO 2 is global: when latched on (page 3 + SW2 flip) it modulates the
            // bandpass as well as loop length, sharing one rate, depth and shape.
            // Bipolar and exponential, +/- 2 octaves at full depth, so the sweep
            // tracks pitch and stays centred on whatever POT1 is set to. Depth 0
            // leaves the filter still, so the latch costs nothing until you use it.
            if (c.bpf_lfo) hz *= exp2f(lfo2_amt*lfo2_b*2.0f);
            if (hz < 40.0f)    hz = 40.0f;
            if (hz > 12000.0f) hz = 12000.0f;
            float mx = t < 0.15f ? t/0.15f : 1.0f;
            bpf_.Process(pre_, n, hz, mx);
        }
    }

    // Re-apply output gain and limit for the monitored copy.
    for (int i = 0; i < n; ++i) {
        float y = pre_[i]*out_gain_;
        float a = fabsf(y);
        if (a > 0.9f) y = (y > 0.0f ? 1.0f : -1.0f)*(0.9f + 0.1f*tanhf((a-0.9f)/0.1f));
        out[i] = y;
    }


    if (c.bypass) for (int i = 0; i < n; ++i) out[i] = in[i];

    // MUTE (page-3 SW4 latch). Targets silence ONLY while bypassed with the latch
    // armed. Everywhere else the gain is exactly 1.0f and this block is skipped, so an
    // engaged signal is never multiplied and is bit-identical to v1.33.
    //
    // Why: bypass passing the input through means it comes back a block-plus late,
    // which on a parallel mixer send combs against the desk's direct path. Ramped
    // rather than cut, because a step to zero is a click and clicks on a send go
    // straight into the mix.
    const float mt = (c.bypass && c.mute_bypass) ? 0.0f : 1.0f;
    if (mt != 1.0f || mute_g_ != 1.0f) {
        for (int i = 0; i < n; ++i) {
            mute_g_ += (mt - mute_g_)*0.0104f;   // one pole, ~2 ms tau, settles in ~10 ms
            out[i]  *= mute_g_;
        }
        // Land on the rails exactly. An exponential never arrives, and only an exact
        // 1.0f lets the next block skip the loop and leave the audio alone.
        if (mt == 0.0f && mute_g_ < 1.0e-4f) mute_g_ = 0.0f;
        if (mt == 1.0f && mute_g_ > 0.9999f)  mute_g_ = 1.0f;
    }
}

} // namespace neb
