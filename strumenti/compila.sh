#!/bin/bash
# Uso: strumenti/compila.sh BUILD [indirizzo degli aggiornamenti]. Firma con KS (file) e KS_PASS (variabile).
set -euo pipefail; cd "$(dirname "$0")/.."; BUILD=$1; BASE=${2:-https://github.com/sajikur/FiringOrder/releases/latest/download/}; unset JAVA_TOOL_OPTIONS _JAVA_OPTIONS || true
J=/usr/lib/android-sdk/platforms/android-23/android.jar; T=$(mktemp -d); mkdir -p uscita "$T"/{src,cls,assets/www}
echo "== prova dei motori"; g++ -O2 -std=c++17 original/firing-order.cpp -o "$T/fo" -pthread -ldl; "$T/fo" --test | tail -4
echo "== Windows"; (cd windows; P=x86_64-w64-mingw32-; ${P}windres -DFO_BUILD=$BUILD app.rc -O coff -o "$T/app.res"; ${P}g++-posix -w -O2 -DUNICODE -D_UNICODE -DFO_BUILD=$BUILD "-DFO_BASE=L\"$BASE\"" -std=c++17 -municode -mwindows -static -s gui.cpp "$T/app.res" -o ../uscita/FiringOrder.exe -lgdiplus -lwinmm -lole32 -lshell32 -luuid -ldwmapi -lgdi32 -lwinhttp -lbcrypt)
echo "== Android"; cp -r android/www/. "$T/assets/www/"
emcc -w -O3 -std=c++17 android/wasm.cpp -o "$T/assets/www/engine.wasm" --no-entry -sSTANDALONE_WASM -sINITIAL_MEMORY=33554432 -sFILESYSTEM=0 -sERROR_ON_UNDEFINED_SYMBOLS=0
node strumenti/prova.js "$T/assets/www"
cp -r android/src/. "$T/src/"; sed "s/@BUILD@/$BUILD/g" android/AndroidManifest.xml > "$T/AndroidManifest.xml"; find "$T/src" -name '*.java' -exec sed -i "s/@BUILD@/$BUILD/g; s#@BASE@#$BASE#g" {} +
javac -nowarn -source 8 -target 8 -bootclasspath $J -d "$T/cls" $(find "$T/src" -name '*.java') 2> "$T/javac.txt" || { cat "$T/javac.txt"; exit 1; }
dalvik-exchange --dex --min-sdk-version=26 --output="$T/classes.dex" "$T/cls"
aapt package -f -M "$T/AndroidManifest.xml" -S android/res -A "$T/assets" -I $J -F "$T/u.apk" -0 wasm --auto-add-overlay
(cd "$T" && aapt add u.apk classes.dex >/dev/null); zipalign -f -p 4 "$T/u.apk" "$T/a.apk"
apksigner sign --ks "$KS" --ks-key-alias firingorder --ks-pass env:KS_PASS --v4-signing-enabled false --out uscita/FiringOrder.apk "$T/a.apk"
# la firma deve essere sempre la stessa, altrimenti Android rifiuta l'aggiornamento
apksigner verify --print-certs uscita/FiringOrder.apk > "$T/firma.txt" 2>/dev/null; grep -q "$(cat strumenti/firma-attesa.txt)" "$T/firma.txt" || { echo "FIRMA DIVERSA"; exit 1; }
python3 strumenti/versione.py "$BUILD" uscita; ls -la uscita
