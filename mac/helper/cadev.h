/* Pezzi comuni dei programmi audio di Digi Mac (effetti, registra): trovare le schede Overbridge e leggerne i canali. Solo Mac. */
#ifndef CADEV_H
#define CADEV_H
#include <CoreAudio/CoreAudio.h>
#include <CoreFoundation/CoreFoundation.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <time.h>

#define MAXCH 128

static long long now_ms(void) {
  struct timespec ts; clock_gettime(CLOCK_MONOTONIC, &ts);
  return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}
static void jstr(char *dst, size_t n, const char *s) {
  size_t j = 0; for (; *s && j + 1 < n; s++) dst[j++] = (*s == '"' || *s == '\\' || (unsigned char)*s < 32) ? ' ' : *s; dst[j] = 0;
}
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
static AudioDeviceID find_ob(const char *part, int minIn) {
  AudioDeviceID *ids = NULL, f = 0; int n = all_devices(&ids);
  for (int i = 0; i < n && !f; i++) { char nm[256]; dev_name(ids[i], nm, sizeof nm);
    if (strcasestr(nm, part) && dev_channels(ids[i], kAudioObjectPropertyScopeInput) >= minIn) f = ids[i]; }
  free(ids); return f;
}

/* ---------- i canali di un blocco, comunque siano impacchettati ---------- */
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
/* 0 = partita, 1 = non si apre, 2 = non parte */
static int ca_start(AudioDeviceID d, AudioDeviceIOProc proc, void *ctx) {
  AudioDeviceIOProcID pid = NULL;
  if (AudioDeviceCreateIOProcID(d, proc, ctx, &pid) != noErr) return 1;
  return AudioDeviceStart(d, pid) != noErr ? 2 : 0;
}
#endif
