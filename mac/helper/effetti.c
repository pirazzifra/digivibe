/* Effetti del Mac di Digi Mac (19/12; saturatori dal 21/12): delay e riverberi di mandata, saturatori in insert, sull'audio vero di Takt e Tone.
   Ingresso: le schede Overbridge di Digitakt e Digitone (42 ingressi: ch 1-2 Main, poi tracce 1-16 in stereo da ch 3-4).
   Ogni traccia manda a 4 delay e 4 riverberi (fxmac.h, gli stessi del LABORATORIO). Il ritorno esce dall'USB del Takt
   (Overbridge, così si sente nelle cuffie del Takt), e/o dalle casse del Mac, e/o dall'USB del Tone.
   Uso: effetti [--out-mac 0] [--out-tk 1] [--out-tn 0] [--first 2]
   Comandi su stdin, una riga per comando:
     d I t fb pp dirt wow hp lp rv ret            delay I (0-3), valori 0-100 come nel laboratorio (t = 0-8)
     r I k rev size dur pre tone width gate hp ret riverbero I (0-3)
     s M T B G        mandata della macchina M (0 Takt, 1 Tone), traccia T (0-15), verso B (0-3 delay, 4-7 riverberi), G 0..1
     a I c dr ch lo lp dy mix out eq             saturatore I (0-3), vedi satmac.h
     i M T S G        insert: la traccia T della macchina M passa dal saturatore S (-1 = nessuno) e torna, a volume G,
                      sull'USB della sua stessa macchina, nello stesso giro audio (senza anelli: il ritardo è solo quello della scheda)
     bpm X · lat MS (ritardo del giro, si toglie a delay e pre-delay) · vol X · clean 0|1 · reset · pair N (-1 = tutte) · click · quit
   Righe JSON su stdout: {"type":"xinfo",...} all'avvio, {"type":"xlv",...} 15 volte al secondo,
   {"type":"xclick",...} e {"type":"xclickend",...} dalla prova del giro, {"type":"xstatus","msg":".."} se qualcosa non va. */
#include "cadev.h"
#include <unistd.h>
#include <pthread.h>
#include <stdatomic.h>
#include "fxmac.h"
#include "fxring.h"
#include "satmac.h"

#define BLK 8192
enum { TK, TN };
enum { O_MAC, O_TK, O_TN, NOUT };

static int firstCh = 2;
static AudioDeviceID cdev[2];
static int has[2], master = TK;
static double crate[2] = { 48000, 48000 }, outRate[NOUT];
static int outOn[NOUT] = { 0, 1, 0 }, outCh[NOUT];
static AudioDeviceID odev[NOUT];
static MRing otherRing, fifo, outRing[NOUT];
static atomic_llong lastCb, masterIdx;
static atomic_int outPair = -1;

/* parametri: li scrive il filo dei comandi, li legge il filo degli effetti */
static pthread_mutex_t pm = PTHREAD_MUTEX_INITIALIZER;
static DlyPar dpar[ND]; static RevPar rpar[NR];
static atomic_int rVer[NR];
static volatile double bpm = 120, latMs = 0;
static volatile float vol = 1; static volatile int clean = 0, doReset = 0;
static volatile float sendT[2][16][NBUS];   /* quanto manda ogni traccia (voluto) */
static float sendC[2][16][NBUS];            /* attuale, si muove piano dentro il filo audio */
static _Atomic(Conv *) pend[NR];            /* code nuove pronte da montare */
static _Atomic(Conv *) trash[NR];           /* code vecchie da buttare */
static Fx FX;
static volatile float busPk[NBUS];

/* saturatori: insert per traccia, lavorati dentro la funzione audio della loro scheda */
static pthread_mutex_t sm = PTHREAD_MUTEX_INITIALIZER;
static SatPar spar[NS];
static atomic_int insS[2][16];              /* saturatore della traccia, -1 = nessuno */
static volatile float insG[2][16];          /* volume del ritorno (il LEV che il Mac tiene al posto della macchina) */
static volatile float satIn[NS], satOut[NS];
static int insOut[2];                       /* quella scheda ha uscite USB */

/* prova del giro */
static atomic_int clkReq, clkArm;
static atomic_llong clkEmit, clkDet;
static volatile float clkThr = 0.05f, mainFloor = 0;
static atomic_int clkRunning;

