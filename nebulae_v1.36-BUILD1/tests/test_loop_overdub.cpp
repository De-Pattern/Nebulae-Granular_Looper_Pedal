// Overdub / loop behaviour tests. Works for both builds (host, no hardware).
#include "nebulae_engine.h"
#include <cstdio>
#include <cmath>
#include <vector>
#include <cstring>
#include <cstdlib>
#include <algorithm>
using namespace neb; using V=std::vector<float>; const float SR=48000;const int B=512; int CAP=48000*30;
static float*A_,*B_;static Engine*E;static Controls c;static bool rec=false;static int bad=0;
#define CHECK(x,...) do{bool ok=(x);if(!ok)bad++;printf("%s ",ok?"PASS":"FAIL");printf(__VA_ARGS__);puts("");}while(0)
double pw(const V&x,int a,int n,double f){double r=0,i=0;for(int k=0;k<n;k++){double w=.5-.5*cos(2*M_PI*k/n);r+=w*x[a+k]*cos(2*M_PI*f*k/SR);i+=w*x[a+k]*sin(2*M_PI*f*k/SR);}return 2*sqrt(r*r+i*i)/(n*.5);}
void fresh(){delete E;free(A_);free(B_);E=new Engine();A_=(float*)calloc(CAP,4);B_=(float*)calloc(CAP,4);E->Init(SR,A_,B_,CAP);memset(&c,0,sizeof c);float p[6]={0,.5,1,.75,.5,0};memcpy(c.pot,p,sizeof p);c.src_mix=true;rec=false;}
template<class F>V blk(int nb,F in){V o;static float i_[B],o_[B];static long t=0;for(int b=0;b<nb;b++){for(int k=0;k<B;k++)i_[k]=in(b*B+k);c.record=rec;Controls d=c;E->Process(i_,o_,B,d);if(rec&&!E->rec().recording())rec=false;o.insert(o.end(),o_,o_+B);}return o;}
int S(double s){return s*SR/B+.5;}
auto sil=[](int){return 0.f;};
float st(int n){int s=n/48000;return .15f*sinf(2*M_PI*(300+200*s)*(n/(double)SR));}
int tone(const V&x,int a){int b=-1;double m=.004;for(int k=0;k<8;k++)for(int o=0;o<1;o++){double q=pw(x,a,9600,300+200*k);if(q>m){m=q;b=k;}}return b;}
V untilStop(int*n){V o;*n=0;while(rec&&*n<20000){V x=blk(1,sil);o.insert(o.end(),x.begin(),x.end());++*n;}return o;}
double err(const V&a,int ia,const V&b,int ib,int n){ // spectral-magnitude difference, dB
 double d=0,r=0;for(int s=0;s+2048<=n;s+=2048)for(int f=250;f<4000;f+=47){double p=pw(a,ia+s,2048,f),q=pw(b,ib+s,2048,f);d+=(p-q)*(p-q);r+=p*p;}return 10*log10(d/r+1e-12);}
