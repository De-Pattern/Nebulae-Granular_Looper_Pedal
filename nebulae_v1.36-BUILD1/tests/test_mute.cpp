// Build 1 v1.34: MUTE latch (page-3 SW4).
//
// The load-bearing test is not that mute silences things - it is that arming the latch
// leaves engaged audio BIT-IDENTICAL to v1.33. Everything else is secondary.
#include "nebulae_engine.h"
#include <cstdio>
#include <cmath>
#include <cstring>
#include <vector>

using namespace neb;
static const int SR = 48000, CAP = SR*4, N = 512;
static std::vector<float> gA, gB;
static int fails = 0;

static void defaults(Controls& c) {
    for (int i = 0; i < 6; ++i) c.pot[i] = 0.5f;
    c.shift = c.page3 = false; c.bpf_lfo = false; c.mute_bypass = false;
    c.src_mix = false; c.expo = false; c.freeze = false;
    c.record = false; c.bypass = false;
}
// Build 1 pages: 0 primary, 1 shift (SW1 up), 2 tertiary (SW1 up + FS1 held).
static void setPage(Controls& c, int page) {
    c.shift = (page >= 1); c.page3 = (page == 2);
}
static void grabPot(Engine& e, Controls& c, int page, int pot, float target) {
    float in[N] = {0}, out[N];
    setPage(c, page);
    for (int s = 0; s < 40; ++s) { c.pot[pot] = 1.0f - s/39.0f; e.Process(in, out, N, c); }
    for (int s = 0; s < 40; ++s) { c.pot[pot] = s/39.0f;        e.Process(in, out, N, c); }
    for (int s = 0; s < 40; ++s) { c.pot[pot] = target;         e.Process(in, out, N, c); }
}
static void loadBuffer(Engine& e, Controls& c, double secs) {
    float in[N], out[N];
    defaults(c); setPage(c, 0);
    c.record = true;
    int blocks = (int)(secs*SR/N); long t = 0;
    for (int b = 0; b < blocks; ++b) {
        for (int i = 0; i < N; ++i, ++t) in[i] = 0.4f*(float)sin(2.0*M_PI*300.0*t/SR);
        e.Process(in, out, N, c);
    }
    c.record = false;
    for (int b = 0; b < 4; ++b) { for (int i=0;i<N;++i) in[i]=0.f; e.Process(in, out, N, c); }
}

