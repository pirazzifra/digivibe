/* Effetti del Mac (19/12): delay e riverbero di mandata, come nel LABORATORIO (artifact 6cEwcXXPB83rUNgMEYCdw7).
   Puro C, senza CoreAudio: si prova anche su Linux con test_fx.c.
   4 delay (D1-D4) e 4 riverberi (R1-R4). Ogni traccia di Takt e Tone manda a ognuno con la sua quantità.
   Il motore lavora a blocchi di FXB campioni (latenza FXB). Il riverbero è una convoluzione a due stadi
   (blocchi da 256 per i primi 8192 campioni della coda, da 4096 per il resto), con la coda disegnata da fx_mkir
   (la stessa mkIR del laboratorio, campione per campione). */
#ifndef FXMAC_H
#define FXMAC_H
#include <math.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define FXB 256          /* blocco del motore */
#define ND 4             /* delay */
#define NR 4             /* riverberi */
#define NBUS (ND + NR)   /* mandate: 0-3 delay, 4-7 riverberi */
#define C1N 512          /* FFT del primo stadio (2 x FXB) */
#define S1LEN 8192       /* il primo stadio copre i primi 8192 campioni della coda */
#define B2 4096          /* blocco del secondo stadio */
#define C2N 8192         /* FFT del secondo stadio */
#define P1 (S1LEN / FXB) /* 32 partizioni */

#ifndef M_PI
#define M_PI 3.14159265358979323846
#endif

/* ---------- FFT complessa (radice 2, interleaved re/im) ---------- */
typedef struct { int n; float *tw; int *rev; } Fft;
static void fft_init(Fft *f, int n) {
  f->n = n; f->tw = (float *)malloc(sizeof(float) * n); f->rev = (int *)malloc(sizeof(int) * n);
  for (int i = 0; i < n / 2; i++) { f->tw[2 * i] = (float)cos(-2 * M_PI * i / n); f->tw[2 * i + 1] = (float)sin(-2 * M_PI * i / n); }
  int lg = 0; while ((1 << lg) < n) lg++;
  for (int i = 0; i < n; i++) { int r = 0; for (int b = 0; b < lg; b++) if (i & (1 << b)) r |= 1 << (lg - 1 - b); f->rev[i] = r; }
}
/* inv = 1: trasformata inversa senza dividere per n */
static void fft_run(const Fft *f, float *x, int inv) {
  int n = f->n;
  for (int i = 0; i < n; i++) { int r = f->rev[i]; if (r > i) { float a = x[2 * i], b = x[2 * i + 1]; x[2 * i] = x[2 * r]; x[2 * i + 1] = x[2 * r + 1]; x[2 * r] = a; x[2 * r + 1] = b; } }
  for (int len = 2; len <= n; len <<= 1) {
    int h = len >> 1, st = n / len;
    for (int i = 0; i < n; i += len)
      for (int k = 0; k < h; k++) {
        float wr = f->tw[2 * k * st], wi = f->tw[2 * k * st + 1]; if (inv) wi = -wi;
        float *a = x + 2 * (i + k), *b = x + 2 * (i + k + h);
        float tr = b[0] * wr - b[1] * wi, ti = b[0] * wi + b[1] * wr;
        b[0] = a[0] - tr; b[1] = a[1] - ti; a[0] += tr; a[1] += ti;
      }
  }
}
/* due segnali reali (sinistra, destra) con una FFT sola: X = FFT(l + i r), poi si separano le metà (bin 0..n/2) */
static void fft_split(int n, const float *X, float *L, float *R) {
  for (int k = 0; k <= n / 2; k++) {
    int j = (n - k) & (n - 1);
    float ar = X[2 * k], ai = X[2 * k + 1], br = X[2 * j], bi = -X[2 * j + 1]; /* b = conj(X[n-k]) */
    L[2 * k] = 0.5f * (ar + br); L[2 * k + 1] = 0.5f * (ai + bi);
    float dr = ar - br, di = ai - bi; /* (a - b) / 2i */
    R[2 * k] = 0.5f * di; R[2 * k + 1] = -0.5f * dr;
  }
}
/* da due metà (bin 0..n/2) a uno spettro intero Z = YL + i YR: la sua inversa dà sinistra nella parte reale e destra nell'immaginaria */
static void fft_join(int n, const float *L, const float *R, float *Z) {
  for (int k = 0; k <= n / 2; k++) {
    float lr = L[2 * k], li = L[2 * k + 1], rr = R[2 * k], ri = R[2 * k + 1];
    Z[2 * k] = lr - ri; Z[2 * k + 1] = li + rr;
    if (k > 0 && k < n / 2) { int j = n - k; /* conj(L) + i conj(R) */
      Z[2 * j] = lr + ri; Z[2 * j + 1] = -li + rr; }
  }
}

