/* prova del saturatore su Linux: gcc -O2 test_sat.c -o tsat -lm && ./tsat   (esce con 1 se qualcosa non torna) */
#include <stdio.h>
#include <stdlib.h>
#include <time.h>
#include "satmac.h"
#define N 48000
static float x[N], o[2 * N];
static int bad = 0;
static void chk(int ok, const char *s) { printf("%s %s\n", ok ? "  ok " : "ERRORE", s); if (!ok) bad = 1; }
/* ampiezza (dB) della frequenza f in o, canale sinistro, seconda metà */
static double amp(double f) { double a = 0, b = 0; int m = N / 2; for (int i = 0; i < m; i++) { double w = .5 - .5 * cos(2 * M_PI * i / m), v = o[2 * (m + i)] * w; a += v * cos(2 * M_PI * f * i / N); b += v * sin(2 * M_PI * f * i / N); } return 20 * log10(4 * sqrt(a * a + b * b) / m + 1e-12); }
static double rms(const float *v, int st) { double e = 0; for (int i = N / 2; i < N; i++) e += v[i * st] * v[i * st]; return sqrt(e / (N / 2)); }
static void run(SatPar p, double f, double a, int byp) { static SatTr s; sat_clear(&s); for (int i = 0; i < N; i++) x[i] = a * sin(2 * M_PI * f * i / N); for (int i = 0; i < N; i += 128) sat_block(&s, &p, x + i, 1, x + i, 1, o + 2 * i, 128 < N - i ? 128 : N - i, 48000, byp); }
int main(void) {
  char m[200]; const char *nm[] = { "MORBIDA", "DURA", "VALVOLA", "NASTRO", "FUZZ", "PIEGA", "OTTAVA", "BIT" };
  SatPar p = { SC_MORBIDA, 80, 50, 0, 100, 0, 0, 0, 1 };
  run(p, 1000, .3, 0); sprintf(m, "miscela 0 = pulito: %.2f dB (atteso %.2f)", amp(1000), 20 * log10(.3)); chk(fabs(amp(1000) - 20 * log10(.3)) < .05, m);
  p.mix = 100; run(p, 10000, .3, 1); sprintf(m, "PULITO passa a 10 kHz: %.2f dB", amp(10000)); chk(fabs(amp(10000) - 20 * log10(.3)) < .1, m);
  for (int c = 0; c < NSC; c++) for (int eq = 0; eq < 2; eq++) {
    SatPar q = { c, 70, 30, 0, 100, 0, 100, 0, eq }; run(q, 220, .25, 0); double r = 20 * log10(rms(o, 2) / rms(x, 1)); float pk = 0; for (int i = 0; i < 2 * N; i++) if (fabsf(o[i]) > pk) pk = fabsf(o[i]);
    sprintf(m, "%-8s volume uguale %d: %+.1f dB sul pulito, picco %.2f", nm[c], eq, r, pk); chk(isfinite(r) && pk < 4 && (!eq || fabs(r) < 1), m); }
  /* fischi: 7001 Hz con la curva DURA: 5a armonica a 35005 -> torna a 12995 se non c'è il sovracampionamento */
  SatPar d = { SC_DURA, 60, 0, 0, 100, 0, 100, 0, 0 }; run(d, 7001, .5, 0); double al = amp(12995) - amp(7001); sprintf(m, "ripiegamento della 5a armonica: %.0f dB", al); chk(al < -60, m);
  SatPar v = { SC_VALVOLA, 40, 80, 0, 100, 0, 100, 0, 0 }; run(v, 500, .3, 0); sprintf(m, "valvola: 2a armonica %.0f dB, continua tolta %.5f", amp(1000) - amp(500), pow(10, amp(0) / 20)); chk(amp(1000) - amp(500) > -30 && amp(0) < -60, m);
  SatPar b = { SC_FUZZ, 80, 0, 100, 100, 0, 100, 0, 0 }; run(b, 40, .3, 0); double h3 = amp(120) - amp(40); b.lo = 0; run(b, 40, .3, 0); sprintf(m, "bassi puliti a 400 Hz: 3a armonica di 40 Hz %.0f dB contro %.0f", h3, amp(120) - amp(40)); chk(h3 < amp(120) - amp(40) - 10, m);
  static SatTr t[32]; for (int i = 0; i < 32; i++) sat_clear(&t[i]); SatPar h = { SC_NASTRO, 70, 50, 30, 60, 50, 100, 0, 1 };
  clock_t c0 = clock(); for (int i = 0; i < N; i += 128) for (int k = 0; k < 32; k++) sat_block(&t[k], &h, x + i, 1, x + i, 1, o, 128 < N - i ? 128 : N - i, 48000, 0);
  printf("32 tracce saturate insieme: %.0f%% di un core\n", 100.0 * (clock() - c0) / CLOCKS_PER_SEC);
  return bad;
}
