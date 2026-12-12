/* Vocoder di Digi Mac (12/12).
   Voce: microfono del Mac, DualSense col cavo o un altro ingresso. Portante: le tracce vere del Tone (o del Takt) dalla scheda Overbridge
   (42 ingressi: ch 1-2 Main, poi tracce 1-16 in stereo da ch 3-4). Uscita: casse/cuffie del Mac e/o le uscite USB di Overbridge
   (canali 1-2) verso Takt o Tone, per ricampionare.
   Uso: vocoder --car Digitone|Digitakt --mic mac|ds|PARTE_DEL_NOME [--out-mac 1] [--out-tk 0] [--out-tn 0] [--list]
   Comandi su stdin, una riga per comando: trk 0 2 · bands 24 · atk 5 · rel 60 · shift 0 · cons 0.4 · mix 0.85 · vol 0.5 ·
   gate -48 · play 1 · frz 0 · x 1 · y 1 · quit
   Righe JSON su stdout: {"type":"vinfo",...} all'avvio, {"type":"voc","mic":..,"m":[..],"c":[..]} 20 volte al secondo,
   {"type":"vstatus","msg":".."} se qualcosa non va. */
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <time.h>
#include <pthread.h>
#include <stdatomic.h>
#include "voc.h"

#define MAXCH 128
#define BLK 8192

static VocPar P = { .bands = 24, .atkMs = 5, .relMs = 60, .shift = 0, .cons = 0.4f, .mix = 0.85f, .vol = 0.5f,
                    .gateDb = -48, .play = 0, .freeze = 0, .x = 1, .y = 1, .ver = 1 };
static Voc V;
static volatile uint32_t trkMask = 1; /* tracce della portante (bit 0 = traccia 1) */
static int firstCh = 2;
static double carRate = 48000, micRate = 48000;
static VRing micRing;
enum { O_MAC, O_TK, O_TN, NOUT };
static VRing outRing[NOUT];
static double outRate[NOUT];
static int outOn[NOUT];
static atomic_llong lastCar;
static float carBuf[BLK], micBuf[BLK], outBuf[BLK];