/* ---------- filtri ---------- */
typedef struct { float b0, b1, b2, a1, a2, z1, z2; } FBq;
static void fbq_set(FBq *q, int hp, float f, float sr) {
  if (f > sr * 0.45f) f = sr * 0.45f;
  if (f < 10) f = 10;
  float w = 2.0f * (float)M_PI * f / sr, al = sinf(w) / (2.0f * 0.7071f), c = cosf(w), a0 = 1.0f + al;
  if (hp) { q->b0 = (1 + c) / 2 / a0; q->b1 = -(1 + c) / a0; q->b2 = (1 + c) / 2 / a0; }
  else { q->b0 = (1 - c) / 2 / a0; q->b1 = (1 - c) / a0; q->b2 = (1 - c) / 2 / a0; }
  q->a1 = -2 * c / a0; q->a2 = (1 - al) / a0;
}
static inline float fbq_run(FBq *q, float x) {
  float y = q->b0 * x + q->z1;
  q->z1 = q->b1 * x - q->a1 * y + q->z2;
  q->z2 = q->b2 * x - q->a2 * y;
  return y;
}

/* ---------- le manopole, come nel laboratorio (0-100) ---------- */
static const double FX_DIV[9] = { .25, .375, 1.0 / 3, .5, .75, 2.0 / 3, 1, 1.5, 2 }; /* 1/16 ... 1/2, in quarti */
static inline double fx_hpD(double v) { return 20 * pow(100, v / 100); }
static inline double fx_lpD(double v) { return 500 * pow(36, v / 100); }
static inline double fx_durR(double v) { return .2 * pow(60, v / 100); }

typedef struct { int t, fb, pp, dirt, wow, hp, lp, rv, ret; } DlyPar;
typedef struct { int k, rev, size, dur, pre, tone, width, gate, hp, ret; } RevPar;
enum { RK_SALA, RK_STANZA, RK_PIASTRA, RK_MOLLA, RK_METALLO };

/* ---------- delay: due linee, filtri e sporco dentro il giro, ping-pong che sfuma nel mono ---------- */
typedef struct {
  float *bl, *br; int len, w;
  FBq hL, lL, hR, lR;
  float T, k, inR, fLL, fLR, fRL, fRR, mk, wd, wd2, toR, ret; /* valori attuali (si avvicinano piano a quelli voluti) */
  float tT, tk, tinR, tfLL, tfLR, tfRL, tfRR, tmk, twd, twd2, ttoR, tret;
  float hpF, lpF; double ph1, ph2;
  float cL, cR; /* uscita del giro (per la ripetizione successiva) */
  float pk;
} Dly;