static void xstatus(const char *msg) { char m[300]; jstr(m, sizeof m, msg); printf("{\"type\":\"xstatus\",\"msg\":\"%s\"}\n", m); fflush(stdout); }

/* ---------- fili audio ---------- */
/* le tracce col saturatore: si lavorano qui, escono subito sull'USB della stessa scheda e prendono il posto della traccia
   pulita anche nelle mandate. Entrata e uscita sfumano lungo un blocco. */
static void inserts(int m, Chans *c, AudioBufferList *out, UInt32 fr) {
  static SatTr st[2][16]; static float wet[2][16][BLK * 2], sum[2][BLK * 2], gC[2][16], fC[2][16];
  static int cur[2][16]; static SatPar pp[2][NS]; static int init[2];
  if (!init[m]) { init[m] = 1; for (int t = 0; t < 16; t++) { sat_clear(&st[m][t]); cur[m][t] = -1; } }
  if (pthread_mutex_trylock(&sm) == 0) { memcpy(pp[m], spar, sizeof spar); pthread_mutex_unlock(&sm); }
  int any = 0;
  for (int t = 0; t < 16; t++) {
    int want = insOut[m] ? atomic_load(&insS[m][t]) : -1, l = firstCh + 2 * t, r = l + 1; if (r >= c->nch) break;
    if (want >= 0) cur[m][t] = want;
    if (cur[m][t] < 0) continue;
    if (!any) { memset(sum[m], 0, sizeof(float) * fr * 2); any = 1; }
    int s = cur[m][t]; float *w = wet[m][t], pi = satIn[s], po = satOut[s];
    const float *xl = c->base[l], *xr = c->base[r]; int sl = c->stride[l], sr = c->stride[r];
    sat_block(&st[m][t], &pp[m][s], xl, sl, xr, sr, w, (int)fr, (float)crate[m], clean);
    float g1 = want >= 0 ? insG[m][t] : 0, f1 = want >= 0 ? 1 : 0, g = gC[m][t], f = fC[m][t], dg = (g1 - g) / (float)fr, df = (f1 - f) / (float)fr;
    for (UInt32 i = 0; i < fr; i++) {
      g += dg; f += df; float a = xl[(size_t)i * sl], b = xr[(size_t)i * sr], q = fabsf(a) > fabsf(b) ? fabsf(a) : fabsf(b); if (q > pi) pi = q;
      float wl = w[2 * i], wr = w[2 * i + 1]; q = fabsf(wl) > fabsf(wr) ? fabsf(wl) : fabsf(wr); if (q > po) po = q;
      sum[m][2 * i] += g * wl; sum[m][2 * i + 1] += g * wr;
      w[2 * i] = a + (wl - a) * f; w[2 * i + 1] = b + (wr - b) * f;
    }
    satIn[s] = pi; satOut[s] = po; gC[m][t] = g1; fC[m][t] = f1;
    c->base[l] = w; c->base[r] = w + 1; c->stride[l] = c->stride[r] = 2;
    if (want < 0) { cur[m][t] = -1; sat_clear(&st[m][t]); }
  }
  if (!any || !out) return;
  int pair = atomic_load(&outPair), ch = 0;
  for (UInt32 b = 0; b < out->mNumberBuffers; b++) {
    AudioBuffer *ab = &out->mBuffers[b]; int n = (int)ab->mNumberChannels; if (n < 1 || !ab->mData) continue;
    UInt32 of = ab->mDataByteSize / (UInt32)(sizeof(float) * n); if (of > fr) of = fr;
    for (int k = 0; k < n; k++, ch++) if (pair < 0 || ch / 2 == pair)
      for (UInt32 i = 0; i < of; i++) { float v = sum[m][2 * i + (ch & 1)]; ((float *)ab->mData)[(size_t)i * n + k] = v > 1 ? 1 : v < -1 ? -1 : v; }
  }
}

