/* prova del vocoder su Linux: gcc -O2 test_voc.c -o tv -lm && ./tv */
#include <stdio.h>
#include "voc.h"
static float rms(const float*x,int n){double s=0;for(int i=0;i<n;i++)s+=x[i]*x[i];return sqrtf(s/n);}
int main(){
 VocPar p={.bands=24,.atkMs=5,.relMs=60,.shift=0,.cons=0.4f,.mix=1,.vol=1,.gateDb=-48,.play=1,.freeze=0,.x=1,.y=1,.ver=1};
 static Voc v; float sr=48000; voc_init(&v,sr,&p);
 int N=48000; static float mic[48000],car[48000],out[48000];
 for(float carAmp=0.02f;carAmp<=0.8f;carAmp*=4){
 for(int i=0;i<N;i++){float t=i/sr; float syl=(sinf(2*M_PI*3*t)>0)?1:0; // syllables
   float ph=fmodf(t*120,1); mic[i]=0.2f*syl*(ph<0.1f?1:-0.11f)*(0.5f+0.5f*sinf(2*M_PI*700*t));
   car[i]=carAmp*((fmodf(t*220,1)*2-1)+(fmodf(t*277,1)*2-1)+(fmodf(t*330,1)*2-1))/3;}
 voc_init(&v,sr,&p);
 for(int i=0;i<N;i+=240)voc_block(&v,&p,mic+i,car+i,out+i,240);
 printf("car %.2f: mic rms %.3f car rms %.3f out rms %.3f peak-ish\n",carAmp,rms(mic,N),rms(car,N),rms(out+N/2,N/2));}
 // silence mic -> gate
 for(int i=0;i<N;i++)mic[i]=0.0005f*voc_noise(&v);
 for(int i=0;i<N;i+=240)voc_block(&v,&p,mic+i,car+i,out+i,240);
 printf("silent mic out rms %.5f genv %.5f gg %.3f carrms %.3f\n",rms(out+N/2,N/2),v.genv,v.gg,rms(car,N));
 p.play=0; for(int i=0;i<N;i+=240)voc_block(&v,&p,mic+i,car+i,out+i,240); printf("play0 %.5f\n",rms(out+N/2,N/2));
 // bands change
 p.play=1;p.bands=32;p.shift=5;p.ver++; for(int i=0;i<N;i+=240)voc_block(&v,&p,mic+i,car+i,out+i,240); printf("ok after rebuild nb=%d\n",v.nb);
 // ring
 static VRing q; q.lat=1024; float buf[512],o2[441]; double maxjump=0; float last=0; long phase=0; int glitch=0;
 for(int blk=0;blk<2000;blk++){ for(int i=0;i<480;i++){buf[i]=sinf(2*M_PI*phase/48000.0*100);phase++;} vr_write(&q,buf,480);
   vr_read(&q,o2,441,48000.0/44100.0); for(int i=0;i<441;i++){float d=fabsf(o2[i]-last); if(blk>5&&d>0.03f)glitch++; last=o2[i];}}
 printf("ring glitches %d\n",glitch);
}