static void dly_init(Dly *d, float sr) {
  memset(d, 0, sizeof *d);
  d->len = (int)(sr * 4) + 8; d->bl = (float *)calloc((size_t)d->len, sizeof(float)); d->br = (float *)calloc((size_t)d->len, sizeof(float));
  d->T = d->tT = 0.3f; d->k = d->tk = 0.3f; d->mk = d->tmk = 1;
}
static void dly_clear(Dly *d) {
  memset(d->bl, 0, sizeof(float) * (size_t)d->len); memset(d->br, 0, sizeof(float) * (size_t)d->len);
  d->hL.z1 = d->hL.z2 = d->lL.z1 = d->lL.z2 = d->hR.z1 = d->hR.z2 = d->lR.z1 = d->lR.z2 = 0; d->cL = d->cR = 0;
}
/* bpm del Takt; comp = secondi da togliere al tempo (il ritardo del giro, misurato con la prova del clic) */
static void dly_set(Dly *d, const DlyPar *p, double bpm, double comp, float sr) {
  double beat = 60.0 / (bpm > 20 && bpm < 400 ? bpm : 120);
  int ti = p->t < 0 ? 0 : p->t > 8 ? 8 : p->t;
  double T = FX_DIV[ti] * beat - comp; if (T < 0.001) T = 0.001; if (T > 3.5) T = 3.5;
  float w = p->pp / 100.0f, fb = (p->fb < 0 ? 0 : p->fb > 100 ? 100 : p->fb) / 100.0f * 0.95f; /* MAI oltre 0.95 */
  d->tT = (float)T; d->tinR = 1 - w;
  d->tfLL = fb * (1 - w); d->tfLR = w; d->tfRL = fb * w; d->tfRR = fb * (1 - w);
  d->tk = 0.3f + p->dirt / 100.0f * 4; d->tmk = 1 + p->dirt / 100.0f * 0.6f;
  d->twd = p->wow / 100.0f * 0.0045f; d->twd2 = p->wow / 100.0f * 0.0004f;
  d->ttoR = p->rv / 100.0f; d->tret = p->ret / 100.0f * 1.2f;
  float hp = (float)fx_hpD(p->hp), lp = p->lp >= 100 ? 20000.0f : (float)fx_lpD(p->lp);
  if (hp != d->hpF || lp != d->lpF) { d->hpF = hp; d->lpF = lp;
    fbq_set(&d->hL, 1, hp, sr); fbq_set(&d->hR, 1, hp, sr); fbq_set(&d->lL, 0, lp, sr); fbq_set(&d->lR, 0, lp, sr); }
}
static inline float dly_tap(const float *b, int len, int w, float ds) {
  float pos = (float)w - ds; while (pos < 0) pos += (float)len;
  int i0 = (int)pos; float f = pos - (float)i0; int i1 = i0 + 1; if (i1 >= len) i1 -= len;
  return b[i0] + (b[i1] - b[i0]) * f;
}
/* inL/inR = mandata, outL/outR += ritorno, rvL/rvR += quanto va nel riverbero */
static void dly_block(Dly *d, const float *inL, const float *inR, float *outL, float *outR, float *rvL, float *rvR, int n, float sr) {
  const float a = 1.0f - expf(-1.0f / (0.03f * sr)), aT = 1.0f - expf(-1.0f / (0.08f * sr));
  float pk = d->pk;
  for (int i = 0; i < n; i++) {
    d->T += (d->tT - d->T) * aT; d->k += (d->tk - d->k) * a; d->inR += (d->tinR - d->inR) * a;
    d->fLL += (d->tfLL - d->fLL) * a; d->fLR += (d->tfLR - d->fLR) * a; d->fRL += (d->tfRL - d->fRL) * a; d->fRR += (d->tfRR - d->fRR) * a;
    d->mk += (d->tmk - d->mk) * a; d->wd += (d->twd - d->wd) * a; d->wd2 += (d->twd2 - d->wd2) * a; d->toR += (d->ttoR - d->toR) * a; d->ret += (d->tret - d->ret) * a;
    d->ph1 += 0.55 / sr; if (d->ph1 >= 1) d->ph1 -= 1; d->ph2 += 5.3 / sr; if (d->ph2 >= 1) d->ph2 -= 1;
    float T = d->T + d->wd * sinf(2 * (float)M_PI * (float)d->ph1) + d->wd2 * sinf(2 * (float)M_PI * (float)d->ph2);
    float ds = T * sr; if (ds < 1) ds = 1; if (ds > d->len - 4) ds = (float)(d->len - 4);
    /* lettura: le linee, poi taglia bassi, taglia alti e sporco (tanh(kx)/k: guadagno 1 a basso livello) */
    float yl = dly_tap(d->bl, d->len, d->w, ds), yr = dly_tap(d->br, d->len, d->w, ds);
    yl = fbq_run(&d->lL, fbq_run(&d->hL, yl)); yr = fbq_run(&d->lR, fbq_run(&d->hR, yr));
    float k = d->k; yl = tanhf(k * yl) / k; yr = tanhf(k * yr) / k;
    /* ingresso stereo: col ping-pong la destra sfuma e la sinistra prende il mono */
    float m = 0.5f * (inL[i] + inR[i]), w = 1 - d->inR;
    float xl = inL[i] * (1 - w) + m * w, xr = inR[i] * d->inR;
    d->bl[d->w] = xl + d->fLL * yl + d->fRL * yr;
    d->br[d->w] = xr + d->fLR * yl + d->fRR * yr;
    if (++d->w >= d->len) d->w = 0;
    /* il recupero di volume dello sporco è FUORI dal giro */
    float ol = yl * d->mk, orr = yr * d->mk;
    outL[i] += ol * d->ret; outR[i] += orr * d->ret;
    rvL[i] += ol * d->toR; rvR[i] += orr * d->toR;
    float q = fabsf(ol) > fabsf(orr) ? fabsf(ol) : fabsf(orr); if (q > pk) pk = q;
  }
  d->pk = pk;
}

