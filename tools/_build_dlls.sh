#!/bin/bash
set -e
ZIG="C:/tools/zig/zig-x86_64-windows-0.17.0/zig.exe"
for pair in "x86:x86" "x86_64:x64"; do
  ZARCH="${pair%%:*}"; OUT="${pair##*:}"
  echo "== $OUT =="
  "$ZIG" cc -target ${ZARCH}-windows-gnu -shared -O2 -o out/DLL/$OUT/dinput8.dll src/Mapivo.Hook/dinput8_hook.c tools/dinput8.def -lole32 -luser32 -lkernel32
  for n in xinput1_1 xinput1_2 xinput1_3 xinput1_4 xinput9_1_0; do
    "$ZIG" cc -target ${ZARCH}-windows-gnu -shared -O2 -o out/DLL/$OUT/$n.dll src/Mapivo.Hook/xinput_hook.c tools/$n.def -luser32 -lkernel32 -ldinput8 -ldxguid
  done
done
echo "DLL build done"