int main() {
    gA.assign(CAP, 0.0f); gB.assign(CAP, 0.0f);

    // ---- A: the guarantee. Engaged, latch armed vs not, must be bit-identical ----
    {
        std::vector<float> got[2];
        for (int pass = 0; pass < 2; ++pass) {
            Engine* e = new Engine();
            e->Init((float)SR, gA.data(), gB.data(), CAP);
            Controls c; defaults(c);
            loadBuffer(*e, c, 2.0);
            grabPot(*e, c, 0, 5, 1.0f);              // BLEND fully CW, granular
            c.mute_bypass = (pass == 1);
            c.bypass = false;                        // ENGAGED
            setPage(c, 0);
            float in[N], out[N]; long t = 0;
            for (int b = 0; b < 200; ++b) {
                for (int i = 0; i < N; ++i, ++t)
                    in[i] = 0.3f*(float)sin(2.0*M_PI*220.0*t/SR);
                e->Process(in, out, N, c);
                for (int i = 0; i < N; ++i) got[pass].push_back(out[i]);
            }
            delete e;
        }
        bool identical = (got[0].size() == got[1].size());
        size_t firstdiff = 0;
        if (identical)
            for (size_t i = 0; i < got[0].size(); ++i)
                if (memcmp(&got[0][i], &got[1][i], sizeof(float)) != 0) {
                    identical = false; firstdiff = i; break;
                }
        double rms = 0; for (float v : got[0]) rms += (double)v*v;
        rms = sqrt(rms/got[0].size());
        printf("A  engaged, latch on vs off   rms=%.5f  %s\n", rms,
               identical ? "BIT-IDENTICAL  ok" : "FAIL");
        if (rms < 1e-4) { printf("   FAIL: silence, test is blind\n"); fails++; }
        if (!identical) { printf("   FAIL: diverges at sample %zu\n", firstdiff); fails++; }
    }

    // ---- B: bypassed with the latch OFF still passes the input through ----
    {
        Engine* e = new Engine();
        e->Init((float)SR, gA.data(), gB.data(), CAP);
        Controls c; defaults(c);
        loadBuffer(*e, c, 2.0);
        c.bypass = true; c.mute_bypass = false; setPage(c, 0);
        float in[N], out[N]; long t = 0; bool ok = true;
        for (int b = 0; b < 20; ++b) {
            for (int i = 0; i < N; ++i, ++t) in[i] = 0.3f*(float)sin(2.0*M_PI*220.0*t/SR);
            e->Process(in, out, N, c);
            for (int i = 0; i < N; ++i)
                if (memcmp(&out[i], &in[i], sizeof(float)) != 0) ok = false;
        }
        printf("B  bypass, latch off          %s\n",
               ok ? "passthrough is exact  ok" : "FAIL: output != input");
        if (!ok) fails++;
        delete e;
    }

    // ---- C: bypassed with the latch ON reaches exact silence and stays ----
    {
        Engine* e = new Engine();
        e->Init((float)SR, gA.data(), gB.data(), CAP);
        Controls c; defaults(c);
        loadBuffer(*e, c, 2.0);
        c.bypass = true; c.mute_bypass = true; setPage(c, 0);
        float in[N], out[N]; long t = 0;
        int silent_block = -1;
        for (int b = 0; b < 20; ++b) {
            for (int i = 0; i < N; ++i, ++t) in[i] = 0.3f*(float)sin(2.0*M_PI*220.0*t/SR);
            e->Process(in, out, N, c);
            bool all_zero = true;
            for (int i = 0; i < N; ++i) if (out[i] != 0.0f) all_zero = false;
            if (all_zero && silent_block < 0) silent_block = b;
            if (!all_zero && silent_block >= 0) {
                printf("   FAIL: came back after silence at block %d\n", b); fails++; break;
            }
        }
        double ms = silent_block < 0 ? -1.0 : silent_block*(1000.0*N/SR);
        printf("C  bypass, latch on           exact silence from block %d (%.0f ms)  %s\n",
               silent_block, ms, (silent_block >= 0 && ms <= 40.0) ? "ok" : "FAIL");
        if (silent_block < 0 || ms > 40.0) fails++;
        delete e;
    }

    // ---- D: the drop is ramped, not a cliff ----
    {
        Engine* e = new Engine();
        e->Init((float)SR, gA.data(), gB.data(), CAP);
        Controls c; defaults(c);
        loadBuffer(*e, c, 2.0);
        c.bypass = true; c.mute_bypass = false; setPage(c, 0);
        float in[N], out[N];
        for (int i = 0; i < N; ++i) in[i] = 0.5f;
        e->Process(in, out, N, c);
        float prev = out[N-1];
        c.mute_bypass = true;
        double worst = 0.0;
        for (int b = 0; b < 10; ++b) {
            e->Process(in, out, N, c);
            for (int i = 0; i < N; ++i) {
                double d = fabs((double)out[i] - prev);
                if (d > worst) worst = d;
                prev = out[i];
            }
        }
        bool ok = worst < 0.01;
        printf("D  mute transition            max step=%.5f (a hard cut would be 0.5)  %s\n",
               worst, ok ? "ok" : "FAIL: clicks");
        if (!ok) fails++;
        delete e;
    }

    printf("\n%s  (%d failure%s)\n", fails ? "MUTE TESTS FAILED" : "ALL MUTE TESTS PASSED",
           fails, fails == 1 ? "" : "s");
    return fails ? 1 : 0;
}