/* ---------- la coda del riverbero (mkIR del laboratorio) ---------- */
typedef struct { float *l, *r; int len; } Ir;
static double fx_seed;
static inline double fx_rnd(void) { fx_seed = fmod(fx_seed * 16807.0, 2147483647.0); return fx_seed / 1073741823.5 - 1; }
/* trim = campioni da togliere all'inizio (dal pre-delay), per compensare il ritardo del giro */
static Ir fx_mkir(const RevPar *r, double SR, int trim) {
  double dur = fx_durR(r->dur), gate = r->gate ? (60 + r->gate * 5.4) / 1000 : 0;
  int pre = (int)lround(r->pre * 2.5 / 1000 * SR);
  int len = (int)ceil(SR * (gate ? gate + .03 : fmin(14, dur * 1.15 + .05)));
  int kind = r->k < 0 ? 0 : r->k > 4 ? 4 : r->k, L = len + pre;
  Ir o; o.len = L; o.l = (float *)calloc((size_t)L, sizeof(float)); o.r = (float *)calloc((size_t)L, sizeof(float));
  double att = .001 + r->size / 100.0 * .06, c0 = .12 + .86 * r->tone / 100.0, dk = (1 - r->tone / 100.0) * 4 / dur;
  double er = kind == RK_STANZA ? 1 : kind == RK_PIASTRA ? 0 : .35;
  fx_seed = 1;
  int refT[10]; double refA[10];
  for (int i = 0; i < 10; i++) {
    double a1 = fx_rnd(); refT[i] = (int)lround(SR * (.004 + (.006 + .07 * r->size / 100.0) * (i + a1 * .5 + .5) / 2));
    double a2 = fx_rnd(); refA[i] = (1 - i / 12.0) * er * (a2 > 0 ? 1 : -1);
  }
  static const double MF[7] = { 523, 787, 1123, 1590, 2211, 2903, 3701 };
  double mw[7], ma[7];
  for (int i = 0; i < 7; i++) { mw[i] = 2 * M_PI * MF[i] * (1.4 - r->size / 100.0 * .8) / SR; ma[i] = .5 / (1 + i * .3); }
  int sp = (int)lround(SR * (.03 + r->size / 100.0 * .02)); if (sp < 1) sp = 1;
  for (int ch = 0; ch < 2; ch++) {
    float *out = ch ? o.r : o.l; double s = 0, s2 = 0; fx_seed = ch ? 7919 : 1;
    for (int i = 0; i < len; i++) {
      double tt = i / SR, c = fmin(1, c0 * exp(-tt * dk)), n = fx_rnd();
      s += (n - s) * c; s2 += (s - s2) * fmin(1, c * 1.5);
      double env = gate ? (tt < gate ? exp(-tt * .7 / gate) : fmax(0, 1 - (tt - gate) / .012) * exp(-.7)) : exp(-6.9 * tt / dur);
      env *= 1 - exp(-tt / att);
      double v = (kind == RK_PIASTRA ? s : s2) * env * 1.6;
      if (kind == RK_METALLO) { double m = 0; for (int q = 0; q < 7; q++) m += sin(mw[q] * i + ch) * ma[q]; v = v * .45 + m * env * .5; }
      if (kind == RK_MOLLA) { double ph = (double)(i % sp) / sp, c2 = sin(2 * M_PI * (3200 * ph - 2600 * ph * ph) * sp / SR * ph) * (1 - ph);
        v = v * .35 + c2 * env * .8 * (1 + .3 * sin(i * .0007)); }
      out[pre + i] = (float)v;
    }
    for (int q = 0; q < 10; q++) if (pre + refT[q] < L) out[pre + refT[q]] += (float)(refA[q] * (ch ? .9 : 1) * 1.2);
  }
  double w = r->width / 100.0;
  for (int i = 0; i < L; i++) o.r[i] = (float)(o.r[i] * w + o.l[i] * (1 - w));
  if (r->rev) for (int ch = 0; ch < 2; ch++) {
    float *x = ch ? o.r : o.l; int n = L - pre;
    float *tmp = (float *)malloc(sizeof(float) * (size_t)(n > 0 ? n : 1));
    for (int i = 0; i < n; i++) tmp[i] = x[pre + n - 1 - i];
    memset(x, 0, sizeof(float) * (size_t)L); memcpy(x, tmp, sizeof(float) * (size_t)n); free(tmp);
  }
  double e = 0; for (int i = 0; i < L; i++) e += (double)o.l[i] * o.l[i] + (double)o.r[i] * o.r[i];
  float k = (float)(.9 / sqrt(e / 2 > 0 ? e / 2 : 1));
  for (int i = 0; i < L; i++) { o.l[i] *= k; o.r[i] *= k; }
  /* compensazione: si toglie l'inizio solo finché è silenzio (pre-delay), mai la coda */
  int lead = 0; while (lead < L && lead < trim && o.l[lead] == 0 && o.r[lead] == 0) lead++;
  if (lead > 0) { memmove(o.l, o.l + lead, sizeof(float) * (size_t)(L - lead)); memmove(o.r, o.r + lead, sizeof(float) * (size_t)(L - lead)); o.len = L - lead; }
  return o;
}
static void ir_free(Ir *o) { free(o->l); free(o->r); o->l = o->r = NULL; o->len = 0; }

