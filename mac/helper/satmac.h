/* Saturatore del Mac (21/12): insert su una traccia di Takt o Tone. Puro C, si prova su Linux con test_sat.c.
   4 saturatori (S1-S4), ognuno con curva, spinta, carattere, bassi puliti, taglia alti, "segue il colpo", miscela, uscita.
   La curva lavora a 4 volte la frequenza (due raddoppi con filtri a mezza banda a fase minima: ritardo sotto il millisecondo),
   così le armoniche alte non tornano indietro come fischi. Ogni traccia ha il suo stato: due tracce sullo stesso
   saturatore non si sporcano a vicenda. */
#ifndef SATMAC_H
#define SATMAC_H
#include <math.h>
#include <string.h>

#define NS 4
enum { SC_MORBIDA, SC_DURA, SC_VALVOLA, SC_NASTRO, SC_FUZZ, SC_PIEGA, SC_OTTAVA, SC_BIT, NSC };
/* c curva, dr spinta, ch carattere, lo bassi puliti, lp taglia alti, dy segue il colpo, mix miscela (0-100), out uscita in dB, eq volume uguale */
typedef struct { int c, dr, ch, lo, lp, dy, mix, out, eq; } SatPar;

/* mezza banda: due catene di passa-tutto da 6 (coefficienti "12° ordine ripido", circa 100 dB fuori banda) */
#define HBN 6
static const float HBA[HBN] = { 0.036681502163648017f, 0.2746317593794541f, 0.56109896978791948f, 0.769741833862266f, 0.8922608180038789f, 0.962094548378084f };
static const float HBB[HBN] = { 0.13654762463195771f, 0.42313861743656667f, 0.6775400499741616f, 0.839889624849638f, 0.9315419599631839f, 0.9878163707328971f };
typedef struct { float xa[HBN], ya[HBN], xb[HBN], yb[HBN]; } Hb;
static inline float hb_chain(const float *c, float *xz, float *yz, float x) {
  for (int i = 0; i < HBN; i++) { float y = xz[i] + c[i] * (x - yz[i]); xz[i] = x; yz[i] = y; x = y; }
  return x;
}
static inline void hb_up(Hb *h, float x, float *o) { o[0] = hb_chain(HBA, h->xa, h->ya, x); o[1] = hb_chain(HBB, h->xb, h->yb, x); }
static inline float hb_dn(Hb *h, float x0, float x1) { return 0.5f * (hb_chain(HBA, h->xa, h->ya, x1) + hb_chain(HBB, h->xb, h->yb, x0)); }

typedef struct { Hb u1, u2, d1, d2; float l1, l2, pe, de, t1, t2, dcx, dcy, m, hold; int hn; } SatCh;
typedef struct {
  SatCh c[2];
  float k, a, mix, out, lo, lp, dy; /* valori attuali */
  float env, ein, eout, g;          /* inviluppo del colpo, energie e guadagno del volume uguale */
  int on;
} SatTr;

static void sat_clear(SatTr *s) { memset(s, 0, sizeof *s); s->g = 1; }

/* la curva: u = segnale già spinto, a = carattere 0..1 */
static inline float sat_curve(int c, float u, float a, SatCh *q, float dr, float aPe, float aDe) {
  switch (c) {
    case SC_DURA: { float n = -(1 - 0.75f * a); return u > 1 ? 1 : u < n ? n : u; }              /* carattere = quanto è storta */
    case SC_VALVOLA: { float b = 1.3f * a; return tanhf(u + b) - tanhf(b); }                     /* armoniche pari */
    case SC_NASTRO: { q->pe += (u - q->pe) * aPe; float y = tanhf(u + 2.5f * a * (u - q->pe));   /* gli acuti saturano prima e si scuriscono */
      q->de += (y - q->de) * aDe; return q->de; }
    case SC_FUZZ: { float t = 0.7f * a, v = u > t ? u - t : u < -t ? u + t : 0; return tanhf(5 * v); } /* pila scarica: le code si sfrangiano */
    case SC_PIEGA: { float b = 1.3f * a; return sinf(1.5707963f * u + b) - sinf(b); }            /* l'onda si ripiega */
    case SC_OTTAVA: return tanhf(u * (1 - a) + 1.6f * fabsf(u) * a);                             /* raddrizza: ottava sopra */
    case SC_BIT: { if (q->hn <= 0) { float st = exp2f(11.0f - 10.0f * dr); q->hold = floorf(u * st + 0.5f) / st; q->hn = 4 * (1 + (int)(a * a * 40)); } q->hn--; return q->hold; }
    default: return (1 - a) * u / (1 + fabsf(u)) * 1.25f + a * tanhf(u);                         /* da rotonda a piena */
  }
}