static long long now_ms(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static void jstr(char *dst, size_t n, const char *s) { /* nome per JSON: niente virgolette né barre */
  size_t j = 0; for (; *s && j + 1 < n; s++) dst[j++] = (*s == '"' || *s == '\\' || (unsigned char)*s < 32) ? ' ' : *s; dst[j] = 0;
}
static void vstatus(const char *msg) { char m[300]; jstr(m, sizeof m, msg); printf("{\"type\":\"vstatus\",\"msg\":\"%s\"}\n", m); fflush(stdout); }

/* ---------- schede audio ---------- */
static int dev_channels(AudioDeviceID d, AudioObjectPropertyScope sc) {
  AudioObjectPropertyAddress a = { kAudioDevicePropertyStreamConfiguration, sc, 0 };
  UInt32 sz = 0;
  if (AudioObjectGetPropertyDataSize(d, &a, 0, NULL, &sz) != noErr || sz == 0) return 0;
  AudioBufferList *bl = (AudioBufferList *)malloc(sz); int n = 0;
  if (AudioObjectGetPropertyData(d, &a, 0, NULL, &sz, bl) == noErr)
    for (UInt32 i = 0; i < bl->mNumberBuffers; i++) n += (int)bl->mBuffers[i].mNumberChannels;
  free(bl); return n;
}
static void dev_name(AudioDeviceID d, char *buf, size_t len) {
  buf[0] = 0;
  AudioObjectPropertyAddress a = { kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, 0 };
  CFStringRef s = NULL; UInt32 sz = sizeof(s);
  if (AudioObjectGetPropertyData(d, &a, 0, NULL, &sz, &s) == noErr && s) { CFStringGetCString(s, buf, (CFIndex)len, kCFStringEncodingUTF8); CFRelease(s); }
}
static double dev_rate(AudioDeviceID d) {
  AudioObjectPropertyAddress ra = { kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, 0 };
  Float64 sr = 0; UInt32 sz = sizeof(sr);
  if (AudioObjectGetPropertyData(d, &ra, 0, NULL, &sz, &sr) == noErr && sr > 8000) return sr;
  return 48000;
}
static int all_devices(AudioDeviceID **ids) {
  AudioObjectPropertyAddress a = { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, 0 };
  UInt32 sz = 0;
  if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, NULL, &sz) != noErr || !sz) return 0;
  *ids = (AudioDeviceID *)malloc(sz);
  if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, &sz, *ids) != noErr) { free(*ids); *ids = NULL; return 0; }
  return (int)(sz / sizeof(AudioDeviceID));
}
static AudioDeviceID default_dev(AudioObjectPropertySelector sel) {
  AudioObjectPropertyAddress a = { sel, kAudioObjectPropertyScopeGlobal, 0 };
  AudioDeviceID d = 0; UInt32 sz = sizeof(d);
  if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, &sz, &d) != noErr) return 0;
  return d;
}
/* scheda Overbridge: nome con "Digitakt" o "Digitone" e almeno 34 ingressi */
static AudioDeviceID find_ob(const char *part) {
  AudioDeviceID *ids = NULL, f = 0; int n = all_devices(&ids);
  for (int i = 0; i < n && !f; i++) { char nm[256]; dev_name(ids[i], nm, sizeof nm);
    if (strcasestr(nm, part) && dev_channels(ids[i], kAudioObjectPropertyScopeInput) >= firstCh + 32) f = ids[i]; }
  free(ids); return f;
}
static int is_ob(const char *nm) { return strcasestr(nm, "Digitakt") || strcasestr(nm, "Digitone") || strcasestr(nm, "Overbridge"); }
/* microfono: mac = quello interno del Mac, ds = DualSense col cavo, altrimenti parte del nome */
static AudioDeviceID find_mic(const char *mode) {
  AudioDeviceID *ids = NULL, f = 0; int n = all_devices(&ids);
  const char *mac[] = { "MacBook", "Microfono", "Microphone", "Built-in", "iMac", "Studio Display", NULL };
  for (int i = 0; i < n && !f; i++) {
    int ch = dev_channels(ids[i], kAudioObjectPropertyScopeInput); if (ch < 1 || ch > 16) continue;
    char nm[256]; dev_name(ids[i], nm, sizeof nm); if (is_ob(nm)) continue;
    if (!strcmp(mode, "ds")) { if (strcasestr(nm, "DualSense") || strcasestr(nm, "Wireless Controller")) f = ids[i]; }
    else if (!strcmp(mode, "mac")) { for (int k = 0; mac[k]; k++) if (strcasestr(nm, mac[k])) { f = ids[i]; break; } }
    else if (strcasestr(nm, mode)) f = ids[i];
  }
  free(ids);
  if (!f && !strcmp(mode, "mac")) { AudioDeviceID d = default_dev(kAudioHardwarePropertyDefaultInputDevice); char nm[256]; dev_name(d, nm, sizeof nm); if (d && !is_ob(nm)) f = d; }
  return f;
}
static void list_mics(void) {
  AudioDeviceID *ids = NULL; int n = all_devices(&ids), first = 1;
  printf("{\"type\":\"vmics\",\"l\":[");
  for (int i = 0; i < n; i++) {
    int ch = dev_channels(ids[i], kAudioObjectPropertyScopeInput); if (ch < 1 || ch > 16) continue;
    char nm[256], js[256]; dev_name(ids[i], nm, sizeof nm); if (is_ob(nm)) continue;
    jstr(js, sizeof js, nm); printf(first ? "\"%s\"" : ",\"%s\"", js); first = 0;
  }
  printf("]}\n"); fflush(stdout); free(ids);
}

/* ---------- fili audio ---------- */
typedef struct { const float *base[MAXCH]; int stride[MAXCH]; int nch; UInt32 frames; } Chans;
static void chans_of(const AudioBufferList *l, Chans *c) {
  c->nch = 0; c->frames = 0;
  for (UInt32 b = 0; b < l->mNumberBuffers && c->nch < MAXCH; b++) {
    const AudioBuffer *ab = &l->mBuffers[b]; int n = (int)ab->mNumberChannels; if (n < 1 || !ab->mData) continue;
    UInt32 fr = ab->mDataByteSize / (UInt32)(sizeof(float) * n);
    if (!c->frames || fr < c->frames) c->frames = fr;
    for (int k = 0; k < n && c->nch < MAXCH; k++) { c->base[c->nch] = (const float *)ab->mData + k; c->stride[c->nch] = n; c->nch++; }
  }
}

static OSStatus micProc(AudioObjectID dev, const AudioTimeStamp *now, const AudioBufferList *in, const AudioTimeStamp *inT,
                        AudioBufferList *out, const AudioTimeStamp *outT, void *ctx) {
  (void)dev; (void)now; (void)inT; (void)out; (void)outT; (void)ctx;
  if (!in) return 0;
  Chans c; chans_of(in, &c); if (!c.frames || !c.nch) return 0;
  float tmp[1024];
  for (UInt32 i0 = 0; i0 < c.frames; i0 += 1024) {
    UInt32 n = c.frames - i0 < 1024 ? c.frames - i0 : 1024;
    for (UInt32 i = 0; i < n; i++) { float s = 0; for (int k = 0; k < c.nch; k++) s += c.base[k][(size_t)(i0 + i) * c.stride[k]]; tmp[i] = s / (float)c.nch; }
    vr_write(&micRing, tmp, (int)n);
  }
  return 0;
}

