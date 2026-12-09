/* Riconoscimento dei colpi per traccia (puro C, senza CoreAudio: si prova anche su Linux). */
#ifndef DSP_H
#define DSP_H
#include <math.h>
#define NTRK 16

typedef struct {
  float thr;          /* soglia sul picco (0..1) */
  float env[NTRK];    /* inviluppo lento del picco, serve a non rilevare due volte la coda di un suono */
  float cool[NTRK];   /* ms prima di poter rilevare un altro colpo */
} Dsp;

static void dsp_init(Dsp *d, float thr) {
  d->thr = thr;
  for (int i = 0; i < NTRK; i++) { d->env[i] = 0; d->cool[i] = 0; }
}

/* peaks: picco (max di L e R) di ogni traccia nel blocco; dt_ms: durata del blocco.
   Scrive in hits[] i numeri di traccia (da 0) che hanno avuto un nuovo colpo e ne restituisce il numero. */
static int dsp_block(Dsp *d, const float *peaks, double dt_ms, int *hits) {
  int n = 0;
  float decay = (float)exp(-dt_ms / 80.0);
  for (int t = 0; t < NTRK; t++) {
    float p = peaks[t];
    d->cool[t] -= (float)dt_ms;
    if (d->cool[t] < 0) d->cool[t] = 0;
    if (p > d->thr && p > d->env[t] * 1.6f && d->cool[t] <= 0) {
      hits[n++] = t;
      d->cool[t] = 20.0f;
    }
    d->env[t] *= decay;
    if (p > d->env[t]) d->env[t] = p;
  }
  return n;
}
#endif
