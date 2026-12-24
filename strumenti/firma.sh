#!/bin/bash
# Uso: strumenti/firma.sh BUILD. Firma l'APK compilato con KS (file) e KS_PASS (variabile). Non esegue codice dell'originale.
set -euo pipefail; cd "$(dirname "$0")/.."; BUILD=$1; T=$(mktemp -d); unset JAVA_TOOL_OPTIONS _JAVA_OPTIONS || true
apksigner sign --ks "$KS" --ks-key-alias firingorder --ks-pass env:KS_PASS --v4-signing-enabled false --out uscita/FiringOrder.apk uscita/da-firmare.apk
# la firma deve essere sempre la stessa, altrimenti Android rifiuta l'aggiornamento
apksigner verify --print-certs uscita/FiringOrder.apk > "$T/firma.txt" 2>/dev/null; grep -q "$(cat strumenti/firma-attesa.txt)" "$T/firma.txt" || { echo "FIRMA DIVERSA"; exit 1; }
python3 strumenti/versione.py "$BUILD" uscita; ls -la uscita