static OSStatus carProc(AudioObjectID dev, const AudioTimeStamp *now, const AudioBufferList *in, const AudioTimeStamp *inT,
                        AudioBufferList *out, const AudioTimeStamp *outT, void *ctx) {
  (void)dev; (void)now; (void)inT; (void)out; (void)outT; (void)ctx;
  if (!in) return 0;
  Chans c; chans_of(in, &c); if (!c.frames) return 0;
  UInt32 fr = c.frames > BLK ? BLK : c.frames;
  uint32_t mk = trkMask;
  for (UInt32 i = 0; i < fr; i++) {
    float s = 0;
    for (int t = 0; t < 16; t++) if (mk & (1u << t)) {
      int l = firstCh + 2 * t, r = l + 1;
      if (r < c.nch) s += 0.5f * (c.base[l][(size_t)i * c.stride[l]] + c.base[r][(size_t)i * c.stride[r]]);
    }
    carBuf[i] = s;
  }
  vr_read(&micRing, micBuf, (int)fr, micRate / carRate);
  voc_block(&V, &P, micBuf, carBuf, outBuf, (int)fr);
  for (int o = 0; o < NOUT; o++) if (outOn[o]) vr_write(&outRing[o], outBuf, (int)fr);
  atomic_store(&lastCar, now_ms());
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
  static float tmp[NOUT][BLK];
  if (frames > BLK) frames = BLK;
  vr_read(&outRing[o], tmp[o], (int)frames, carRate / outRate[o]);
  /* Mac: primi due canali (sinistra e destra). Overbridge: tutte le uscite, perché non sappiamo ancora quale coppia
     arriva all'USB IN della macchina (12/12: con 1-2 il Takt non sentiva niente) */
  int done = 0, lim = o == O_MAC ? 2 : MAXCH;
  for (UInt32 b = 0; b < out->mNumberBuffers && done < lim; b++) {
    AudioBuffer *ab = &out->mBuffers[b]; int n = (int)ab->mNumberChannels; if (n < 1 || !ab->mData) continue;
    float *d = (float *)ab->mData;
    for (int k = 0; k < n && done < lim; k++, done++) for (UInt32 i = 0; i < frames; i++) d[(size_t)i * n + k] = tmp[o][i];
  }
  return 0;
}

/* ---------- comandi ---------- */
static void *cmdThread(void *arg) {
  (void)arg; char line[512];
  while (fgets(line, sizeof line, stdin)) {
    char k[32] = ""; float v = 0;
    if (sscanf(line, "%31s", k) != 1) continue;
    const char *rest = line + strlen(k);
    if (!strcmp(k, "quit")) exit(0);
    if (!strcmp(k, "trk")) { uint32_t m = 0; int t, off = 0, used; while (sscanf(rest + off, "%d%n", &t, &used) == 1) { if (t >= 0 && t < 16) m |= 1u << t; off += used; } trkMask = m; continue; }
    if (sscanf(rest, "%f", &v) != 1) continue;
    if (!strcmp(k, "bands")) { P.bands = (int)v; P.ver++; }
    else if (!strcmp(k, "shift")) { P.shift = v; P.ver++; }
    else if (!strcmp(k, "atk")) { P.atkMs = v; }
    else if (!strcmp(k, "rel")) { P.relMs = v; }
    else if (!strcmp(k, "cons")) P.cons = v;
    else if (!strcmp(k, "mix")) P.mix = v;
    else if (!strcmp(k, "vol")) P.vol = v;
    else if (!strcmp(k, "gate")) P.gateDb = v;
    else if (!strcmp(k, "play")) P.play = v > 0;
    else if (!strcmp(k, "frz")) P.freeze = v > 0;
    else if (!strcmp(k, "x")) P.x = v;
    else if (!strcmp(k, "y")) P.y = v;
  }
  exit(0); /* l'app si è chiusa */
  return NULL;
}

static int start_io(AudioDeviceID d, AudioDeviceIOProc proc, void *ctx, const char *what) {
  AudioDeviceIOProcID pid = NULL;
  if (AudioDeviceCreateIOProcID(d, proc, ctx, &pid) != noErr) { char m[200]; snprintf(m, sizeof m, "impossibile aprire %s", what); vstatus(m); return 0; }
  if (AudioDeviceStart(d, pid) != noErr) { char m[200]; snprintf(m, sizeof m, "impossibile avviare %s (permesso Microfono?)", what); vstatus(m); return 0; }
  return 1;
}

