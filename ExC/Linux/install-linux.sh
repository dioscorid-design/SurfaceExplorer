#!/usr/bin/env bash
#
# install-linux.sh - Integra Surface Explorer (AppImage) nel desktop Linux.
#
# Uso:
#   ./install-linux.sh [percorso/Surface...AppImage]   installa o aggiorna
#   ./install-linux.sh --uninstall [serie]             rimuove (es. 1.5, 2.0, old)
#   ./install-linux.sh --help                           mostra questo aiuto
#
# Le serie (1.5, 2.0, ...) convivono, ognuna con la sua voce di menu: la serie
# si legge dal nome del file (SurfaceExplorer-vX.Y[.Z]-...AppImage) e una
# correttiva (1.5.1) aggiorna la sua serie (1.5).
# Senza argomenti installa il file SurfaceExplorer*.AppImage piu' recente della
# cartella dello script (o della cartella corrente, o di ~/Downloads).
# Non richiede root: installa solo nella home dell'utente.

set -euo pipefail

# --- Configurazione ---------------------------------------------------------
BASE_ID="surface-explorer"
BASE_NAME="Surface Explorer"
INSTALL_DIR="${HOME}/Applications"              # dove vivono le AppImage
DESKTOP_DIR="${HOME}/.local/share/applications"
# Radice del tema icone: ogni PNG va nella cartella della PROPRIA dimensione.
# Prima qui c'era una cartella sola, cablata a 256x256, e ci finiva dentro
# un'icona da 64px: il desktop la ingrandiva 4 volte e appariva sfocata.
ICON_BASE="${HOME}/.local/share/icons/hicolor"

# Imposta i nomi di una serie ("1.5", "2.0"); "old" e' l'installazione senza
# serie fatta dalle versioni precedenti di questo script.
set_series() {
  if [ "$1" = "old" ]; then
    APP_ID="$BASE_ID"; APP_NAME="$BASE_NAME"
    TARGET_APPIMAGE="${INSTALL_DIR}/SurfaceExplorer.AppImage"
  else
    APP_ID="${BASE_ID}-$1"; APP_NAME="${BASE_NAME} $1"
    TARGET_APPIMAGE="${INSTALL_DIR}/SurfaceExplorer-$1.AppImage"
  fi
  DESKTOP_FILE="${DESKTOP_DIR}/${APP_ID}.desktop"
}

# La versione completa dal nome del file: SurfaceExplorer-v1.5.1-linux-... ->
# 1.5.1. La serie (nomi di file, menu e icone) sono le prime due cifre; la
# versione completa e' il nome che si legge nel menu.
version_of() {
  basename "$1" | sed -nE 's/^[Ss]urface[Ee]xplorer-v?([0-9]+\.[0-9]+(\.[0-9]+)?)[^0-9].*/\1/p'
}

# Le serie installate, una per riga.
installed_series() {
  local f
  for f in "$DESKTOP_DIR/${BASE_ID}.desktop" "$DESKTOP_DIR/${BASE_ID}"-[0-9]*.desktop; do
    [ -f "$f" ] || continue
    f="$(basename "$f" .desktop)"
    if [ "$f" = "$BASE_ID" ]; then echo old; else echo "${f#"${BASE_ID}"-}"; fi
  done
}

msg()  { printf '>>> %s\n' "$*"; }
err()  { printf 'ERRORE: %s\n' "$*" >&2; exit 1; }

usage() { sed -n '3,16p' "$0" | sed 's/^# \{0,1\}//'; exit 0; }

