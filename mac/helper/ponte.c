/* Ponte audio di Digivibe per Mac.
   Legge dalla scheda audio che Overbridge crea per il Digitakt II (o per il Digitone II con --device Digitone: stessa disposizione) (42 ingressi: ch 1-2 Main, poi tracce 1-16 in stereo
   da ch 3-4 in avanti), riconosce i colpi di ogni traccia e scrive sull'uscita standard una riga JSON per messaggio:
     {"type":"info","base":0,...}              una volta all'avvio (le tracce sono contate da 0)
     {"type":"hit","tracks":[0,3]}             colpi appena arrivati
     {"type":"lv","levels":[16 picchi 0..1]}   circa 30 volte al secondo
     {"type":"status","msg":"..."}             quando non trova la scheda o qualcosa non va
   Un programma (l'app) le inoltra a ws://127.0.0.1:8765 come faceva il vecchio ponte Python.
   Uso: ponte [--device PARTE_DEL_NOME] [--thr 0.004] [--first 2] [--list] */
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <time.h>
#include <stdatomic.h>
#include "dsp.h"

#define MAXCH 128
#define RING 512

static Dsp dsp;
static volatile float lvpeak[NTRK];
static int ring[RING];
static atomic_int rhead, rtail;
static atomic_llong lastcb;
static double rate = 48000;
static int firstCh = 2; /* canale (da 0) dove comincia la traccia 1 */