/* ogni scheda somma le sue tracce nelle 8 mandate stereo; quella principale aggiunge l'altra e passa tutto agli effetti */
static OSStatus cardProc(AudioObjectID dev, const AudioTimeStamp *now, const AudioBufferList *in, const AudioTimeStamp *inT,
                         AudioBufferList *out, const AudioTimeStamp *outT, void *ctx) {
  (void)dev; (void)now; (void)inT; (void)outT;
  if (out) for (UInt32 b = 0; b < out->mNumberBuffers; b++) if (out->mBuffers[b].mData) memset(out->mBuffers[b].mData, 0, out->mBuffers[b].mDataByteSize);
  if (!in) return 0;
  int m = (int)(intptr_t)ctx;
  Chans c; chans_of(in, &c); if (!c.frames) return 0;
  UInt32 fr = c.frames > BLK ? BLK : c.frames;
  inserts(m, &c, out, fr);
  static float mixb[2][BLK * 2 * NBUS];
  float *mx = mixb[m]; memset(mx, 0, sizeof(float) * fr * 2 * NBUS);
  /* le mandate si muovono in modo lineare lungo il blocco */
  for (int t = 0; t < 16; t++) {
    int l = firstCh + 2 * t, r = l + 1; if (r >= c.nch) break;
    for (int b = 0; b < NBUS; b++) {
      float g0 = sendC[m][t][b], g1 = sendT[m][t][b]; if (g0 == 0 && g1 == 0) continue;
      float dg = (g1 - g0) / (float)fr, g = g0;
      for (UInt32 i = 0; i < fr; i++) { g += dg; mx[(i * NBUS + b) * 2] += g * c.base[l][(size_t)i * c.stride[l]]; mx[(i * NBUS + b) * 2 + 1] += g * c.base[r][(size_t)i * c.stride[r]]; }
      sendC[m][t][b] = g1;
    }
  }
  if (m != master) { mr_write(&otherRing, mx, (int)fr); return 0; }
  if (has[1 - m]) mr_read(&otherRing, mx, (int)fr, crate[1 - m] / crate[m], 1);
  for (UInt32 i = 0; i < fr; i++) for (int b = 0; b < NBUS; b++) { float a = fabsf(mx[(i * NBUS + b) * 2]); if (a > busPk[b]) busPk[b] = a; }
  long long idx = atomic_load(&masterIdx);
  mr_write(&fifo, mx, (int)fr);
  /* prova del giro: il clic torna nel Main (ch 1-2) di questa scheda? */
  if (c.nch >= 2) {
    float fl = mainFloor; const float dec = 1.0f - 1.0f / (float)crate[m];
    int arm = atomic_load(&clkArm); long long em = atomic_load(&clkEmit);
    for (UInt32 i = 0; i < fr; i++) {
      float a = fabsf(c.base[0][(size_t)i * c.stride[0]]), b = fabsf(c.base[1][(size_t)i * c.stride[1]]); if (b > a) a = b;
      if (arm && idx + (long long)i >= em && a > clkThr) { atomic_store(&clkDet, idx + (long long)i); atomic_store(&clkArm, 0); arm = 0; }
      if (!arm) fl = a > fl ? a : fl * dec;
    }
    mainFloor = fl;
  }
  atomic_store(&masterIdx, idx + (long long)fr);
  atomic_store(&lastCb, now_ms());
  return 0;
}

static OSStatus outProc(AudioObjectID dev, const AudioTimeStamp *now, const AudioBufferList *in, const AudioTimeStamp *inT,
                        AudioBufferList *out, const AudioTimeStamp *outT, void *ctx) {
  (void)dev; (void)now; (void)in; (void)inT; (void)outT;
  if (!out) return 0;
  int o = (int)(intptr_t)ctx;
  UInt32 frames = 0;
  for (UInt32 b = 0; b < out->mNumberBuffers; b++) {
    AudioBuffer *ab = &out->mBuffers[b]; int n = (int)ab->mNumberChannels;
    if (ab->mData) memset(ab->mData, 0, ab->mDataByteSize);
    if (n > 0 && ab->mData) { UInt32 fr = ab->mDataByteSize / (UInt32)(sizeof(float) * n); if (!frames || fr < frames) frames = fr; }
  }
  if (!frames) return 0;
  static float tmp[NOUT][BLK * 2];
  if (frames > BLK) frames = BLK;
  mr_read(&outRing[o], tmp[o], (int)frames, crate[master] / outRate[o], 0);
  /* Mac: canali 1-2. Overbridge: la coppia scelta (dalla prova del giro), o tutte finché non si sa quale arriva all'USB IN */
  int pair = o == O_MAC ? 0 : atomic_load(&outPair), ch = 0;
  for (UInt32 b = 0; b < out->mNumberBuffers; b++) {
    AudioBuffer *ab = &out->mBuffers[b]; int n = (int)ab->mNumberChannels; if (n < 1 || !ab->mData) continue;
    float *d = (float *)ab->mData;
    for (int k = 0; k < n; k++, ch++) {
      int p = ch / 2, side = ch & 1;
      if (o == O_MAC ? ch > 1 : (pair >= 0 && p != pair)) continue;
      for (UInt32 i = 0; i < frames; i++) d[(size_t)i * n + k] = tmp[o][i * 2 + side];
    }
  }
  return 0;
}

