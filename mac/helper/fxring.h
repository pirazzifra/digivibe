/* Anelli a più canali per gli effetti del Mac: uno scrive, uno legge. Puro C (si prova su Linux con test_fx.c).
   mr_read rincorre chi scrive con un piccolo ricampionamento (due schede hanno due orologi), come vr_read del vocoder. */
#ifndef FXRING_H
#define FXRING_H
#include <string.h>
#define MRF 16384 /* fotogrammi */
#define MRMAXCH 16
typedef struct { float b[MRF * MRMAXCH]; int nch; volatile long w; double r; long rx; int lat, primed; } MRing;

static void mr_init(MRing *q, int nch, int lat) { memset(q, 0, sizeof *q); q->nch = nch; q->lat = lat; }
static void mr_write(MRing *q, const float *x, int n) { /* x: n fotogrammi interleaved */
  long w = q->w; int c = q->nch;
  for (int i = 0; i < n; i++) memcpy(q->b + ((w + i) & (MRF - 1)) * c, x + (size_t)i * c, sizeof(float) * (size_t)c);
  __atomic_store_n(&q->w, w + n, __ATOMIC_RELEASE);
}
/* lettura esatta (stesso orologio): quanti fotogrammi pronti, e prendine n */
static long mr_avail(MRing *q) { return __atomic_load_n(&q->w, __ATOMIC_ACQUIRE) - q->rx; }
static void mr_take(MRing *q, float *out, int n) {
  int c = q->nch;
  for (int i = 0; i < n; i++) memcpy(out + (size_t)i * c, q->b + ((q->rx + i) & (MRF - 1)) * c, sizeof(float) * (size_t)c);
  q->rx += n;
}
/* lettura con ricampionamento: ratio = frequenza di chi scrive / frequenza di chi legge. add = 1 somma invece di scrivere */
static void mr_read(MRing *q, float *out, int n, double ratio, int add) {
  int c = q->nch; long w = __atomic_load_n(&q->w, __ATOMIC_ACQUIRE);
  double av = (double)w - q->r;
  if (!q->primed || av < 2.0 || av > 6.0 * q->lat || av > MRF - 64) {
    if (w < q->lat + 2) { if (!add) memset(out, 0, sizeof(float) * (size_t)n * c); return; }
    q->r = (double)(w - q->lat); q->primed = 1; av = q->lat;
  }
  double err = (av - q->lat) / (double)q->lat; if (err > 1) err = 1; if (err < -1) err = -1;
  double st = ratio * (1.0 + 0.002 * err);
  for (int i = 0; i < n; i++) {
    float *o = out + (size_t)i * c;
    if (q->r + 1.0 >= (double)w) { if (!add) for (int k = 0; k < c; k++) o[k] = 0; continue; }
    long i0 = (long)q->r; float f = (float)(q->r - (double)i0);
    const float *a = q->b + (i0 & (MRF - 1)) * c, *b = q->b + ((i0 + 1) & (MRF - 1)) * c;
    for (int k = 0; k < c; k++) { float v = a[k] + (b[k] - a[k]) * f; o[k] = add ? o[k] + v : v; }
    q->r += st;
  }
}
#endif
