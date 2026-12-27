#!/bin/bash
# Compila IALABVOICE para el Echo Dot 2 (ARMv7, Android 5.1+) con el NDK r21e de Google.
#   NDK=/ruta/android-ndk-r21e ./compilar.sh     → deja ialabvoice y como en ../al_echo/
set -e
cd "$(dirname "$0")"
CC=${NDK:?pon NDK=/ruta/al/android-ndk-r21e}/toolchains/llvm/prebuilt/linux-x86_64/bin/armv7a-linux-androideabi21-clang
$CC -O2 -Wall -o ../al_echo/ialabvoice ialabvoice.c -ldl -lm -pthread
$CC -O2 -Wall -o ../al_echo/como como.c
# el gancho del mixer (modo dual con los 7 micros)
$CC -O2 -Wall -shared -fPIC -o ../al_echo/libgancho.so gancho/gancho.c -ldl
$CC -O2 -Wall -o ../al_echo/lanzar_mixer gancho/lanzar_mixer.c
cp gancho/mixer_gancho.sh ../al_echo/mixer_gancho.sh
echo "compilado en ../al_echo/"