/* ---------- convoluzione a due stadi (stereo: sinistra * coda sinistra, destra * coda destra) ---------- */
#define H1B (C1N / 2 + 1)
#define H2B (C2N / 2 + 1)
typedef struct {
  int len, p2;               /* lunghezza della coda, partizioni del secondo stadio */
  float *h1l, *h1r;          /* P1 x H1B complessi */
  float *h2l, *h2r;          /* p2 x H2B complessi */
} Conv;                       /* la parte che non cambia: si prepara fuori dal filo audio */
typedef struct {
  Conv *cv;
  float *x1l, *x1r; int k1;  /* spettri degli ultimi P1 blocchi d'ingresso */
  float in1[2 * FXB];        /* ultimi due blocchi (stereo interleaved per la FFT complessa: re = sinistra, im = destra) */
  float *x2l, *x2r; int k2;  /* spettri degli ultimi p2 blocchi del secondo stadio */
  float *in2;                /* 2 x B2 complessi */
  int n2;                    /* campioni raccolti nel blocco corrente del secondo stadio */
  float *acc2;               /* uscita del secondo stadio, 4 x B2 complessi, per indice di uscita */
  long t;                    /* campioni passati */
  long quiet;                /* campioni di silenzio in ingresso */
  int idle;
  FBq hpl, hpr; float hpF;
  float ret, tret, pk;
} Rev;

static Fft F1, F2; static int fftReady = 0;
static void fx_fft_init(void) { if (fftReady) return; fft_init(&F1, C1N); fft_init(&F2, C2N); fftReady = 1; }

