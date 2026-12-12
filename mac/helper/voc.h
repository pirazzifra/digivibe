/* Vocoder di Digi Mac (12/12): la voce (modulatore) dà la forma, il suono vero di Takt o Tone (portante) canta.
   Puro C, senza CoreAudio: si prova anche su Linux con test_voc.c.
   Come la Ruota Armonica: bande logaritmiche da 110 a 7500 Hz, due passa-banda in fila per lato, inviluppo per banda. */
#ifndef VOC_H
#define VOC_H
#include <math.h>
#include <stdint.h>
#include <string.h>

#define VMAXB 32

typedef struct { float b0, b1, b2, a1, a2, z1, z2; } Bq;

static void bq_bp(Bq *q, float f, float Q, float sr) {
  if (f > sr * 0.45f) f = sr * 0.45f;
  float w = 2.0f * (float)M_PI * f / sr, al = sinf(w) / (2.0f * Q), a0 = 1.0f + al;
  q->b0 = al / a0; q->b1 = 0; q->b2 = -al / a0; q->a1 = -2.0f * cosf(w) / a0; q->a2 = (1.0f - al) / a0;
}
static void bq_hp(Bq *q, float f, float sr) {
  float w = 2.0f * (float)M_PI * f / sr, al = sinf(w) / (2.0f * 0.7071f), c = cosf(w), a0 = 1.0f + al;
  q->b0 = (1 + c) / 2 / a0; q->b1 = -(1 + c) / a0; q->b2 = (1 + c) / 2 / a0; q->a1 = -2 * c / a0; q->a2 = (1 - al) / a0;
}
static inline float bq_run(Bq *q, float x) {
  float y = q->b0 * x + q->z1;
  q->z1 = q->b1 * x - q->a1 * y + q->z2;
  q->z2 = q->b2 * x - q->a2 * y;
  return y;
}

/* parametri: li scrive il filo dei comandi, li legge il filo audio */
typedef struct {
  volatile int bands;      /* 16, 24 o 32 */
  volatile float atkMs, relMs;
  volatile float shift;    /* semitoni, voce più alta/più bassa (sposta le bande della portante) */
  volatile float cons;     /* 0..1 rumore per le consonanti */
  volatile float mix;      /* 0..1: 1 = solo vocoder, 0 = solo voce */
  volatile float vol;      /* lineare */
  volatile float gateDb;   /* sotto questa soglia la voce è silenzio */
  volatile int play;       /* 1 = suona (dito sul pad, PROVA, tasto) */
  volatile int freeze;     /* 1 = la voce resta ferma */
  volatile float x, y;     /* dito: x = mix, y = volume (0..1) */
  volatile int ver;        /* cresce a ogni cambio che richiede di rifare i filtri */
} VocPar;

typedef struct {
  float sr; int nb, ver;
  Bq m1[VMAXB], m2[VMAXB], c1[VMAXB], c2[VMAXB], hp;
  float fc[VMAXB], env[VMAXB], cenv[VMAXB], gk[VMAXB];
  float atk, rel, genv, gg, carLv, out, playS, xS, yS;
  float showM[VMAXB], showC[VMAXB], micPk; /* per il disegno: massimo dal'ultima lettura */
  uint32_t rng;
} Voc;

static void voc_setup(Voc *v, const VocPar *p) {
  int n = p->bands; if (n < 8) n = 8; if (n > VMAXB) n = VMAXB;
  v->nb = n; v->ver = p->ver;
  const float lo = 110.0f, hi = 7500.0f;
  float bw = log2f(hi / lo) / (float)(n - 1), r = powf(2.0f, bw);
  float Q = sqrtf(r) / (r - 1.0f) * 1.4f; /* un po' più strette: due filtri in fila */
  float sh = powf(2.0f, p->shift / 12.0f);
  for (int k = 0; k < n; k++) {
    float f = lo * powf(hi / lo, (float)k / (float)(n - 1));
    v->fc[k] = f;
    bq_bp(&v->m1[k], f, Q, v->sr); bq_bp(&v->m2[k], f, Q, v->sr);
    bq_bp(&v->c1[k], f * sh, Q, v->sr); bq_bp(&v->c2[k], f * sh, Q, v->sr);
    v->gk[k] = 12.0f * sqrtf(f / 400.0f) * sqrtf(24.0f / (float)n) * Q;
  }
  float a = p->atkMs < 0.5f ? 0.5f : p->atkMs, rl = p->relMs < 2 ? 2 : p->relMs;
  v->atk = 1.0f - expf(-1.0f / (a * 0.001f * v->sr));
  v->rel = 1.0f - expf(-1.0f / (rl * 0.001f * v->sr));
}

static void voc_init(Voc *v, float sr, const VocPar *p) {
  memset(v, 0, sizeof *v);
  v->sr = sr; v->rng = 22222; v->carLv = 0.05f;
  bq_hp(&v->hp, 90.0f, sr);
  voc_setup(v, p);
}

static inline float voc_noise(Voc *v) { v->rng = v->rng * 1664525u + 1013904223u; return (float)(int32_t)v->rng * (1.0f / 2147483648.0f); }

