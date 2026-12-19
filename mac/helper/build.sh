#!/bin/bash
# Compila il ponte e il vocoder per Apple Silicon e Intel insieme (solo su Mac).
set -e
cd "$(dirname "$0")"
clang -O2 -Wall -arch arm64 -arch x86_64 -mmacosx-version-min=11.0 \
  -framework CoreAudio -framework CoreFoundation ponte.c -o ponte
echo "ponte compilato: $(pwd)/ponte"
clang -O2 -Wall -arch arm64 -arch x86_64 -mmacosx-version-min=11.0 \
  -framework CoreAudio -framework CoreFoundation vocoder.c -o vocoder
echo "vocoder compilato: $(pwd)/vocoder"
clang -O2 -Wall -arch arm64 -arch x86_64 -mmacosx-version-min=11.0 \
  -framework CoreAudio -framework CoreFoundation effetti.c -o effetti
echo "effetti compilati: $(pwd)/effetti"