static Conv *conv_make(const Ir *ir) {
  fx_fft_init();
  Conv *c = (Conv *)calloc(1, sizeof(Conv)); c->len = ir->len;
  c->h1l = (float *)calloc((size_t)P1 * H1B * 2, sizeof(float)); c->h1r = (float *)calloc((size_t)P1 * H1B * 2, sizeof(float));
  int rest = ir->len - S1LEN; c->p2 = rest > 0 ? (rest + B2 - 1) / B2 : 0;
  if (c->p2) { c->h2l = (float *)calloc((size_t)c->p2 * H2B * 2, sizeof(float)); c->h2r = (float *)calloc((size_t)c->p2 * H2B * 2, sizeof(float)); }
  float *buf = (float *)malloc(sizeof(float) * 2 * C2N);
  for (int j = 0; j < P1; j++) {
    memset(buf, 0, sizeof(float) * 2 * C1N);
    for (int i = 0; i < FXB; i++) { int s = j * FXB + i; if (s < ir->len) { buf[2 * i] = ir->l[s]; buf[2 * i + 1] = ir->r[s]; } }
    fft_run(&F1, buf, 0); fft_split(C1N, buf, c->h1l + (size_t)j * H1B * 2, c->h1r + (size_t)j * H1B * 2);
  }
  for (int j = 0; j < c->p2; j++) {
    memset(buf, 0, sizeof(float) * 2 * C2N);
    for (int i = 0; i < B2; i++) { int s = S1LEN + j * B2 + i; if (s < ir->len) { buf[2 * i] = ir->l[s]; buf[2 * i + 1] = ir->r[s]; } }
    fft_run(&F2, buf, 0); fft_split(C2N, buf, c->h2l + (size_t)j * H2B * 2, c->h2r + (size_t)j * H2B * 2);
  }
  free(buf); return c;
}
static void conv_free(Conv *c) { if (!c) return; free(c->h1l); free(c->h1r); free(c->h2l); free(c->h2r); free(c); }