/* n campioni: ingresso l/r (col loro passo), uscita stereo interleaved. byp = 1: passa pulito */
static void sat_block(SatTr *s, const SatPar *p, const float *l, int sl, const float *r, int sr2, float *o, int n, float sr, int byp) {
  float dr = p->dr / 100.0f, db = 42 * dr;
  float tk = p->c == SC_BIT ? 1 + 3 * dr : powf(10, db / 20), ta = p->ch / 100.0f, tm = byp ? 0 : p->mix / 100.0f, to = byp ? 1 : powf(10, p->out / 20.0f);
  float SR = sr * 4;
  float tlo = p->lo <= 0 ? 0 : 1 - expf(-6.2831853f * 40 * powf(10, p->lo / 100.0f) / SR), lpf = p->lp >= 100 ? 1 : 1 - expf(-6.2831853f * 500 * powf(36, p->lp / 100.0f) / SR), td = p->dy / 100.0f;
  if (!s->on) { s->k = tk; s->a = ta; s->mix = tm; s->out = to; s->lo = tlo; s->lp = lpf; s->dy = td; s->g = 1; s->on = 1; }
  const float z = 1 - expf(-1 / (0.02f * sr)), att = 1 - expf(-1 / (0.001f * sr)), rel = 1 - expf(-1 / (0.09f * sr)), ze = 1 - expf(-1 / (0.25f * sr)), zg = 1 - expf(-1 / (0.05f * sr));
  const float aPe = 1 - expf(-6.2831853f * 2500 / SR), aDe = 1 - expf(-6.2831853f * (18000 - 11000 * ta) / SR), dc = 1 - 6.2831853f * 8 / sr, zm = 1 - expf(-6.2831853f * 8 / SR);
  for (int i = 0; i < n; i++) {
    float in[2] = { l[(size_t)i * sl], r[(size_t)i * sr2] };
    s->k += (tk - s->k) * z; s->a += (ta - s->a) * z; s->mix += (tm - s->mix) * z; s->out += (to - s->out) * z; s->lo += (tlo - s->lo) * z; s->lp += (lpf - s->lp) * z; s->dy += (td - s->dy) * z;
    float pk = fabsf(in[0]) > fabsf(in[1]) ? fabsf(in[0]) : fabsf(in[1]); s->env += (pk - s->env) * (pk > s->env ? att : rel);
    float e = s->env * 4; if (e > 1) e = 1;                               /* da -12 dB in su la spinta è piena */
    float k = 1 + (s->k - 1) * (1 - s->dy + s->dy * e * e), nrm = p->c == SC_BIT ? 1 / k : 1 / sqrtf(k), ei = 0, eo = 0;
    for (int c = 0; c < 2; c++) {
      SatCh *q = &s->c[c]; float a2[2], a4[4], w[4];
      hb_up(&q->u1, in[c], a2); hb_up(&q->u2, a2[0], a4); hb_up(&q->u2, a2[1], a4 + 2);
      for (int j = 0; j < 4; j++) {
        float x = a4[j]; q->l1 += (x - q->l1) * s->lo; q->l2 += (q->l1 - q->l2) * s->lo;
        float lo = s->lo > 1e-7f ? 2 * q->l1 - q->l2 : 0, /* sopra il taglio resta (1 - passa basso)^2: 12 dB per ottava, e la somma torna pulita */
              y = sat_curve(p->c, k * (x - lo), s->a, q, dr, aPe, aDe) * nrm;
        q->t1 += (y - q->t1) * s->lp; q->t2 += (q->t1 - q->t2) * s->lp; y = lo + q->t2;
        ei += x * x; q->m += (y - q->m) * zm; eo += (y - q->m) * (y - q->m); /* senza la continua */
        w[j] = x + (y * s->g - x) * s->mix;
      }
      float b0 = hb_dn(&q->d2, w[0], w[1]), b1 = hb_dn(&q->d2, w[2], w[3]), y = hb_dn(&q->d1, b0, b1);
      float h = y - q->dcx + dc * q->dcy; q->dcx = y; q->dcy = fabsf(h) < 1e-20f ? 0 : h;
      o[2 * i + c] = h * s->out;
    }
    s->ein += (ei - s->ein) * ze; s->eout += (eo - s->eout) * ze;
    float g = s->g; if (!p->eq) g = 1; else if (s->ein > 1e-7f && s->eout > 1e-9f) { g = sqrtf(s->ein / s->eout); if (g > 4) g = 4; if (g < 0.03f) g = 0.03f; }
    s->g += (g - s->g) * zg;
  }
  for (int i = 0; i < 2 * n; i++) if (!isfinite(o[i])) { sat_clear(s); memset(o, 0, sizeof(float) * 2 * (size_t)n); break; }
}
#endif