/* ---------- il filo degli effetti: blocchi da FXB, mai dentro una funzione audio ---------- */
static void *fxThread(void *arg) {
  (void)arg;
  static float buf[FXB * 2 * NBUS], IN[NBUS][2][FXB], oL[FXB], oR[FXB], ob[FXB * 2];
  DlyPar dp[ND]; RevPar rp[NR];
  memcpy(dp, dpar, sizeof dp); memcpy(rp, rpar, sizeof rp);
  for (;;) {
    if (pthread_mutex_trylock(&pm) == 0) { memcpy(dp, dpar, sizeof dp); memcpy(rp, rpar, sizeof rp); pthread_mutex_unlock(&pm); }
    double comp = latMs / 1000.0;
    for (int i = 0; i < ND; i++) dly_set(&FX.d[i], &dp[i], bpm, comp, FX.sr);
    for (int i = 0; i < NR; i++) {
      rev_set(&FX.r[i], &rp[i], FX.sr);
      Conv *c = atomic_exchange(&pend[i], NULL);
      if (c) { Conv *old = rev_swap(&FX.r[i], c); Conv *t = atomic_exchange(&trash[i], old); if (t) conv_free(t); /* raro: due cambi di fila */ }
    }
    FX.vol = vol; FX.clean = clean;
    if (doReset) { doReset = 0; fx_clear(&FX); }
    int n = 0;
    while (mr_avail(&fifo) >= FXB && n < 64) {
      long long at = fifo.rx; /* indice (nella scheda principale) del primo campione di questo blocco */
      mr_take(&fifo, buf, FXB);
      for (int i = 0; i < FXB; i++) for (int b = 0; b < NBUS; b++) { IN[b][0][i] = buf[(i * NBUS + b) * 2]; IN[b][1][i] = buf[(i * NBUS + b) * 2 + 1]; }
      fx_block(&FX, IN, oL, oR);
      for (int i = 0; i < FXB; i++) { ob[2 * i] = oL[i]; ob[2 * i + 1] = oR[i]; }
      if (atomic_load(&clkReq)) { /* clic di 1 ms a 2 kHz, a metà volume, nel punto che corrisponde a questo ingresso */
        atomic_store(&clkReq, 0);
        int L = (int)(FX.sr / 1000); if (L > FXB) L = FXB;
        for (int i = 0; i < L; i++) { float w = 0.5f - 0.5f * cosf(2 * (float)M_PI * i / L), v = 0.5f * w * sinf(2 * (float)M_PI * 2000 * i / FX.sr); ob[2 * i] += v; ob[2 * i + 1] += v; }
        atomic_store(&clkEmit, at); atomic_store(&clkDet, -1); atomic_store(&clkArm, 1);
      }
      for (int o = 0; o < NOUT; o++) if (outOn[o]) mr_write(&outRing[o], ob, FXB);
      n++;
    }
    if (!n) usleep(1000);
  }
  return NULL;
}

/* le code dei riverberi si preparano qui (una coda lunga col METALLO chiede qualche decimo di secondo) */
static void *irThread(void *arg) {
  (void)arg; int built[NR]; double lat[NR];
  for (int i = 0; i < NR; i++) { built[i] = -1; lat[i] = -1; }
  for (;;) {
    for (int i = 0; i < NR; i++) {
      Conv *t = atomic_exchange(&trash[i], NULL); if (t) conv_free(t);
      int v = atomic_load(&rVer[i]); double l = latMs;
      if (v == built[i] && l == lat[i]) continue;
      RevPar r; pthread_mutex_lock(&pm); r = rpar[i]; pthread_mutex_unlock(&pm);
      Ir ir = fx_mkir(&r, FX.sr, (int)(l / 1000.0 * FX.sr));
      Conv *c = conv_make(&ir); ir_free(&ir);
      Conv *old = atomic_exchange(&pend[i], c); if (old) conv_free(old); /* non ancora montata: la sostituisce */
      built[i] = v; lat[i] = l;
    }
    usleep(20000);
  }
  return NULL;
}

