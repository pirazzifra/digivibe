/* Registratore di Digi Mac (21/12): il Main e le tracce di Takt e Tone dalle schede Overbridge, in WAV a 32 bit float.
   Il formato scelto da Fra (WAV, AIFF, FLAC, ALAC, MP3, AAC) lo fa dopo convert.js, a registrazione finita.
   Uso: registra [--first 2]
   Comandi su stdin:
     rec SUM STEMS TK TN PERCORSO   comincia (SUM 1 = Takt e Tone sommati in un file; STEMS 1 = anche le 16 tracce di ogni macchina;
                                    TK/TN = quali macchine; PERCORSO senza estensione)
     stop · quit
   Righe JSON su stdout: rinfo (schede), rlv (livelli e tempo, 15 al secondo), rrec (partita), rend (finita, con i file), rstatus. */
#include "cadev.h"
#include <unistd.h>
#include <pthread.h>
#include <stdatomic.h>
#include "fxring.h"
#include "recmac.h"

enum { TK, TN, SUM };
#define BLK 8192
#define PRE 0.15 /* secondi tenuti da prima del via */
static const char *NM[2] = { "TAKT", "TONE" };
static int firstCh = 2, has[2], master;
static AudioDeviceID cdev[2];
static double crate[2] = { 48000, 48000 };
static Rec R[3];                     /* Takt, Tone (Main + 16 tracce), somma */
static MRing toneRing;               /* il Tone verso l'orologio del Takt, per la somma */
static float *dl; static int dlN, dlW; /* il Takt aspetta quanto l'anello del Tone, così restano a tempo */
static volatile float pk[2];
static atomic_llong lastCb[2];
static atomic_int recOn, wantStop, quitting;
static int recSum;
static char recBase[1100];
static int stems, use[2];
static pthread_mutex_t om = PTHREAD_MUTEX_INITIALIZER, rm = PTHREAD_MUTEX_INITIALIZER; /* righe su stdout; apertura e chiusura dei file */

static void say(const char *s) { pthread_mutex_lock(&om); fputs(s, stdout); fputc('\n', stdout); fflush(stdout); pthread_mutex_unlock(&om); }
static void rstatus(const char *msg) { char m[1400], l[1500]; jstr(m, sizeof m, msg); snprintf(l, sizeof l, "{\"type\":\"rstatus\",\"msg\":\"%s\"}", m); say(l); }

static OSStatus cardProc(AudioObjectID dev, const AudioTimeStamp *now, const AudioBufferList *in, const AudioTimeStamp *inT,
                         AudioBufferList *out, const AudioTimeStamp *outT, void *ctx) {
  (void)dev; (void)now; (void)inT; (void)outT;
  if (out) for (UInt32 b = 0; b < out->mNumberBuffers; b++) if (out->mBuffers[b].mData) memset(out->mBuffers[b].mData, 0, out->mBuffers[b].mDataByteSize);
  if (!in) return 0;
  int m = (int)(intptr_t)ctx; Chans c; chans_of(in, &c); if (!c.frames || c.nch < 2) return 0;
  int fr = c.frames > BLK ? BLK : (int)c.frames;
  static float mb[2][BLK * 2]; float *x = mb[m], p = pk[m];
  for (int i = 0; i < fr; i++) for (int k = 0; k < 2; k++) { float v = c.base[k][(size_t)i * c.stride[k]], a = fabsf(v); x[2 * i + k] = v; if (a > p) p = a; }
  pk[m] = p;
  { Rq *q = &R[m].q; /* sempre, anche da fermo: così la registrazione parte da un attimo prima (PRE) e non taglia il primo colpo */
    if (rq_room(q, fr)) {
      for (int i = 0; i < fr; i++) { float *d = rq_at(q, q->w + i); d[0] = x[2 * i]; d[1] = x[2 * i + 1];
        for (int t = 0; t < 32; t++) { int ch = firstCh + t; d[2 + t] = ch < c.nch ? c.base[ch][(size_t)i * c.stride[ch]] : 0; } }
      rq_commit(q, fr); } }
  /* la somma: il Takt ritardato quanto l'anello + il Tone portato sul suo orologio */
  if (has[TK] && has[TN]) {
    if (m == TN) mr_write(&toneRing, x, fr);
    else {
      for (int i = 0; i < fr; i++) { float *d = dl + 2 * dlW; float a = d[0], b = d[1]; d[0] = x[2 * i]; d[1] = x[2 * i + 1]; x[2 * i] = a; x[2 * i + 1] = b; if (++dlW >= dlN) dlW = 0; }
      mr_read(&toneRing, x, fr, crate[TN] / crate[TK], 1);
      { Rq *q = &R[SUM].q; if (rq_room(q, fr)) { for (int i = 0; i < fr; i++) memcpy(rq_at(q, q->w + i), x + 2 * i, 8); rq_commit(q, fr); } }
    }
  }
  atomic_store(&lastCb[m], now_ms());
  return 0;
}

