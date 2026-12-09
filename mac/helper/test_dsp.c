#include <stdio.h>
#include <stdlib.h>
#include "dsp.h"

/* Prova: kick sulla traccia 0 ogni 120 ms con coda che decade, tono continuo sulla traccia 5,
   rumore sotto soglia sulla traccia 7, un colpo debole ma sopra soglia sulla traccia 9. */
int main(void) {
  Dsp d; dsp_init(&d, 0.004f);
  double dt = 5.33; /* 256 frame a 48 kHz */
  int hits[NTRK], cnt[NTRK] = {0};
  double t = 0;
  for (int blk = 0; blk < (int)(2000 / dt); blk++, t += dt) {
    float peaks[NTRK] = {0};
    double since = fmod(t, 120.0);
    peaks[0] = (float)(0.8 * exp(-since / 60.0));       /* kick */
    peaks[5] = 0.2f;                                   /* tono continuo */
    peaks[7] = 0.002f;                                 /* sotto soglia */
    peaks[9] = (t >= 500 && t < 520) ? 0.01f : 0.0f;   /* colpo debole */
    int n = dsp_block(&d, peaks, dt, hits);
    for (int i = 0; i < n; i++) cnt[hits[i]]++;
  }
  printf("traccia0=%d (attesi 17) traccia5=%d (atteso 1) traccia7=%d (atteso 0) traccia9=%d (atteso 1)\n", cnt[0], cnt[5], cnt[7], cnt[9]);
  int ok = cnt[0] >= 16 && cnt[0] <= 17 && cnt[5] == 1 && cnt[7] == 0 && cnt[9] == 1;
  puts(ok ? "OK" : "ERRORE");
  return ok ? 0 : 1;
}
