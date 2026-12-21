/* Registratore di Digi Mac (21/12): la parte senza CoreAudio. Un anello lungo per scheda, e i WAV a 32 bit float scritti
   man mano (l'intestazione si aggiorna ogni secondo: se l'app si chiude male il file resta buono). Si prova con test_rec.c. */
#ifndef RECMAC_H
#define RECMAC_H
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- WAV float stereo ---------- */
#define WAV_MAX 4000000000LL /* byte di audio: oltre, un WAV normale non si può scrivere (a 48 kHz sono 2 ore e 53) */
typedef struct { FILE *f; char path[1200]; int rate; long long fr; float pk; long clip; int err; } Wav;
static void le32(unsigned char *p, uint32_t v) { for (int i = 0; i < 4; i++) p[i] = (unsigned char)(v >> (8 * i)); }
static void le16(unsigned char *p, unsigned v) { p[0] = (unsigned char)v; p[1] = (unsigned char)(v >> 8); }
static void wav_head(Wav *w) {
  unsigned char h[44]; uint32_t n = (uint32_t)(w->fr * 8);
  memcpy(h, "RIFF", 4); le32(h + 4, 36 + n); memcpy(h + 8, "WAVEfmt ", 8); le32(h + 16, 16); le16(h + 20, 3); le16(h + 22, 2);
  le32(h + 24, (uint32_t)w->rate); le32(h + 28, (uint32_t)w->rate * 8); le16(h + 32, 8); le16(h + 34, 32); memcpy(h + 36, "data", 4); le32(h + 40, n);
  if (fseeko(w->f, 0, SEEK_SET) || fwrite(h, 1, 44, w->f) != 44 || fseeko(w->f, 0, SEEK_END) || fflush(w->f)) w->err = 1;
}
static int wav_open(Wav *w, const char *path, int rate) {
  memset(w, 0, sizeof *w); snprintf(w->path, sizeof w->path, "%s", path); w->rate = rate;
  w->f = fopen(path, "wb"); if (!w->f) return 0;
  wav_head(w); return !w->err;
}
static void wav_put(Wav *w, const float *x, int n) { /* n fotogrammi stereo */
  if (!w->f || w->err) return;
  for (int i = 0; i < 2 * n; i++) { float a = fabsf(x[i]); if (a > w->pk) w->pk = a; if (a >= 0.999f) w->clip++; }
  if (fwrite(x, 8, (size_t)n, w->f) != (size_t)n) w->err = 1;
  w->fr += n;
}
static void wav_close(Wav *w) { if (!w->f) return; wav_head(w); if (fclose(w->f)) w->err = 1; w->f = NULL; }

/* ---------- anello lungo: la funzione audio scrive, il filo del disco legge ---------- */
typedef struct { float *b; int nch; long cap; long w, r; long lost; } Rq;
static void rq_init(Rq *q, int nch, long cap) { memset(q, 0, sizeof *q); q->nch = nch; q->cap = cap; q->b = (float *)calloc((size_t)cap * (size_t)nch, sizeof(float)); }
/* il posto per il prossimo fotogramma; NULL se il disco è rimasto indietro */
static int rq_room(Rq *q, int n) { if (q->w - __atomic_load_n(&q->r, __ATOMIC_ACQUIRE) + n > q->cap) { __atomic_fetch_add(&q->lost, n, __ATOMIC_RELAXED); return 0; } return 1; }
static inline float *rq_at(Rq *q, long i) { return q->b + (size_t)(i % q->cap) * (size_t)q->nch; }
static void rq_commit(Rq *q, int n) { __atomic_store_n(&q->w, q->w + n, __ATOMIC_RELEASE); }
static long rq_avail(Rq *q) { return __atomic_load_n(&q->w, __ATOMIC_ACQUIRE) - q->r; }
static void rq_done(Rq *q, long n) { __atomic_store_n(&q->r, q->r + n, __ATOMIC_RELEASE); }

/* un gruppo di coppie stereo che vanno ognuna nel suo file (file chiuso = coppia saltata) */
#define RPAIRS 17
typedef struct { Rq q; Wav w[RPAIRS]; } Rec;
static void rec_drain(Rec *r) {
  static float x[4096 * 2]; long av;
  while ((av = rq_avail(&r->q)) > 0) {
    int n = av > 4096 ? 4096 : (int)av;
    for (int p = 0; p < r->q.nch / 2; p++) { if (!r->w[p].f) continue;
      for (int i = 0; i < n; i++) { const float *s = rq_at(&r->q, r->q.r + i) + 2 * p; x[2 * i] = s[0]; x[2 * i + 1] = s[1]; }
      wav_put(&r->w[p], x, n); }
    rq_done(&r->q, n);
  }
}
#endif