# --- Disinstallazione -------------------------------------------------------
uninstall() {
  local want="${1:-}" found
  found="$(installed_series | tr '\n' ' ')"
  [ -n "$found" ] || err "Nessuna installazione trovata."
  if [ -z "$want" ]; then
    [ "$(installed_series | wc -l)" -eq 1 ] \
      || err "Installate: ${found}-- indica quale: ./install-linux.sh --uninstall <serie>"
    want="$(installed_series)"
  fi
  # Niente pipe in grep -q: con pipefail grep che esce presto la fa fallire.
  case " $found" in
    *" $want "*) ;;
    *) err "Serie '$want' non installata. Installate: $found" ;;
  esac
  set_series "$want"
  local shown
  shown="$(sed -n 's/^Name=//p' "$DESKTOP_FILE" | head -1)"
  [ -z "$shown" ] || APP_NAME="$shown"
  msg "Rimuovo l'integrazione desktop di ${APP_NAME}..."
  rm -f "$DESKTOP_FILE"
  # Le icone stanno in piu' cartelle, una per dimensione: vanno rimosse tutte,
  # altrimenti la disinstallazione ne lascia in giro otto su nove.
  rm -f "$ICON_BASE"/*/apps/"${APP_ID}.png"
  if [ -f "$TARGET_APPIMAGE" ]; then
    printf '    Rimuovo anche %s ? [s/N] ' "$TARGET_APPIMAGE"
    read -r ans
    case "$ans" in
      s|S|y|Y) rm -f "$TARGET_APPIMAGE"; msg "AppImage rimossa." ;;
      *)       msg "AppImage lasciata al suo posto." ;;
    esac
  fi
  refresh_caches
  msg "Disinstallazione completata."
  exit 0
}

# --- Trova l'AppImage sorgente ---------------------------------------------
# Cerca (senza ricorsione profonda) nelle posizioni piu' probabili:
# cartella dello script, cartella corrente, i loro sottocartelle dist/,
# e ~/Downloads. Sceglie la piu' recente se ce n'e' piu' d'una.
find_source() {
  local self_dir
  self_dir="$(cd "$(dirname "$0")" && pwd)"
  local dirs=("$self_dir" "$self_dir/dist" "$self_dir/.." "$self_dir/../dist" "$PWD" "$PWD/dist" "$HOME/Downloads")
  local matches=()
  local dir cand
  for dir in "${dirs[@]}"; do
    [ -d "$dir" ] || continue
    while IFS= read -r cand; do
      [ -n "$cand" ] && matches+=("$cand")
    done < <(find "$dir" -maxdepth 1 -iname 'SurfaceExplorer*.AppImage' 2>/dev/null)
  done
  [ "${#matches[@]}" -eq 0 ] && return 1
  # piu' recente per data di modifica
  ls -t "${matches[@]}" 2>/dev/null | head -1
}

# --- Aggiorna le cache di menu e icone --------------------------------------
refresh_caches() {
  command -v update-desktop-database >/dev/null 2>&1 && \
    update-desktop-database "$DESKTOP_DIR" 2>/dev/null || true
  command -v gtk-update-icon-cache >/dev/null 2>&1 && \
    gtk-update-icon-cache -f -t "${HOME}/.local/share/icons/hicolor" 2>/dev/null || true
}

# --- Estrai l'icona dall'AppImage (best effort) -----------------------------
extract_icon() {
  local src="$1" tmp
  tmp="$(mktemp -d)"
  # trap per pulire la cartella temporanea in ogni caso
  trap 'rm -rf "$tmp"' RETURN
  # L'AppImage contiene il set completo (16..512): CMakeLists lo installa in
  # usr/share/icons/hicolor. Ogni PNG va copiata nella cartella del tema che
  # corrisponde alla sua dimensione REALE, letta dal percorso di origine.
  # Prima si installava UNA sola PNG -- la prima restituita da find, quindi di
  # dimensione casuale (16, 64, ...) -- e sempre nella cartella 256x256: il
  # desktop la ingrandiva e l'icona appariva sfocata.
  local png dir n=0
  ( cd "$tmp" && "$src" --appimage-extract 'usr/share/icons/hicolor/*' >/dev/null 2>&1 ) || true
  for png in "$tmp"/squashfs-root/usr/share/icons/hicolor/*/apps/*.png; do
    [ -f "$png" ] || continue
    dir="$(basename "$(dirname "$(dirname "$png")")")"      # es. 256x256
    case "$dir" in
      [0-9]*x[0-9]*)
        install -Dm644 "$png" "${ICON_BASE}/${dir}/apps/${APP_ID}.png" && n=$((n+1)) ;;
    esac
  done
  if [ "$n" -gt 0 ]; then
    msg "Icone installate: $n dimensioni sotto ${ICON_BASE}"
    return 0
  fi

  # Ripiego: .DirIcon. Nell'AppImage e' un symlink (-> surface-explorer.png, che
  # a sua volta puo' puntare altrove) e --appimage-extract estrae solo il
  # collegamento, non il bersaglio: senza risolverlo resta appeso e [ -e ]
  # fallisce sempre. Si estraggono i bersagli uno a uno, fino a tre livelli.
  local icon="$tmp/squashfs-root/.DirIcon" cur hop w
  ( cd "$tmp" && "$src" --appimage-extract .DirIcon >/dev/null 2>&1 ) || true
  cur="$icon"
  for hop in 1 2 3; do
    { [ -L "$cur" ] && [ ! -e "$cur" ]; } || break
    cur="$tmp/squashfs-root/$(readlink "$cur")"
    ( cd "$tmp" && "$src" --appimage-extract "${cur#"$tmp"/squashfs-root/}" >/dev/null 2>&1 ) || true
  done
  if [ -e "$icon" ]; then
    # nella cartella della dimensione REALE, letta dall'header PNG (IHDR, big-endian)
    w="$(od -An -tu1 -j16 -N4 "$icon" 2>/dev/null | awk '{print $1*16777216 + $2*65536 + $3*256 + $4}')"
    case "$w" in ''|*[!0-9]*|0) w=64 ;; esac
    install -Dm644 "$icon" "${ICON_BASE}/${w}x${w}/apps/${APP_ID}.png"
    msg "Icone del tema non trovate: uso .DirIcon come ripiego (${w}x${w})."
    return 0
  fi
  return 1
}

# --- Main -------------------------------------------------------------------
[ "${1:-}" = "--help" ] || [ "${1:-}" = "-h" ] && usage
[ "${1:-}" = "--uninstall" ] && uninstall "${2:-}"

SOURCE="${1:-}"
if [ -z "$SOURCE" ]; then
  SOURCE="$(find_source)" || err "Nessun file SurfaceExplorer*.AppImage trovato. Passalo come argomento."
fi
[ -f "$SOURCE" ] || err "File non trovato: $SOURCE"
VERSION="$(version_of "$SOURCE")"
[ -n "$VERSION" ] || err "Non riconosco la versione dal nome '$(basename "$SOURCE")'.
Serve il nome originale, es. SurfaceExplorer-v2.0-linux-x86_64.AppImage"
SERIES="$(printf '%s' "$VERSION" | cut -d. -f1,2)"
set_series "$SERIES"
APP_NAME="${BASE_NAME} ${VERSION}"

msg "Sorgente:      $SOURCE"
msg "Installo in:   $TARGET_APPIMAGE"

# 1. Copia l'AppImage nella posizione stabile (nome fisso => aggiornamento pulito)
mkdir -p "$INSTALL_DIR"
if [ "$(readlink -f "$SOURCE")" != "$(readlink -f "$TARGET_APPIMAGE" 2>/dev/null || echo /nonexistent)" ]; then
  install -Dm755 "$SOURCE" "$TARGET_APPIMAGE"
else
  chmod +x "$TARGET_APPIMAGE"
fi

# 2. Icone (tutte le dimensioni presenti nell'AppImage; extract_icon riferisce)
if extract_icon "$TARGET_APPIMAGE"; then
  ICON_VALUE="$APP_ID"
else
  msg "Icona non estratta: uso un'icona generica di sistema."
  ICON_VALUE="application-x-executable"
fi

# 3. File .desktop
mkdir -p "$DESKTOP_DIR"
cat > "$DESKTOP_FILE" <<EOF
[Desktop Entry]
Type=Application
Name=${APP_NAME}
Comment=Real-time parametric surface explorer
Exec=env RESOURCE_NAME=${APP_ID} ${TARGET_APPIMAGE} %F
Icon=${ICON_VALUE}
Terminal=false
Categories=Education;Science;Math;Graphics;
StartupNotify=true
StartupWMClass=${APP_ID}
EOF
chmod +x "$DESKTOP_FILE"
msg "Voce di menu creata: $DESKTOP_FILE"

# 4. La vecchia installazione senza serie. Si toglie solo se e' la STESSA
#    AppImage appena installata; se e' diversa potrebbe essere l'unica copia
#    dell'altra serie, e resta dov'e'.
OLD_NOTE=""
OLD_DESKTOP="${DESKTOP_DIR}/${BASE_ID}.desktop"
OLD_APPIMAGE="${INSTALL_DIR}/SurfaceExplorer.AppImage"
if [ -f "$OLD_DESKTOP" ] && grep -q -- "$OLD_APPIMAGE" "$OLD_DESKTOP"; then
  if [ -f "$OLD_APPIMAGE" ] && cmp -s "$OLD_APPIMAGE" "$TARGET_APPIMAGE"; then
    rm -f "$OLD_DESKTOP" "$OLD_APPIMAGE" "$ICON_BASE"/*/apps/"${BASE_ID}.png"
    msg "Rimossa la vecchia voce senza numero (era questa stessa AppImage)."
  else
    OLD_NOTE="
C'e' ancora la vecchia voce \"${BASE_NAME}\", senza numero, con un'AppImage
diversa. Quando le serie che ti servono sono installate, toglila con:
  ./install-linux.sh --uninstall old"
  fi
fi

# 5. Aggiorna le cache
refresh_caches

cat <<EOF

=== FATTO ===
${APP_NAME} e' ora nel menu applicazioni.
  Eseguibile: ${TARGET_APPIMAGE}
  Menu:       ${DESKTOP_FILE}

Se non compare subito, esci e rientra dalla sessione (o riavvia la shell grafica).
Per aggiornare a una nuova versione: rilancia questo script con la nuova AppImage.
Per disinstallare:                    ./install-linux.sh --uninstall ${SERIES}
${OLD_NOTE}
EOF