/* mic e car: n campioni alla frequenza sr; out: n campioni di uscita (mono) */
static void voc_block(Voc *v, const VocPar *p, const float *mic, const float *car, float *out, int n) {
  if (p->ver != v->ver) {
    /* filtri da rifare (bande o spostamento): tengo gli inviluppi, azzero gli stati */
    float e[VMAXB]; memcpy(e, v->env, sizeof e);
    Bq hp = v->hp; voc_setup(v, p); v->hp = hp;
    for (int k = 0; k < VMAXB; k++) { v->env[k] = e[k]; v->m1[k].z1 = v->m1[k].z2 = v->m2[k].z1 = v->m2[k].z2 = 0;
      v->c1[k].z1 = v->c1[k].z2 = v->c2[k].z1 = v->c2[k].z2 = 0; }
  }
  { float a = p->atkMs < 0.5f ? 0.5f : p->atkMs, rl = p->relMs < 2 ? 2 : p->relMs;
    v->atk = 1.0f - expf(-1.0f / (a * 0.001f * v->sr)); v->rel = 1.0f - expf(-1.0f / (rl * 0.001f * v->sr)); }
  const int nb = v->nb, frz = p->freeze;
  const float gth = powf(10.0f, p->gateDb / 20.0f), cons = p->cons, vol = p->vol;
  const float sm = 1.0f - expf(-1.0f / (0.012f * v->sr));          /* 12 ms per play, dito e porta */
  const float gA = 1.0f - expf(-1.0f / (0.002f * v->sr)), gR = 1.0f - expf(-1.0f / (0.12f * v->sr));
  const float cA = 1.0f - expf(-1.0f / (0.3f * v->sr));            /* livello della portante: lento */
  const float play = p->play ? 1.0f : 0.0f, xT = p->x, yT = p->y;
  for (int i = 0; i < n; i++) {
    float m = bq_run(&v->hp, mic[i]), c = car[i], am = fabsf(m);
    if (am > v->micPk) v->micPk = am;
    v->genv += (am > v->genv ? gA : gR) * (am - v->genv);
    float gt = (frz || v->genv > gth) ? 1.0f : 0.0f;
    v->gg += sm * (gt - v->gg);
    /* la portante può essere piano o forte: la porto a un livello costante (con un limite, per non gonfiare il fruscio) */
    v->carLv += cA * (fabsf(c) - v->carLv);
    float cn = c * (0.3f / (v->carLv > 0.01f ? v->carLv : 0.01f));
    float nz = voc_noise(v) * cons * 0.6f;
    float y = 0;
    for (int k = 0; k < nb; k++) {
      float mb = bq_run(&v->m2[k], bq_run(&v->m1[k], m));
      if (!frz) { float e = fabsf(mb); v->env[k] += (e > v->env[k] ? v->atk : v->rel) * (e - v->env[k]); }
      float ci = v->fc[k] > 3000.0f ? cn + nz : cn;
      float cb = bq_run(&v->c2[k], bq_run(&v->c1[k], ci));
      float ce = fabsf(cb); v->cenv[k] += 0.001f * (ce - v->cenv[k]);
      y += cb * v->env[k] * v->gk[k];
    }
    y *= v->gg;
    v->playS += sm * (play - v->playS); v->xS += sm * (xT - v->xS); v->yS += sm * (yT - v->yS);
    float mx = p->mix * v->xS;
    float o = (mx * y + (1.0f - mx) * m * v->gg) * vol * v->yS * v->playS;
    out[i] = tanhf(o);
  }
  for (int k = 0; k < nb; k++) {
    float a = v->env[k] * v->gk[k] * 4.0f, b = v->cenv[k] * 6.0f;
    if (a > v->showM[k]) v->showM[k] = a;
    if (b > v->showC[k]) v->showC[k] = b;
  }
}

/* anello con ricampionamento: un filo scrive alla sua frequenza, l'altro legge alla sua.
   Tiene circa "lat" campioni di ritardo; se le due schede vanno a velocità un filo diverse, corregge piano. */
#define VRING 16384
typedef struct { float b[VRING]; volatile long w; double r; int lat, primed; } VRing;

static void vr_write(VRing *q, const float *x, int n) {
  long w = q->w;
  for (int i = 0; i < n; i++) q->b[(w + i) & (VRING - 1)] = x[i];
  __atomic_store_n(&q->w, w + n, __ATOMIC_RELEASE);
}
/* ratio = frequenza di chi scrive / frequenza di chi legge */
static void vr_read(VRing *q, float *out, int n, double ratio) {
  long w = __atomic_load_n(&q->w, __ATOMIC_ACQUIRE);
  double av = (double)w - q->r;
  if (!q->primed || av < 2.0 || av > 6.0 * q->lat || av > VRING - 64) {
    if (w < q->lat + 2) { for (int i = 0; i < n; i++) out[i] = 0; return; }
    q->r = (double)(w - q->lat); q->primed = 1; av = q->lat;
  }
  double err = (av - q->lat) / (double)q->lat; if (err > 1) err = 1; if (err < -1) err = -1;
  double st = ratio * (1.0 + 0.002 * err);
  for (int i = 0; i < n; i++) {
    if (q->r + 1.0 >= (double)w) { out[i] = 0; continue; }
    long i0 = (long)q->r; float f = (float)(q->r - (double)i0);
    float a = q->b[i0 & (VRING - 1)], b = q->b[(i0 + 1) & (VRING - 1)];
    out[i] = a + (b - a) * f;
    q->r += st;
  }
}
#endif