static void rev_init(Rev *r) {
  memset(r, 0, sizeof *r);
  r->x1l = (float *)calloc((size_t)P1 * H1B * 2, sizeof(float)); r->x1r = (float *)calloc((size_t)P1 * H1B * 2, sizeof(float));
  r->in2 = (float *)calloc(2 * B2 * 2, sizeof(float)); r->acc2 = (float *)calloc(4 * B2 * 2, sizeof(float));
  r->idle = 1;
}
static void rev_clear(Rev *r) {
  memset(r->x1l, 0, sizeof(float) * P1 * H1B * 2); memset(r->x1r, 0, sizeof(float) * P1 * H1B * 2);
  memset(r->in1, 0, sizeof r->in1); memset(r->in2, 0, sizeof(float) * 2 * B2 * 2); memset(r->acc2, 0, sizeof(float) * 4 * B2 * 2);
  if (r->x2l && r->cv) { memset(r->x2l, 0, sizeof(float) * (size_t)r->cv->p2 * H2B * 2); memset(r->x2r, 0, sizeof(float) * (size_t)r->cv->p2 * H2B * 2); }
  r->n2 = 0; r->k1 = r->k2 = 0; r->hpl.z1 = r->hpl.z2 = r->hpr.z1 = r->hpr.z2 = 0;
}
/* cambia la coda (dal filo audio, fra un blocco e l'altro): la vecchia coda si interrompe come nel laboratorio */
static Conv *rev_swap(Rev *r, Conv *c) {
  Conv *old = r->cv; int need = c ? c->p2 : 0, have = old ? old->p2 : 0;
  if (need > have || !r->x2l) {
    free(r->x2l); free(r->x2r); r->x2l = r->x2r = NULL;
    if (need) { r->x2l = (float *)calloc((size_t)need * H2B * 2, sizeof(float)); r->x2r = (float *)calloc((size_t)need * H2B * 2, sizeof(float)); }
  }
  r->cv = c; rev_clear(r); return old;
}
static void rev_set(Rev *r, const RevPar *p, float sr) {
  r->tret = p->ret / 100.0f; float hp = (float)fx_hpD(p->hp);
  if (hp != r->hpF) { r->hpF = hp; fbq_set(&r->hpl, 1, hp, sr); fbq_set(&r->hpr, 1, hp, sr); }
}
static void cmac(float *Y, const float *X, const float *H, int nb) { /* Y += X * H, nb bin complessi */
  for (int k = 0; k < nb; k++) { float xr = X[2 * k], xi = X[2 * k + 1], hr = H[2 * k], hi = H[2 * k + 1];
    Y[2 * k] += xr * hr - xi * hi; Y[2 * k + 1] += xr * hi + xi * hr; }
}
/* un blocco di FXB campioni: ingresso (mandata), uscita sommata in outL/outR */
static void rev_block(Rev *r, const float *inL, const float *inR, float *outL, float *outR, float sr) {
  const float a = 1.0f - expf(-(float)FXB / (0.03f * sr));
  r->ret += (r->tret - r->ret) * a;
  Conv *c = r->cv; if (!c) return;
  float xl[FXB], xr[FXB], e = 0;
  for (int i = 0; i < FXB; i++) { xl[i] = fbq_run(&r->hpl, inL[i]); xr[i] = fbq_run(&r->hpr, inR[i]); e += fabsf(xl[i]) + fabsf(xr[i]); }
  /* silenzio lungo più della coda: si ferma (non consuma), e riparte pulito */
  if (e < 1e-7f) { r->quiet += FXB; if (r->quiet > c->len + S1LEN + 4 * B2) { if (!r->idle) { rev_clear(r); r->idle = 1; } r->t += FXB; return; } }
  else { r->quiet = 0; if (r->idle) { r->idle = 0; r->t = 0; } }
  /* primo stadio */
  float Z[2 * C1N], Yl[2 * H1B], Yr[2 * H1B];
  /* overlap-save: [blocco precedente | blocco attuale], sinistra nella parte reale e destra nell'immaginaria.
     r->in1 conserva il blocco precedente: sinistra nei primi FXB, destra negli altri FXB */
  for (int i = 0; i < FXB; i++) { Z[2 * i] = r->in1[i]; Z[2 * i + 1] = r->in1[FXB + i]; Z[2 * (FXB + i)] = xl[i]; Z[2 * (FXB + i) + 1] = xr[i]; }
  for (int i = 0; i < FXB; i++) { r->in1[i] = xl[i]; r->in1[FXB + i] = xr[i]; }
  fft_run(&F1, Z, 0);
  r->k1 = (r->k1 + P1 - 1) % P1;
  fft_split(C1N, Z, r->x1l + (size_t)r->k1 * H1B * 2, r->x1r + (size_t)r->k1 * H1B * 2);
  memset(Yl, 0, sizeof Yl); memset(Yr, 0, sizeof Yr);
  for (int j = 0; j < P1; j++) { int s = (r->k1 + j) % P1;
    cmac(Yl, r->x1l + (size_t)s * H1B * 2, c->h1l + (size_t)j * H1B * 2, H1B);
    cmac(Yr, r->x1r + (size_t)s * H1B * 2, c->h1r + (size_t)j * H1B * 2, H1B); }
  fft_join(C1N, Yl, Yr, Z); fft_run(&F1, Z, 1);
  /* l'uscita di questo blocco: seconda metà (overlap-save) + secondo stadio già pronto per questi indici */
  float g = r->ret / C1N, pk = r->pk;
  long t0 = r->t;
  for (int i = 0; i < FXB; i++) {
    long ti = t0 + i; int ai = (int)(ti % (4 * B2));
    float yl = Z[2 * (FXB + i)] * g + r->acc2[2 * ai] * r->ret, yr = Z[2 * (FXB + i) + 1] * g + r->acc2[2 * ai + 1] * r->ret;
    r->acc2[2 * ai] = r->acc2[2 * ai + 1] = 0;
    outL[i] += yl; outR[i] += yr; float q = fabsf(yl) > fabsf(yr) ? fabsf(yl) : fabsf(yr); if (q > pk) pk = q;
  }
  r->pk = pk;
  /* secondo stadio: raccoglie B2 campioni, poi calcola la parte lunga della coda (serve fra B2 campioni) */
  if (c->p2) {
    for (int i = 0; i < FXB; i++) { r->in2[2 * (B2 + r->n2 + i)] = xl[i]; r->in2[2 * (B2 + r->n2 + i) + 1] = xr[i]; }
    r->n2 += FXB;
    if (r->n2 >= B2) {
      r->n2 = 0;
      float *W = (float *)malloc(sizeof(float) * 2 * C2N), *Al = (float *)calloc(2 * H2B, sizeof(float)), *Ar = (float *)calloc(2 * H2B, sizeof(float));
      memcpy(W, r->in2, sizeof(float) * 2 * C2N);
      memmove(r->in2, r->in2 + 2 * B2, sizeof(float) * 2 * B2);
      fft_run(&F2, W, 0);
      r->k2 = (r->k2 + c->p2 - 1) % c->p2;
      fft_split(C2N, W, r->x2l + (size_t)r->k2 * H2B * 2, r->x2r + (size_t)r->k2 * H2B * 2);
      for (int j = 0; j < c->p2; j++) { int s = (r->k2 + j) % c->p2;
        cmac(Al, r->x2l + (size_t)s * H2B * 2, c->h2l + (size_t)j * H2B * 2, H2B);
        cmac(Ar, r->x2r + (size_t)s * H2B * 2, c->h2r + (size_t)j * H2B * 2, H2B); }
      fft_join(C2N, Al, Ar, W); fft_run(&F2, W, 1);
      /* il blocco q appena finito copre gli ingressi [tq, tq+B2): la sua parte lunga cade a [tq+S1LEN, tq+S1LEN+B2) */
      long tq = r->t + FXB - B2;
      for (int i = 0; i < B2; i++) { int ai = (int)((tq + S1LEN + i) % (4 * B2));
        r->acc2[2 * ai] += W[2 * (B2 + i)] / C2N; r->acc2[2 * ai + 1] += W[2 * (B2 + i) + 1] / C2N; }
      free(W); free(Al); free(Ar);
    }
  }
  r->t += FXB;
}

