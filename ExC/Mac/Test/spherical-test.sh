#!/usr/bin/env bash
#
# spherical-test.sh - Test del nucleo matematico di S3 (sphericalspace.h).
#
# Compila e lancia build/Tests/spherical-test: un programma a se', senza
# finestra ne' GPU, che confronta il nucleo con le formule chiuse della
# geometria sferica (distanze, angoli dei triangoli, rotazione del giro di un
# triangolo), con la doppia immagine che lo schermo disegna (ogni punto visto
# nei due versi del suo cerchio massimo), con la grandezza apparente oltre
# l'equatore, col reticolo {4,3,3}, con le formule del ramo SPHERICAL degli
# shader (normale, luce, tubi, rifatte in double) e con la deriva della matrice
# della camera. Dura meno di un secondo; compila solo il suo bersaglio, non l'app.
#
# Quando lanciarlo: dopo ogni modifica a sphericalspace.* o al ramo SPHERICAL
# di surface.vert e surface.frag (le copie in sphericaltest.cpp vanno tenute uguali).
#
# Uso:
#   ./ExC/Mac/Test/spherical-test.sh
#
# Report in build/test-reports/spherical-<data>/spherical-report.txt, stampato alla fine.

set -euo pipefail

PROJECT_DIR="$(cd "$(dirname "$0")/../../.." && pwd)"
BIN="$PROJECT_DIR/build/Tests/spherical-test"
OUT="$PROJECT_DIR/build/test-reports/spherical-$(date +%Y%m%d-%H%M%S)"

# Con bash: nel repo gli script sono 644 (core.fileMode=false), senza bit x.
TARGET=spherical-test bash "$(dirname "$0")/build-tests.sh"
mkdir -p "$OUT"

RC=0
"$BIN" > "$OUT/spherical-report.txt" 2>&1 || RC=$?
cat "$OUT/spherical-report.txt"
echo
case "$RC" in
    0) echo "ESITO: tutte le verifiche passate." ;;
    1) echo "ESITO: qualche verifica FALLITA -- vedi le righe FALLITO qui sopra." ;;
    *) echo "ESITO: il test non e' partito correttamente (codice $RC)." ;;
esac
exit "$RC"
