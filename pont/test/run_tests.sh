#!/bin/bash
# compile le pont, le faux plugin et les mini logiciels de test, et teste les deux sens avec wine. apres ca teste
# le CLAP linux avec un plugin 32 et un 64 bits, et la version mac compilée sur linux (fenetre a part,
# -DVB_FLOATING_GUI).
# faut : gcc-mingw-w64, gcc, libxcb1-dev, wine (64 bits avec le 32 bits), xvfb (ou un DISPLAY).
# ca se lance de nimporte ou :  bash bridge/test/run_tests.sh
set -euo pipefail
HERE="$(cd "$(dirname "$0")" && pwd)"
SELF="$HERE/$(basename "$0")"
if [ -z "${DISPLAY:-}" ]; then exec xvfb-run -a bash "$SELF" "$@"; fi      # pas decran, on en lance un
cd "$HERE/.."
export WINEDEBUG=-all
make --no-print-directory
make --no-print-directory linux
T="$(mktemp -d)"
# ferme wine a la fin, sinon wineserver reste ouvert et le CI finit jamais ("Cleaning up orphan processes")
trap 'wineserver -k 2>/dev/null || true; rm -rf "$T"' EXIT
CF="-O2 -Wall -Wextra -I."
i686-w64-mingw32-gcc   $CF -shared -o "$T/fake32.dll" test/fakevst.c -static-libgcc -s
x86_64-w64-mingw32-gcc $CF -shared -o "$T/fake64.dll" test/fakevst.c -static-libgcc -s
i686-w64-mingw32-gcc   $CF -o "$T/testhost32.exe" test/testhost.c -static -s
x86_64-w64-mingw32-gcc $CF -o "$T/testhost64.exe" test/testhost.c -static -s
i686-w64-mingw32-gcc   $CF -o "$T/testclap32.exe" test/testclap.c -static -s
x86_64-w64-mingw32-gcc $CF -o "$T/testclap64.exe" test/testclap.c -static -s
gcc $CF -o "$T/testclap" test/testclap.c -lxcb -ldl
gcc $CF -Wno-format-truncation -DVB_FLOATING_GUI -shared -fPIC -fvisibility=hidden -o "$T/floating.clap" clap.c stub.c -lpthread
# comme le patcher range tout : les ponts (VST2 et CLAP) et le lecteur a coté du plugin
mkdir -p "$T/a" "$T/b"
cp "$T/fake32.dll" "$T/a/fake.dll"; cp vst2bridge-x64.dll "$T/a/fake_x64.dll"; cp vst2bridge-x64.clap "$T/a/fake_x64.clap"; cp vst2bridge-host32.exe "$T/a/"
cp "$T/fake64.dll" "$T/b/fake.dll"; cp vst2bridge-x86.dll "$T/b/fake_x86.dll"; cp vst2bridge-x86.clap "$T/b/fake_x86.clap"; cp vst2bridge-host64.exe "$T/b/"
# en chargement direct le plugin reste dans son dossier, et les espaces dans le chemin ca passe
mkdir -p "$T/direct plugins" "$T/api32" "$T/api64"
cp "$T/fake32.dll" "$T/direct plugins/target32.dll"
cp "$T/fake64.dll" "$T/direct plugins/target64.dll"
cp vst2bridge-x64.dll "$T/api64/bridge.dll"; cp vst2bridge-host32.exe "$T/api64/"
cp vst2bridge-x86.dll "$T/api32/bridge.dll"; cp vst2bridge-host64.exe "$T/api32/"
# le CLAP tout seul (sans le DLL du pont) : plugin + lecteur + .clap, comme qd on copie que le .clap
mkdir -p "$T/ca" "$T/cb"
cp "$T/fake32.dll" "$T/ca/fake.dll"; cp vst2bridge-x64.clap "$T/ca/fake_x64.clap"; cp vst2bridge-host32.exe "$T/ca/"
cp "$T/fake64.dll" "$T/cb/fake.dll"; cp vst2bridge-x86.clap "$T/cb/fake_x86.clap"; cp vst2bridge-host64.exe "$T/cb/"
st=0
echo "== 32-bit plugin in a 64-bit host (fake_x64.dll)"
wine "$T/testhost64.exe" "$(winepath -w "$T/a/fake_x64.dll")" Fake32 "$(winepath -w "$T/api64/bridge.dll")" "$(winepath -w "$T/direct plugins/target32.dll")" || st=1
echo "== 64-bit plugin in a 32-bit host (fake_x86.dll)"
wine "$T/testhost32.exe" "$(winepath -w "$T/b/fake_x86.dll")" Fake64 "$(winepath -w "$T/api32/bridge.dll")" "$(winepath -w "$T/direct plugins/target64.dll")" || st=1
echo "== 32-bit plugin as CLAP in a 64-bit host (fake_x64.clap)"
wine "$T/testclap64.exe" "$(winepath -w "$T/ca/fake_x64.clap")" || st=1
echo "== 64-bit plugin as CLAP in a 32-bit host (fake_x86.clap)"
wine "$T/testclap32.exe" "$(winepath -w "$T/cb/fake_x86.clap")" || st=1
echo "== old instrument (no synth flag, no effCanDo) as CLAP, as Woof! checks it"
wine "$T/testclap64.exe" "$(winepath -w "$T/ca/fake_x64.clap")" plain || st=1
wine "$T/testclap32.exe" "$(winepath -w "$T/cb/fake_x86.clap")" plain || st=1
# rangé comme sur linux / mac : <nom>.clap a coté de <nom>.dll et du bon lecteur
mkdir -p "$T/l32" "$T/l64" "$T/m32"
cp "$T/fake32.dll" "$T/l32/fake.dll"; cp vst2bridge-linux.clap "$T/l32/fake.clap"; cp vst2bridge-host32.exe "$T/l32/"
cp "$T/fake64.dll" "$T/l64/fake.dll"; cp vst2bridge-linux.clap "$T/l64/fake.clap"; cp vst2bridge-host64.exe "$T/l64/"
cp "$T/fake32.dll" "$T/m32/fake.dll"; cp "$T/floating.clap" "$T/m32/fake.clap"; cp vst2bridge-host32.exe "$T/m32/"
echo "== Linux CLAP, 32-bit plugin under Wine"
"$T/testclap" "$T/l32/fake.clap" Fake32 || st=1
echo "== Linux CLAP, 64-bit plugin under Wine"
"$T/testclap" "$T/l64/fake.clap" Fake64 || st=1
echo "== macOS variant (floating editor), 32-bit plugin under Wine"
"$T/testclap" "$T/m32/fake.clap" Fake32 floating || st=1
echo "== Linux CLAP, old instrument (as Woof! checks it), 32-bit and 64-bit plugin"
"$T/testclap" "$T/l32/fake.clap" Fake32 plain || st=1
"$T/testclap" "$T/l64/fake.clap" Fake64 plain || st=1
# cherche les bugs de memoire (que dans le CLAP linux, les lecteurs c des programmes windows).
# ASan + UBSan arretent tout des quils trouvent un truc. TSan voit pas le lecteur dans wine et comprend pas
# __atomic_thread_fence, donc il est pas dans ce script (a lancer a la main : gcc -fsanitize=thread, same flags).
echo "== Linux CLAP and test host with AddressSanitizer + UndefinedBehaviorSanitizer"
SF="-O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined -fno-sanitize-recover=undefined"
gcc $CF $SF -Wno-format-truncation -shared -fPIC -fvisibility=hidden -o "$T/san.clap" clap.c stub.c -lxcb -lpthread
gcc $CF $SF -o "$T/testclap_san" test/testclap.c -lxcb -ldl
mkdir -p "$T/s32" "$T/s64"
cp "$T/fake32.dll" "$T/s32/fake.dll"; cp "$T/san.clap" "$T/s32/fake.clap"; cp vst2bridge-host32.exe "$T/s32/"
cp "$T/fake64.dll" "$T/s64/fake.dll"; cp "$T/san.clap" "$T/s64/fake.clap"; cp vst2bridge-host64.exe "$T/s64/"
export ASAN_OPTIONS=detect_leaks=1:halt_on_error=1 UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
"$T/testclap_san" "$T/s32/fake.clap" Fake32 || st=1
"$T/testclap_san" "$T/s64/fake.clap" Fake64 || st=1
"$T/testclap_san" "$T/s32/fake.clap" Fake32 plain || st=1
unset ASAN_OPTIONS UBSAN_OPTIONS
[ -z "$(ls /dev/shm 2>/dev/null | grep '^vst2bridge_' || true)" ] || { echo "FAIL: shared files left in /dev/shm"; st=1; }
[ $st = 0 ] && echo "ALL BRIDGE TESTS PASSED" || { echo "BRIDGE TESTS FAILED"; exit 1; }
