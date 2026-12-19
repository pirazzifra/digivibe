/* prova degli effetti del Mac su Linux: gcc -O2 test_fx.c -o tfx -lm && ./tfx */
#include <stdio.h>
#include <time.h>
#include "fxmac.h"
static float IN[NBUS][2][FXB];
int main(void) {
  float sr = 48000; static Fx f; fx_init(&f, sr); f.lim = 1;
  /* 1. riverbero: un impulso deve dare indietro la coda (latenza FXB) */
  RevPar rp = { RK_SALA, 0, 60, 55, 6, 45, 100, 0, 0, 100 }; /* taglia bassi 0 = 20 Hz */
  Ir ir = fx_mkir(&rp, sr, 0); Conv *cv = conv_make(&ir); rev_swap(&f.r[0], cv); f.rp[0] = rp; rev_set(&f.r[0], &rp, sr);
  f.r[0].ret = 1; f.vol = 1;
  int N = ir.len + 3 * B2; float *ol = calloc(N + FXB, 4), *orr = calloc(N + FXB, 4);
  Rev *r = &f.r[0]; FBq h0 = r->hpl;
  for (int b = 0; b * FXB < N; b++) {
    float il[FXB] = { 0 }, iR[FXB] = { 0 }; if (b == 0) { il[0] = 1; iR[0] = 1; }
    rev_block(r, il, iR, ol + b * FXB, orr + b * FXB, sr);
  }
  /* il riferimento: la coda filtrata dal taglia bassi */
  FBq hq = h0; double err = 0, ref = 0;
  for (int i = 0; i < ir.len; i++) { float x = fbq_run(&hq, i == 0 ? 1.0f : 0.0f); (void)x; }
  /* confronto diretto: convoluzione della coda col taglia bassi applicato all'impulso */
  float *hp = calloc(ir.len, 4); hq = h0; for (int i = 0; i < ir.len; i++) hp[i] = fbq_run(&hq, i == 0 ? 1.0f : 0.0f);
  for (int n = 0; n < ir.len; n += 997) { double y = 0; int m = n; for (int k = 0; k <= m; k++) y += hp[k] * ir.l[n - k];
    err += (ol[n] - y) * (ol[n] - y); ref += y * y; }
  printf("riverbero: lunghezza %d, errore relativo %.2e (deve essere piccolo)\n", ir.len, sqrt(err / (ref + 1e-20)));
  /* 2. delay: 1/4 a 120 bpm, ripetizioni 50, ping-pong 0 */
  static Fx g; fx_init(&g, sr);
  DlyPar dp = { 6, 50, 0, 0, 0, 0, 100, 0, 100 }; g.dp[0] = dp; dly_set(&g.d[0], &dp, 120, 0, sr);
  Dly *d = &g.d[0]; d->T = d->tT; d->fLL = d->tfLL; d->fRR = d->tfRR; d->fLR = d->tfLR; d->fRL = d->tfRL; d->inR = d->tinR; d->ret = d->tret; d->mk = d->tmk; d->k = d->tk;
  int M = (int)(sr * 3); float *dl = calloc(M, 4), *dr = calloc(M, 4), *z1 = calloc(M, 4), *z2 = calloc(M, 4), *x1 = calloc(M, 4), *x2 = calloc(M, 4);
  x1[0] = 0.5f; x2[0] = 0.5f;
  dly_block(d, x1, x2, dl, dr, z1, z2, M, sr);
  for (int e = 1; e <= 5; e++) { int at = (int)(e * 0.5 * sr); float m = 0; int mi = 0; for (int i = at - 200; i < at + 200; i++) if (fabsf(dl[i]) > m) { m = fabsf(dl[i]); mi = i; }
    printf("  eco %d: atteso a %d, trovato a %d, livello %.3f\n", e, at, mi, m); }
  /* 3. feedback al massimo con sporco e ping-pong: deve restare limitato */
  DlyPar mx = { 0, 100, 100, 100, 100, 0, 100, 0, 100 }; dly_set(&g.d[1], &mx, 120, 0, sr);
  float peak = 0; for (int b = 0; b < 4000; b++) { float a[FXB], bb[FXB], o1[FXB] = { 0 }, o2[FXB] = { 0 }, q1[FXB] = { 0 }, q2[FXB] = { 0 };
    for (int i = 0; i < FXB; i++) { a[i] = b < 40 ? 0.9f * sinf(i * 0.3f + b) : 0; bb[i] = a[i]; }
    dly_block(&g.d[1], a, bb, o1, o2, q1, q2, FXB, sr); if (b > 3000) for (int i = 0; i < FXB; i++) if (fabsf(o1[i]) > peak) peak = fabsf(o1[i]); }
  printf("feedback massimo: picco dopo 16 s = %.4f (deve scendere, < 0.9)\n", peak);
  /* 4. tempo: 4 riverberi lunghi (CATTEDRALE durata 100) + 4 delay, 10 s */
  static Fx h; fx_init(&h, sr);
  RevPar big = { RK_METALLO, 0, 95, 100, 12, 35, 100, 0, 25, 80 };
  clock_t t0 = clock(); Ir bi = fx_mkir(&big, sr, 0); Conv *bc = conv_make(&bi);
  printf("coda lunga %.1f s: creata in %.0f ms\n", bi.len / sr, (clock() - t0) * 1000.0 / CLOCKS_PER_SEC);
  for (int i = 0; i < NR; i++) { rev_swap(&h.r[i], conv_make(&bi)); h.r[i].tret = 0.8f; }
  t0 = clock(); float oL[FXB], oR[FXB]; int nb = (int)(10 * sr / FXB);
  for (int b = 0; b < nb; b++) { for (int k = 0; k < NBUS; k++) for (int i = 0; i < FXB; i++) IN[k][0][i] = IN[k][1][i] = 0.1f * sinf((b * FXB + i) * 0.01f * (k + 1));
    fx_block(&h, IN, oL, oR); }
  double s = (double)(clock() - t0) / CLOCKS_PER_SEC;
  printf("10 s di audio con 4 code da %.1f s: %.2f s di calcolo (%.0f%% di un core)\n", bi.len / sr, s, s * 10);
  conv_free(bc); ir_free(&bi); ir_free(&ir);
  return 0;
}