/* prova del giro: per ogni coppia di uscite USB del Takt, un clic; se torna nel Main del Takt, quanto ci mette */
static void *clickThread(void *arg) {
  (void)arg;
  int pairs = outCh[O_TK] / 2, best = -1; double bestMs = 0; int was = atomic_load(&outPair);
  if (!outOn[O_TK] || master != TK || pairs < 1) {
    xstatus("prova del giro: serve il Takt collegato con Overbridge e l'uscita verso il Takt accesa");
    printf("{\"type\":\"xclickend\",\"pair\":-1,\"ms\":-1}\n"); fflush(stdout); atomic_store(&clkRunning, 0); return NULL;
  }
  int savedClean = clean; clean = 1; /* durante la prova si sente solo il clic */
  usleep(300000);
  for (int p = 0; p < pairs && p < 8; p++) {
    atomic_store(&outPair, p); usleep(250000);
    float fl = mainFloor; clkThr = fl * 4 > 0.02f ? fl * 4 : 0.02f;
    atomic_store(&clkDet, -1); atomic_store(&clkReq, 1);
    long long t0 = now_ms(), det = -1;
    while (now_ms() - t0 < 700) { det = atomic_load(&clkDet); if (det >= 0) break; usleep(2000); }
    atomic_store(&clkArm, 0);
    double ms = det >= 0 ? (double)(det - atomic_load(&clkEmit)) / crate[master] * 1000.0 : -1;
    printf("{\"type\":\"xclick\",\"pair\":%d,\"ms\":%.1f,\"floor\":%.4f}\n", p, ms, fl); fflush(stdout);
    if (ms >= 0 && best < 0) { best = p; bestMs = ms; }
    usleep(150000);
  }
  atomic_store(&outPair, best >= 0 ? best : was);
  clean = savedClean;
  printf("{\"type\":\"xclickend\",\"pair\":%d,\"ms\":%.1f}\n", best, best >= 0 ? bestMs : -1.0); fflush(stdout);
  atomic_store(&clkRunning, 0);
  return NULL;
}

/* ---------- comandi ---------- */
static void *cmdThread(void *arg) {
  (void)arg; char line[512];
  while (fgets(line, sizeof line, stdin)) {
    char k[32] = ""; if (sscanf(line, "%31s", k) != 1) continue;
    const char *rest = line + strlen(k);
    if (!strcmp(k, "quit")) exit(0);
    if (!strcmp(k, "d")) { int a[10]; if (sscanf(rest, "%d %d %d %d %d %d %d %d %d %d", a, a + 1, a + 2, a + 3, a + 4, a + 5, a + 6, a + 7, a + 8, a + 9) == 10 && a[0] >= 0 && a[0] < ND) {
        pthread_mutex_lock(&pm); dpar[a[0]] = (DlyPar){ a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9] }; pthread_mutex_unlock(&pm); } continue; }
    if (!strcmp(k, "r")) { int a[11]; if (sscanf(rest, "%d %d %d %d %d %d %d %d %d %d %d", a, a + 1, a + 2, a + 3, a + 4, a + 5, a + 6, a + 7, a + 8, a + 9, a + 10) == 11 && a[0] >= 0 && a[0] < NR) {
        pthread_mutex_lock(&pm); RevPar o = rpar[a[0]], n = { a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9], a[10] }; rpar[a[0]] = n; pthread_mutex_unlock(&pm);
        /* solo il ritorno e il taglia bassi non cambiano la coda */
        o.hp = n.hp; o.ret = n.ret; if (memcmp(&o, &n, sizeof o)) atomic_fetch_add(&rVer[a[0]], 1); } continue; }
    if (!strcmp(k, "s")) { int m, t, b; float g; if (sscanf(rest, "%d %d %d %f", &m, &t, &b, &g) == 4 && m >= 0 && m < 2 && t >= 0 && t < 16 && b >= 0 && b < NBUS) {
        sendT[m][t][b] = g < 0 ? 0 : g > 1.5f ? 1.5f : g; } continue; }
    if (!strcmp(k, "a")) { int a[10]; if (sscanf(rest, "%d %d %d %d %d %d %d %d %d %d", a, a + 1, a + 2, a + 3, a + 4, a + 5, a + 6, a + 7, a + 8, a + 9) == 10 && a[0] >= 0 && a[0] < NS) {
        pthread_mutex_lock(&sm); spar[a[0]] = (SatPar){ a[1], a[2], a[3], a[4], a[5], a[6], a[7], a[8], a[9] }; pthread_mutex_unlock(&sm); } continue; }
    if (!strcmp(k, "i")) { int m, t, s; float g; if (sscanf(rest, "%d %d %d %f", &m, &t, &s, &g) == 4 && m >= 0 && m < 2 && t >= 0 && t < 16 && s < NS) {
        insG[m][t] = g < 0 ? 0 : g > 2 ? 2 : g; atomic_store(&insS[m][t], s < 0 ? -1 : s); } continue; }
    if (!strcmp(k, "reset")) { doReset = 1; continue; }
    if (!strcmp(k, "click")) { if (!atomic_exchange(&clkRunning, 1)) { pthread_t th; pthread_create(&th, NULL, clickThread, NULL); pthread_detach(th); } continue; }
    float v = 0; if (sscanf(rest, "%f", &v) != 1) continue;
    if (!strcmp(k, "bpm")) { if (v > 20 && v < 400) bpm = v; }
    else if (!strcmp(k, "lat")) latMs = v < 0 ? 0 : v > 500 ? 500 : v;
    else if (!strcmp(k, "vol")) vol = v < 0 ? 0 : v > 4 ? 4 : v;
    else if (!strcmp(k, "clean")) clean = v > 0;
    else if (!strcmp(k, "pair")) atomic_store(&outPair, (int)v);
  }
  exit(0); /* l'app si è chiusa */
  return NULL;
}