int main(int argc, char **argv) {
  const char *car = "Digitone", *mic = "mac";
  outOn[O_MAC] = 1;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--car") && i + 1 < argc) car = argv[++i];
    else if (!strcmp(argv[i], "--mic") && i + 1 < argc) mic = argv[++i];
    else if (!strcmp(argv[i], "--out-mac") && i + 1 < argc) outOn[O_MAC] = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--out-tk") && i + 1 < argc) outOn[O_TK] = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--out-tn") && i + 1 < argc) outOn[O_TN] = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--first") && i + 1 < argc) firstCh = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--list")) { list_mics(); return 0; }
  }
  setvbuf(stdout, NULL, _IOLBF, 0);
  list_mics();
  pthread_t th; pthread_create(&th, NULL, cmdThread, NULL);

  AudioDeviceID cd = 0, md = 0; long long lastSt = 0;
  for (;;) {
    cd = find_ob(car); md = find_mic(mic);
    if (cd && md) break;
    long long t = now_ms();
    if (t - lastSt > 5000) {
      char m[200];
      if (!cd) snprintf(m, sizeof m, "%s non trovato: apri Overbridge e collega la macchina", car);
      else if (!strcmp(mic, "ds")) snprintf(m, sizeof m, "DualSense non trovato: collegalo col cavo USB (in Bluetooth il microfono non arriva al Mac)");
      else snprintf(m, sizeof m, "microfono non trovato");
      vstatus(m); lastSt = t;
    }
    sleep(1);
  }
  carRate = dev_rate(cd); micRate = dev_rate(md);
  voc_init(&V, (float)carRate, &P);
  micRing.lat = (int)(micRate * 0.012);

  AudioDeviceID od[NOUT] = { 0, 0, 0 };
  if (outOn[O_MAC]) od[O_MAC] = default_dev(kAudioHardwarePropertyDefaultOutputDevice);
  if (outOn[O_TK]) od[O_TK] = find_ob("Digitakt");
  if (outOn[O_TN]) od[O_TN] = find_ob("Digitone");
  for (int o = 0; o < NOUT; o++) {
    if (!outOn[o]) continue;
    if (!od[o] || dev_channels(od[o], kAudioObjectPropertyScopeOutput) < 2) {
      outOn[o] = 0; vstatus(o == O_MAC ? "uscita del Mac non trovata" : o == O_TK ? "uscita USB del Takt non trovata (Overbridge)" : "uscita USB del Tone non trovata (Overbridge)");
      continue;
    }
    outRate[o] = dev_rate(od[o]);
    outRing[o].lat = (int)(carRate * 0.015);
  }

  char cn[256], mn[256], jc[256], jm[256], on[256] = "", jo[256];
  dev_name(cd, cn, sizeof cn); dev_name(md, mn, sizeof mn); jstr(jc, sizeof jc, cn); jstr(jm, sizeof jm, mn);
  if (od[O_MAC] && outOn[O_MAC]) dev_name(od[O_MAC], on, sizeof on);
  jstr(jo, sizeof jo, on);

  atomic_store(&lastCar, now_ms());
  if (!start_io(md, micProc, NULL, "il microfono")) return 4;
  for (int o = 0; o < NOUT; o++) if (outOn[o]) start_io(od[o], outProc, (void *)(intptr_t)o, "l'uscita");
  if (!start_io(cd, carProc, NULL, "la scheda Overbridge")) return 4;
  printf("{\"type\":\"vinfo\",\"car\":\"%s\",\"mic\":\"%s\",\"out\":\"%s\",\"rate\":%d,\"micRate\":%d,\"tk\":%d,\"tn\":%d,\"tkch\":%d,\"tnch\":%d}\n",
         jc, jm, jo, (int)carRate, (int)micRate, outOn[O_TK], outOn[O_TN],
         outOn[O_TK] ? dev_channels(od[O_TK], kAudioObjectPropertyScopeOutput) : 0, outOn[O_TN] ? dev_channels(od[O_TN], kAudioObjectPropertyScopeOutput) : 0);
  fflush(stdout);

  for (;;) {
    usleep(50000);
    char line[1200]; int n = snprintf(line, sizeof line, "{\"type\":\"voc\",\"mic\":%.3f,\"m\":[", V.micPk > 1 ? 1.0 : V.micPk); V.micPk = 0;
    for (int k = 0; k < V.nb; k++) { float a = V.showM[k]; V.showM[k] = 0; n += snprintf(line + n, sizeof line - n, k ? ",%.2f" : "%.2f", a > 1 ? 1.0 : a); }
    n += snprintf(line + n, sizeof line - n, "],\"c\":[");
    for (int k = 0; k < V.nb; k++) { float a = V.showC[k]; V.showC[k] = 0; n += snprintf(line + n, sizeof line - n, k ? ",%.2f" : "%.2f", a > 1 ? 1.0 : a); }
    snprintf(line + n, sizeof line - n, "]}\n");
    fputs(line, stdout); fflush(stdout);
    if (now_ms() - atomic_load(&lastCar) > 3000) { vstatus("la scheda Overbridge non manda più dati"); return 2; }
  }
}