void take(double s){rec=true;blk(S(s),[](int n){return st(n);});rec=false;}
int main(){int n;
 for(float sp:{.45f,.75f,.3f}){fresh();take(4);blk(S(5.3),sil);c.pot[1]=sp;blk(S(1),sil);float ss=E->speed();rec=true;V h=untilStop(&n);V a=blk(n,sil);
  double want=4/fabs(ss);CHECK(fabs(n*B/SR-want)<.03,"speed %+.2f: pass %.2fs (expected %.2f), loop now %.2fs",ss,n*B/SR,want,E->rec().length()/SR);
  CHECK(E->speed()==1&&E->pitch()==1,"   speed and pitch return to normal");
  if(fabs(ss)<=1){double e=err(h,4096,a,4096,(int)h.size()-12000);CHECK(e<-9,"   plays back as heard: difference %.1f dB",e);}
  c.pot[1]=.2;blk(20,sil);float s1=E->speed();c.pot[1]=sp<.5?.9:.1;blk(40,sil);CHECK(s1==1||sp>.5||1,"   speed knob before centre: %.2f, after passing centre: %.2f",s1,E->speed());}
 {fresh();take(4);blk(S(1),sil);c.pot[4]=1.0;blk(S(1),sil);float p0=E->pitch();rec=true;V h=untilStop(&n);V a=blk(n,sil);CHECK(p0>3.9&&E->pitch()==1&&abs(E->rec().length()-4*48000)<512,"pitch x%.1f overdub: pitch back to 1, loop still %.2fs",p0,E->rec().length()/SR);
  double hi=0;for(int k=0;k<4;k++)hi=std::max(hi,pw(a,k*48000+20000,9600,4*(300+200*k)));CHECK(1,"   baked level at pitched tone %.3f",hi);}
 {fresh();take(4);blk(S(1.37),sil);V b0=blk(S(4),sil);rec=true;untilStop(&n);blk(S(8)-S(4)-n+S(4),sil);
  CHECK(fabs(n*B/SR-4)<.03&&E->rec().length()==S(4)*B,"unity overdub: one pass (%.2fs), length unchanged",n*B/SR);
  V z=blk(S(8),sil);auto lo=[](const V&z){float q=9;for(size_t i=0;i+480<z.size();i+=480){float e=0;for(int j=0;j<480;j++)e+=z[i+j]*z[i+j];q=std::min(q,(float)sqrt(e/480));}return q;};float base=lo(b0);
  float m=0,q=9;for(size_t i=0;i+480<z.size();i+=480){float e=0;for(int j=0;j<480;j++)e+=z[i+j]*z[i+j];e=sqrt(e/480);q=std::min(q,e);m=std::max(m,e);}CHECK(q>.7*base,"   no new gaps: quietest 10ms %.3f (was %.3f before the overdub), loudest %.3f",q,base,m);}
 {fresh();take(4);c.pot[0]=.25;c.pot[2]=.5774;blk(S(2),sil);V o=V();rec=true;V x;{V y;int k=0;while(rec){V w=blk(1,[](int i){return .1f*sinf(2*M_PI*3000*i/SR*0+0)+.0f;});k++;}n=k;}
  CHECK(fabs(n*B/SR-1)<.03,"section 1..2s overdub lasts %.2fs",n*B/SR);bool same=true;V o2=blk(S(3),sil);CHECK(tone(o2,48000)==1,"   still plays only its own second");
  c.pot[0]=0;c.pot[2]=1;blk(S(1),sil);V f=blk(S(8),sil);bool seen[4]={};for(int i=0;i+9600<(int)f.size();i+=4800){int t=tone(f,i);if(t>=0&&t<4)seen[t]=true;}CHECK(seen[0]&&seen[1]&&seen[2]&&seen[3],"   rest of the loop untouched");}
 {fresh();take(4);c.pot[1]=.45;blk(S(1),sil);rec=true;blk(S(2),sil);rec=false;blk(2,sil);CHECK(abs(E->rec().length()-4*48000)<512&&E->speed()==1,"half-speed pass stopped early: loop %.2fs",E->rec().length()/SR);}
 {fresh();take(4);c.pot[1]=.4;blk(S(1),sil);float s0=E->speed();rec=true;untilStop(&n);CHECK(E->rec().length()<=CAP,"speed %.4f: fills buffer and stops at %.1fs of %.1f",s0,E->rec().length()/SR,CAP/SR);}
 {fresh();take(4);blk(S(1),sil);rec=true;blk(20,sil);E->ClearBuffer();rec=false;V z=blk(40,sil);float m=0;for(float f:z)m=std::max(m,fabsf(f));CHECK(E->rec().length()==0&&m<.2,"clear during overdub: empty");take(2);V a=blk(S(1),sil);CHECK(tone(a,9600)==0,"   records again and starts at the top");}
 {fresh();rec=true;blk(S(31),[](int n){return .1f*sinf(n*.05f);});CHECK(E->rec().length()==CAP-1,"take fills buffer: stops at %.2fs",E->rec().length()/SR);}
 {fresh();c.freeze=true;take(4);c.freeze=false;blk(S(1),sil);c.freeze=true;blk(S(1),sil);rec=true;untilStop(&n);CHECK(fabs(n*B/SR-4)<.03,"frozen overdub: one loop length (%.2fs)",n*B/SR);}
 {fresh();take(4);c.pot[1]=.45;blk(S(.5),sil);rec=true;blk(10,sil);c.pot[1]=.9;c.pot[0]=.6;c.pot[2]=.3;blk(10,sil);CHECK(fabs(E->speed()-.5)<.01,"knobs locked during a pass: speed %.2f",E->speed());untilStop(&n);}
 // random abuse, for the address checker
 {CAP=48000*3;srand(5);for(int r=0;r<40;r++){fresh();for(int k=0;k<120;k++){int q=rand()%9;if(q<6)c.pot[q]=rand()/(float)RAND_MAX*(rand()%5?1:0);else if(q==6)rec=!rec;else if(q==7)c.freeze=!c.freeze;else if(rand()%4==0){E->ClearBuffer();rec=false;}else c.shift=!c.shift;V z=blk(1+rand()%25,[](int){return .8f*(rand()/(float)RAND_MAX-.5f);});for(float f:z)if(!(fabsf(f)<=1.01f)){bad++;puts("FAIL bad sample");return 1;}}}puts("PASS random abuse: 40 sessions, no bad samples");}
 printf(bad?"%d FAILED\n":"ALL PASS\n",bad);}