static int start_io(AudioDeviceID d, AudioDeviceIOProc proc, void *ctx, const char *what) {
  char m[200]; int e = ca_start(d, proc, ctx);
  if (e) { snprintf(m, sizeof m, e == 1 ? "impossibile aprire %s" : "impossibile avviare %s (permesso Microfono?)", what); xstatus(m); }
  return !e;
}

int main(int argc, char **argv) {
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--out-mac") && i + 1 < argc) outOn[O_MAC] = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--out-tk") && i + 1 < argc) outOn[O_TK] = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--out-tn") && i + 1 < argc) outOn[O_TN] = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--first") && i + 1 < argc) firstCh = atoi(argv[++i]);
  }
  setvbuf(stdout, NULL, _IOLBF, 0);
  for (int i = 0; i < ND; i++) dpar[i] = (DlyPar){ 4, 45, 100, 0, 0, 25, 75, 0, 80 };
  for (int i = 0; i < NR; i++) rpar[i] = (RevPar){ 0, 0, 60, 55, 6, 45, 100, 0, 20, 80 };
  for (int i = 0; i < NS; i++) spar[i] = (SatPar){ 0, 40, 50, 0, 100, 0, 100, 0, 1 };
  for (int m = 0; m < 2; m++) for (int t = 0; t < 16; t++) atomic_store(&insS[m][t], -1);
  pthread_t th; pthread_create(&th, NULL, cmdThread, NULL);

  /* aspetta almeno una delle due schede, poi un attimo anche l'altra */
  long long lastSt = 0, found = 0;
  for (;;) {
    cdev[TK] = find_ob("Digitakt", firstCh + 32); cdev[TN] = find_ob("Digitone", firstCh + 32);
    if (cdev[TK] || cdev[TN]) { if (!found) found = now_ms(); if ((cdev[TK] && cdev[TN]) || now_ms() - found > 2000) break; }
    else if (now_ms() - lastSt > 5000) { xstatus("nessuna scheda Overbridge: apri Overbridge e collega Takt o Tone"); lastSt = now_ms(); }
    usleep(250000);
  }
  for (int m = 0; m < 2; m++) { has[m] = cdev[m] != 0; if (has[m]) { crate[m] = dev_rate(cdev[m]); insOut[m] = dev_channels(cdev[m], kAudioObjectPropertyScopeOutput) >= 2; } }
  master = has[TK] ? TK : TN;
  fx_init(&FX, (float)crate[master]);
  mr_init(&otherRing, 2 * NBUS, (int)(crate[master] * 0.012));
  mr_init(&fifo, 2 * NBUS, 0);

  odev[O_MAC] = outOn[O_MAC] ? default_dev(kAudioHardwarePropertyDefaultOutputDevice) : 0;
  odev[O_TK] = outOn[O_TK] ? cdev[TK] : 0;
  odev[O_TN] = outOn[O_TN] ? cdev[TN] : 0;
  for (int o = 0; o < NOUT; o++) {
    if (!outOn[o]) continue;
    outCh[o] = odev[o] ? dev_channels(odev[o], kAudioObjectPropertyScopeOutput) : 0;
    if (outCh[o] < 2) { outOn[o] = 0; xstatus(o == O_MAC ? "uscita del Mac non trovata" : o == O_TK ? "uscita USB del Takt non trovata (Overbridge)" : "uscita USB del Tone non trovata (Overbridge)"); continue; }
    outRate[o] = dev_rate(odev[o]);
    mr_init(&outRing[o], 2, (int)(crate[master] * 0.012));
  }

  pthread_t tf, ti; pthread_create(&ti, NULL, irThread, NULL); pthread_create(&tf, NULL, fxThread, NULL);
  atomic_store(&lastCb, now_ms());
  for (int o = 0; o < NOUT; o++) if (outOn[o]) start_io(odev[o], outProc, (void *)(intptr_t)o, "l'uscita");
  if (has[1 - master]) start_io(cdev[1 - master], cardProc, (void *)(intptr_t)(1 - master), "la seconda scheda Overbridge");
  if (!start_io(cdev[master], cardProc, (void *)(intptr_t)master, "la scheda Overbridge")) return 4;
  char on[256] = "", jo[256]; if (outOn[O_MAC]) dev_name(odev[O_MAC], on, sizeof on); jstr(jo, sizeof jo, on);
  printf("{\"type\":\"xinfo\",\"tk\":%d,\"tn\":%d,\"master\":\"%s\",\"rate\":%d,\"mac\":\"%s\",\"outTk\":%d,\"outTn\":%d,\"tkch\":%d,\"tnch\":%d,\"insTk\":%d,\"insTn\":%d}\n",
         has[TK], has[TN], master == TK ? "tk" : "tn", (int)crate[master], jo, outOn[O_TK], outOn[O_TN], outCh[O_TK], outCh[O_TN], insOut[TK], insOut[TN]);
  fflush(stdout);

  for (;;) {
    usleep(66000);
    char line[600]; int n = snprintf(line, sizeof line, "{\"type\":\"xlv\",\"in\":[");
    for (int b = 0; b < NBUS; b++) { float a = busPk[b]; busPk[b] = 0; n += snprintf(line + n, sizeof line - n, b ? ",%.3f" : "%.3f", a > 1 ? 1.0 : a); }
    n += snprintf(line + n, sizeof line - n, "],\"d\":[");
    for (int i = 0; i < ND; i++) { float a = FX.d[i].pk; FX.d[i].pk = 0; n += snprintf(line + n, sizeof line - n, i ? ",%.3f" : "%.3f", a > 1 ? 1.0 : a); }
    n += snprintf(line + n, sizeof line - n, "],\"r\":[");
    for (int i = 0; i < NR; i++) { float a = FX.r[i].pk; FX.r[i].pk = 0; n += snprintf(line + n, sizeof line - n, i ? ",%.3f" : "%.3f", a > 1 ? 1.0 : a); }
    n += snprintf(line + n, sizeof line - n, "],\"s\":[");
    for (int i = 0; i < 2 * NS; i++) { volatile float *q = i < NS ? &satIn[i] : &satOut[i - NS]; float a = *q; *q = 0; n += snprintf(line + n, sizeof line - n, i ? ",%.3f" : "%.3f", a > 1 ? 1.0 : a); }
    float o = FX.pkOut; FX.pkOut = 0;
    snprintf(line + n, sizeof line - n, "],\"o\":%.3f,\"pair\":%d}\n", o > 1 ? 1.0 : o, atomic_load(&outPair));
    fputs(line, stdout); fflush(stdout);
    if (now_ms() - atomic_load(&lastCb) > 3000) { xstatus("la scheda Overbridge non manda più dati"); return 2; }
  }
}