static void finish(const char *why);
static int openOne(Rec *r, int p, const char *suffix, int rate) {
  char f[1200]; snprintf(f, sizeof f, "%s%s.wav", recBase, suffix);
  if (wav_open(&r->w[p], f, rate)) return 1;
  char m[1300]; snprintf(m, sizeof m, "non riesco a scrivere %s", f); rstatus(m); return 0;
}
/* da fermo si tiene solo l'ultimo pezzetto */
static void trim(void) { for (int m = 0; m < 3; m++) { long over = rq_avail(&R[m].q) - (long)(crate[m == TN ? TN : TK] * PRE); if (over > 0) rq_done(&R[m].q, over); } }
static void begin(int sum, int st, int tk, int tn, const char *path) {
  if (atomic_load(&recOn)) return;
  use[TK] = tk && has[TK]; use[TN] = tn && has[TN]; stems = st; recSum = sum && use[TK] && use[TN];
  if (!use[TK] && !use[TN]) { rstatus("nessuna delle macchine scelte è collegata con Overbridge"); say("{\"type\":\"rend\",\"files\":[],\"sec\":0}"); return; }
  snprintf(recBase, sizeof recBase, "%s", path);
  int good = 1, two = use[TK] && use[TN]; char s[40];
  pthread_mutex_lock(&rm);
  if (recSum) good &= openOne(&R[SUM], 0, "", (int)crate[TK]);
  for (int m = 0; m < 2 && good; m++) { if (!use[m]) continue;
    if (!recSum) { snprintf(s, sizeof s, two ? " %s" : "", NM[m]); good &= openOne(&R[m], 0, s, (int)crate[m]); }
    if (stems) for (int t = 0; t < 16 && good; t++) { snprintf(s, sizeof s, " %s T%02d", NM[m], t + 1); good &= openOne(&R[m], 1 + t, s, (int)crate[m]); } }
  trim(); for (int m = 0; m < 3; m++) R[m].q.lost = 0;
  atomic_store(&wantStop, 0); if (good) atomic_store(&recOn, 1);
  pthread_mutex_unlock(&rm);
  if (!good) { finish("errore"); return; }
  say("{\"type\":\"rrec\"}");
}
/* chiude i file e dice quali sono; le tracce rimaste mute si cancellano */
static void finish(const char *why) {
  atomic_store(&recOn, 0); usleep(60000); /* l'ultimo blocco audio */
  static char l[60000]; size_t n = 0; double sec = 0; int first = 1, err = 0; long lost = 0;
  pthread_mutex_lock(&rm);
  n += (size_t)snprintf(l + n, sizeof l - n, "{\"type\":\"rend\",\"files\":[");
  for (int m = 0; m < 3; m++) { rec_drain(&R[m]); if (m < 2 ? use[m] : recSum) lost += R[m].q.lost;
    for (int p = 0; p < RPAIRS; p++) { Wav *w = &R[m].w[p]; if (!w->f) continue; wav_close(w); err |= w->err;
      if (w->fr / (double)w->rate > sec) sec = w->fr / (double)w->rate;
      if (!w->fr || (p && w->pk < 0.0005f)) { unlink(w->path); continue; }
      char j[1250]; jstr(j, sizeof j, w->path);
      n += (size_t)snprintf(l + n, sizeof l - n, "%s{\"p\":\"%s\",\"pk\":%.5f,\"clip\":%ld,\"stem\":%d}", first ? "" : ",", j, w->pk, w->clip, p > 0); first = 0; } }
  pthread_mutex_unlock(&rm);
  snprintf(l + n, sizeof l - n, "],\"sec\":%.2f,\"lost\":%ld,\"err\":%d,\"why\":\"%s\"}", sec, lost, err, why); say(l);
}