/* ---------- tutto insieme ---------- */
typedef struct {
  float sr; double bpm, comp; int clean; float vol, lim;
  Dly d[ND]; Rev r[NR];
  DlyPar dp[ND]; RevPar rp[NR];
  float pkOut;
} Fx;

static void fx_init(Fx *f, float sr) {
  memset(f, 0, sizeof *f); f->sr = sr; f->bpm = 120; f->vol = 1; f->lim = 1;
  for (int i = 0; i < ND; i++) { dly_init(&f->d[i], sr); f->dp[i] = (DlyPar){ 4, 45, 100, 0, 0, 25, 75, 0, 80 }; dly_set(&f->d[i], &f->dp[i], f->bpm, 0, sr); }
  for (int i = 0; i < NR; i++) { rev_init(&f->r[i]); f->rp[i] = (RevPar){ 0, 0, 60, 55, 6, 45, 100, 0, 20, 80 }; rev_set(&f->r[i], &f->rp[i], sr); }
}
static void fx_clear(Fx *f) { for (int i = 0; i < ND; i++) dly_clear(&f->d[i]); for (int i = 0; i < NR; i++) rev_clear(&f->r[i]); }
/* in[b][0|1][FXB] = mandate (0-3 delay, 4-7 riverberi); out = ritorno stereo */
static void fx_block(Fx *f, float in[NBUS][2][FXB], float *outL, float *outR) {
  float rvl[NR][FXB], rvr[NR][FXB];
  for (int i = 0; i < NR; i++) { memcpy(rvl[i], in[ND + i][0], sizeof(float) * FXB); memcpy(rvr[i], in[ND + i][1], sizeof(float) * FXB); }
  memset(outL, 0, sizeof(float) * FXB); memset(outR, 0, sizeof(float) * FXB);
  for (int i = 0; i < ND; i++) dly_block(&f->d[i], in[i][0], in[i][1], outL, outR, rvl[i], rvr[i], FXB, f->sr);
  for (int i = 0; i < NR; i++) rev_block(&f->r[i], rvl[i], rvr[i], outL, outR, f->sr);
  /* guardia: un numero rotto rifà tutto da zero; limitatore morbido sul ritorno */
  int bad = 0; for (int i = 0; i < FXB; i++) if (!isfinite(outL[i]) || !isfinite(outR[i])) bad = 1;
  if (bad) { fx_clear(f); memset(outL, 0, sizeof(float) * FXB); memset(outR, 0, sizeof(float) * FXB); }
  const float rel = 1.0f - expf(-1.0f / (0.15f * f->sr));
  float pk = f->pkOut;
  for (int i = 0; i < FXB; i++) {
    float l = outL[i] * f->vol, r = outR[i] * f->vol, a = fabsf(l) > fabsf(r) ? fabsf(l) : fabsf(r);
    float want = a * f->lim > 0.5f ? 0.5f / a : 1.0f; /* oltre -6 dB scende subito, poi risale piano */
    if (want < f->lim) f->lim = want; else f->lim += (1.0f - f->lim) * rel;
    l *= f->lim; r *= f->lim;
    if (f->clean) l = r = 0;
    outL[i] = tanhf(l * 1.5f) / 1.5f; outR[i] = tanhf(r * 1.5f) / 1.5f;
    if (a > pk) pk = a;
  }
  f->pkOut = pk;
}
#endif