static long long now_ms(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static OSStatus ioproc(AudioObjectID dev, const AudioTimeStamp *now, const AudioBufferList *in,
                       const AudioTimeStamp *inT, AudioBufferList *out, const AudioTimeStamp *outT, void *ctx) {
  (void)dev; (void)now; (void)inT; (void)out; (void)outT; (void)ctx;
  if (!in) return 0;
  const float *base[MAXCH]; int stride[MAXCH]; int nch = 0; UInt32 frames = 0;
  for (UInt32 b = 0; b < in->mNumberBuffers && nch < MAXCH; b++) {
    const AudioBuffer *ab = &in->mBuffers[b];
    int c = (int)ab->mNumberChannels; if (c < 1 || !ab->mData) continue;
    UInt32 fr = ab->mDataByteSize / (UInt32)(sizeof(float) * c);
    if (frames == 0 || fr < frames) frames = fr;
    for (int k = 0; k < c && nch < MAXCH; k++) { base[nch] = (const float *)ab->mData + k; stride[nch] = c; nch++; }
  }
  if (!frames || nch < 2) return 0;
  float peaks[NTRK];
  for (int t = 0; t < NTRK; t++) {
    int l = firstCh + 2 * t, r = l + 1; float p = 0;
    if (r < nch) {
      for (UInt32 i = 0; i < frames; i++) {
        float a = fabsf(base[l][(size_t)i * stride[l]]), b2 = fabsf(base[r][(size_t)i * stride[r]]);
        if (a > p) p = a;
        if (b2 > p) p = b2;
      }
    }
    peaks[t] = p;
    if (p > lvpeak[t]) lvpeak[t] = p;
  }
  int hits[NTRK];
  int n = dsp_block(&dsp, peaks, frames * 1000.0 / rate, hits);
  for (int i = 0; i < n; i++) {
    int h = atomic_load(&rhead), nx = (h + 1) % RING;
    if (nx == atomic_load(&rtail)) break; /* pieno: butto il colpo */
    ring[h] = hits[i]; atomic_store(&rhead, nx);
  }
  atomic_store(&lastcb, now_ms());
  return 0;
}

static void status(const char *msg) { printf("{\"type\":\"status\",\"msg\":\"%s\"}\n", msg); fflush(stdout); }

static int in_channels(AudioDeviceID d) {
  AudioObjectPropertyAddress a = { kAudioDevicePropertyStreamConfiguration, kAudioObjectPropertyScopeInput, 0 };
  UInt32 sz = 0;
  if (AudioObjectGetPropertyDataSize(d, &a, 0, NULL, &sz) != noErr || sz == 0) return 0;
  AudioBufferList *bl = (AudioBufferList *)malloc(sz);
  int n = 0;
  if (AudioObjectGetPropertyData(d, &a, 0, NULL, &sz, bl) == noErr)
    for (UInt32 i = 0; i < bl->mNumberBuffers; i++) n += (int)bl->mBuffers[i].mNumberChannels;
  free(bl);
  return n;
}

static void dev_name(AudioDeviceID d, char *buf, size_t len) {
  buf[0] = 0;
  AudioObjectPropertyAddress a = { kAudioObjectPropertyName, kAudioObjectPropertyScopeGlobal, 0 };
  CFStringRef s = NULL; UInt32 sz = sizeof(s);
  if (AudioObjectGetPropertyData(d, &a, 0, NULL, &sz, &s) == noErr && s) {
    CFStringGetCString(s, buf, (CFIndex)len, kCFStringEncodingUTF8);
    CFRelease(s);
  }
}

/* cerca la scheda: nome con la parte data (di norma "Digitakt") e almeno 34 ingressi; altrimenti nessuna */
static AudioDeviceID find_device(const char *part, int list, char *name, size_t nlen, int *chans) {
  AudioObjectPropertyAddress a = { kAudioHardwarePropertyDevices, kAudioObjectPropertyScopeGlobal, 0 };
  UInt32 sz = 0;
  if (AudioObjectGetPropertyDataSize(kAudioObjectSystemObject, &a, 0, NULL, &sz) != noErr) return 0;
  AudioDeviceID *ids = (AudioDeviceID *)malloc(sz);
  if (AudioObjectGetPropertyData(kAudioObjectSystemObject, &a, 0, NULL, &sz, ids) != noErr) { free(ids); return 0; }
  UInt32 cnt = sz / sizeof(AudioDeviceID);
  AudioDeviceID found = 0;
  for (UInt32 i = 0; i < cnt; i++) {
    char nm[256]; dev_name(ids[i], nm, sizeof nm);
    int ch = in_channels(ids[i]);
    if (list) { printf("%u\t%d ingressi\t%s\n", (unsigned)ids[i], ch, nm); continue; }
    if (!found && ch >= firstCh + 2 * NTRK && strcasestr(nm, part)) {
      found = ids[i]; snprintf(name, nlen, "%s", nm); *chans = ch;
    }
  }
  free(ids);
  return found;
}

int main(int argc, char **argv) {
  const char *part = "Digitakt"; float thr = 0.004f; int list = 0;
  for (int i = 1; i < argc; i++) {
    if (!strcmp(argv[i], "--device") && i + 1 < argc) part = argv[++i];
    else if (!strcmp(argv[i], "--thr") && i + 1 < argc) thr = (float)atof(argv[++i]);
    else if (!strcmp(argv[i], "--first") && i + 1 < argc) firstCh = atoi(argv[++i]);
    else if (!strcmp(argv[i], "--list")) list = 1;
  }
  setvbuf(stdout, NULL, _IOLBF, 0);
  if (list) { find_device("", 1, NULL, 0, NULL); return 0; }
  dsp_init(&dsp, thr);

  AudioDeviceID dev = 0; char name[256] = ""; int chans = 0; long long lastSt = 0;
  while (!(dev = find_device(part, 0, name, sizeof name, &chans))) {
    long long t = now_ms();
    if (t - lastSt > 5000) { char m[200]; snprintf(m, sizeof m, "scheda audio %s non trovata: apri Overbridge e collega la macchina", part); status(m); lastSt = t; }
    sleep(1);
  }

  AudioObjectPropertyAddress ra = { kAudioDevicePropertyNominalSampleRate, kAudioObjectPropertyScopeGlobal, 0 };
  Float64 sr = 0; UInt32 sz = sizeof(sr);
  if (AudioObjectGetPropertyData(dev, &ra, 0, NULL, &sz, &sr) == noErr && sr > 8000) rate = sr;

  /* il formato dei campioni deve essere float a 32 bit */
  AudioObjectPropertyAddress sa = { kAudioDevicePropertyStreams, kAudioObjectPropertyScopeInput, 0 };
  UInt32 ssz = 0;
  if (AudioObjectGetPropertyDataSize(dev, &sa, 0, NULL, &ssz) == noErr && ssz >= sizeof(AudioStreamID)) {
    AudioStreamID *st = (AudioStreamID *)malloc(ssz);
    if (AudioObjectGetPropertyData(dev, &sa, 0, NULL, &ssz, st) == noErr) {
      AudioObjectPropertyAddress fa = { kAudioStreamPropertyVirtualFormat, kAudioObjectPropertyScopeGlobal, 0 };
      AudioStreamBasicDescription f; UInt32 fsz = sizeof(f);
      if (AudioObjectGetPropertyData(st[0], &fa, 0, NULL, &fsz, &f) == noErr &&
          (f.mBitsPerChannel != 32 || !(f.mFormatFlags & kAudioFormatFlagIsFloat))) {
        free(st); status("formato audio inatteso (non float a 32 bit)"); return 3;
      }
    }
    free(st);
  }

  AudioDeviceIOProcID pid = NULL;
  if (AudioDeviceCreateIOProcID(dev, ioproc, NULL, &pid) != noErr) { status("impossibile aprire la scheda audio"); return 4; }
  atomic_store(&lastcb, now_ms());
  if (AudioDeviceStart(dev, pid) != noErr) { status("impossibile avviare la lettura audio (permesso Microfono?)"); return 5; }
  printf("{\"type\":\"info\",\"base\":0,\"device\":\"%s\",\"channels\":%d,\"rate\":%d}\n", name, chans, (int)rate);
  fflush(stdout);

  long long lastLv = 0;
  for (;;) {
    usleep(4000);
    int t = atomic_load(&rtail), h = atomic_load(&rhead);
    if (t != h) {
      char line[512]; int n = snprintf(line, sizeof line, "{\"type\":\"hit\",\"tracks\":[");
      int first = 1;
      while (t != h && n < 480) { n += snprintf(line + n, sizeof line - n, first ? "%d" : ",%d", ring[t]); first = 0; t = (t + 1) % RING; }
      atomic_store(&rtail, t);
      snprintf(line + n, sizeof line - n, "]}\n");
      fputs(line, stdout); fflush(stdout);
    }
    long long now = now_ms();
    if (now - lastLv >= 33) {
      lastLv = now;
      char line[512]; int n = snprintf(line, sizeof line, "{\"type\":\"lv\",\"levels\":[");
      for (int i = 0; i < NTRK; i++) {
        float v = lvpeak[i]; lvpeak[i] = 0; if (v > 1) v = 1;
        n += snprintf(line + n, sizeof line - n, i ? ",%.4f" : "%.4f", v);
      }
      snprintf(line + n, sizeof line - n, "]}\n");
      fputs(line, stdout); fflush(stdout);
    }
    if (now - atomic_load(&lastcb) > 3000) { status("la scheda audio non manda più dati"); return 2; }
  }
}