static void *cmdThread(void *arg) {
  (void)arg; char line[1400];
  while (fgets(line, sizeof line, stdin)) {
    line[strcspn(line, "\r\n")] = 0;
    int a, b, c, d, k = 0;
    if (!strncmp(line, "rec ", 4) && sscanf(line + 4, "%d %d %d %d %n", &a, &b, &c, &d, &k) == 4 && line[4 + k]) begin(a, b, c, d, line + 4 + k);
    else if (!strcmp(line, "stop")) atomic_store(&wantStop, 1);
    else if (!strcmp(line, "quit")) break;
  }
  atomic_store(&quitting, 1); /* anche se l'app si è chiusa: i file si finiscono lo stesso */
  return NULL;
}

int main(int argc, char **argv) {
  for (int i = 1; i + 1 < argc; i++) if (!strcmp(argv[i], "--first")) firstCh = atoi(argv[++i]);
  long long lastSt = 0, found = 0; pthread_t th;
  int started = 0;
  for (;;) {
    cdev[TK] = find_ob("Digitakt", firstCh + 32); cdev[TN] = find_ob("Digitone", firstCh + 32);
    if (cdev[TK] || cdev[TN]) { if (!found) found = now_ms(); if ((cdev[TK] && cdev[TN]) || now_ms() - found > 1500) break; }
    else if (now_ms() - lastSt > 5000) { rstatus("nessuna scheda Overbridge: apri Overbridge e collega Takt o Tone"); lastSt = now_ms(); }
    usleep(200000);
    if (getppid() == 1) return 0; /* l'app non c'è più */
  }
  for (int m = 0; m < 2; m++) { has[m] = cdev[m] != 0; if (has[m]) crate[m] = dev_rate(cdev[m]); rq_init(&R[m].q, 34, has[m] ? (long)(crate[m] * 4) : 8); }
  master = has[TK] ? TK : TN; rq_init(&R[SUM].q, 2, (long)(crate[TK] * 4));
  int lat = (int)(crate[TK] * 0.02); mr_init(&toneRing, 2, lat); dlN = lat; dl = (float *)calloc((size_t)dlN * 2, sizeof(float));
  for (int m = 1; m >= 0; m--) if (has[m]) {
    atomic_store(&lastCb[m], now_ms());
    int e = ca_start(cdev[m], cardProc, (void *)(intptr_t)m);
    if (e) { rstatus(e == 1 ? "impossibile aprire la scheda Overbridge" : "impossibile avviare la scheda Overbridge (permesso Microfono?)"); has[m] = 0; } else started++; }
  if (!started) return 4;
  char l[300]; snprintf(l, sizeof l, "{\"type\":\"rinfo\",\"tk\":%d,\"tn\":%d,\"rate\":%d}", has[TK], has[TN], (int)crate[master]); say(l);
  pthread_create(&th, NULL, cmdThread, NULL);

  long long t0 = 0; int k = 0;
  for (;;) {
    usleep(66000); k++;
    int ws = atomic_exchange(&wantStop, 0), on = atomic_load(&recOn); double sec = 0;
    if (!on) { pthread_mutex_lock(&rm); if (!atomic_load(&recOn)) trim(); pthread_mutex_unlock(&rm); }
    else {
      int err = 0, full = 0;
      pthread_mutex_lock(&rm);
      for (int m = 0; m < 3; m++) { rec_drain(&R[m]);
        for (int p = 0; p < RPAIRS; p++) { Wav *w = &R[m].w[p]; if (!w->f) continue; if (k % 15 == 0) wav_head(w); err |= w->err; if (w->fr * 8 > WAV_MAX) full = 1; if (w->fr / (double)w->rate > sec) sec = w->fr / (double)w->rate; } }
      pthread_mutex_unlock(&rm);
      if (err) { rstatus("errore di scrittura: il disco è pieno?"); finish("disco"); }
      else if (full) finish("limite");
      else if (ws) finish("stop");
    }
    if (atomic_load(&quitting)) { if (atomic_load(&recOn)) finish("chiusa"); return 0; }
    float a = pk[TK], b = pk[TN]; pk[TK] = pk[TN] = 0;
    snprintf(l, sizeof l, "{\"type\":\"rlv\",\"tk\":%.4f,\"tn\":%.4f,\"on\":%d,\"sec\":%.2f}", a, b, atomic_load(&recOn), sec); say(l);
    long long n = now_ms(); if (!t0) t0 = n;
    for (int m = 0; m < 2; m++) if (has[m] && n - atomic_load(&lastCb[m]) > 3000) {
      if (atomic_load(&recOn)) finish("scheda");
      rstatus("la scheda Overbridge non manda più dati"); return 2; }
  }
}
