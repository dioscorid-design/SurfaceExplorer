#!/usr/bin/env python3
import os
import re

# --- CONFIGURAZIONE ---

# 1. Nome del file QRC
QRC_FILENAME = "resources.qrc"

# 2. Mappa dei gruppi: "Prefisso Qt" -> [Lista Cartelle Fisiche]
# 2. Mappa dei gruppi: "Prefisso Qt" -> [Lista Cartelle Fisiche]

RESOURCE_GROUPS = {
    "/library": [
        "presets/surfaces",
        "presets/textures",
        "presets/records",  
        "presets/sounds",
        # 2.0: le scene. Restore Factory le copia da :/library/presets/scenes
        # (LibraryFolders::branches): senza questa riga su iOS non arrivavano.
        "presets/scenes"
    ],
    # Gli shader si leggono solo da :/shaders/... (prefisso "/"): elencarli
    # anche sotto "/library" li impacchettava due volte nel binario.
    "/": [
        "shaders"
    ]
}

# 3. File singoli principali da includere SEMPRE nel prefisso "/"
# NB: tutta la documentazione sta in docs/ e conserva quel prefisso anche nel
# .qrc (qrc:/docs/...), cosi' i link relativi fra le pagine funzionano identici
# su disco e da risorsa.
# docs/script_guide.html è la guida linkata dalla documentazione: ometterla da
# questa lista uccide il link. È già successo più volte: c'è una guardia in
# CMakeLists che fa fallire il build se manca dal .qrc.
STATIC_FILES = [
    "icon.png",
    "background.png",
    # Logo in cima a documentation.html. La pagina lo cita RELATIVO a se stessa,
    # cioe' qrc:/docs/... nell'app e docs/... sul sito: serve quindi una copia
    # sotto docs/, non basta quella in radice (che resta l'icona della
    # finestra). Prima l'indice risaliva a "../icon.png"; il commit della
    # copertina per GitHub Pages ha tolto il "../" -- giusto per il sito, dove
    # la home sta dentro docs/ -- e da allora nell'app il logo non si vedeva.
    # E' l'icona gia' RIDOTTA a 220px, non l'originale da 512: QTextBrowser
    # scala senza interpolazione di qualita' e il logo usciva frastagliato.
    "docs/icon_doc.png",
    "docs/documentation.html",
    "docs/script_guide.html",
    # Crediti audio: esiste anche in presets/sounds/ (prefisso /library), ma la
    # copia qui e' quella linkata da doc_acknowledgments.html. Il link e'
    # relativo, quindi risolve a qrc:/docs/CREDITS.html nell'app e a
    # /CREDITS.html sul sito pubblicato: un solo href valido in entrambi.
    "docs/CREDITS.html",
    # Le finestre Help > Mouse & Touch e Help > Game Controller (ControlsWindow::
    # pageUrl, qrc:/docs/controls_*.html). Non sono capitoli dell'indice, quindi
    # doc_chapters() non le trova: aggiunte a mano al .qrc (8ccd28f), sparivano a
    # ogni rigenerazione, e i DMG del 2026-11-30 avevano le due finestre VUOTE.
    "docs/controls_mouse.html",
    "docs/controls_controller.html",
]

# Capitoli del manuale: documentation.html è solo l'indice, il testo sta in una
# pagina per capitolo (docs/doc_*.html). Sono linkati dall'indice e fra loro,
# quindi valgono esattamente come script_guide.html: se ne manca uno il link
# muore. L'elenco si LEGGE dall'indice, nell'ordine dei suoi link, invece di
# tenerlo a mano: la lista scritta qui (e la gemella in CMakeLists) aveva perso
# "scenes", e nell'app il capitolo 15 si apriva vuoto senza alcun errore.
# Un capitolo aggiunto all'indice entra quindi nel .qrc da solo, e se il suo
# file manca il controllo degli STATIC_FILES ferma la rigenerazione.
def doc_chapters():
    index = os.path.join(os.path.dirname(os.path.abspath(__file__)),
                         "docs", "documentation.html")
    with open(index, encoding="utf-8") as f:
        links = re.findall(r'href="(doc_[A-Za-z0-9_-]+\.html)"', f.read())
    return list(dict.fromkeys(links))   # senza doppioni, ordine dell'indice

STATIC_FILES += [f"docs/{page}" for page in doc_chapters()]

# Icone del foglio di stile (uistylemanager.cpp, url(:/ui/...)): spunta delle
# checkbox e frecce degli spinbox, generate da ui/make_icons.py. Le varianti
# @2x/@3x devono stare nel .qrc accanto alla 1x: Qt le cerca col nome.
UI_ICONS = {"spin-up": (1, 2), "spin-down": (1, 2), "spin-up-off": (1, 2),
            "spin-down-off": (1, 2), "check": (1, 2, 3)}
STATIC_FILES += [f"ui/{name}{'' if s == 1 else f'@{s}x'}.png"
                 for name, scales in UI_ICONS.items() for s in scales]

def generate_qrc():
    base_dir = os.path.dirname(os.path.abspath(__file__))
    print(f"📂 Cartella Progetto rilevata: {base_dir}")

    qrc_path = os.path.join(base_dir, QRC_FILENAME)
    qrc_content = '<RCC>\n'
    total_files = 0

    # Itera su ogni gruppo
    for prefix, folders in RESOURCE_GROUPS.items():
        qrc_content += f'    <qresource prefix="{prefix}">\n'

        # --- FIX: Aggiungiamo i file statici se siamo nel prefisso root "/" ---
        if prefix == "/":
            for static_file in STATIC_FILES:
                if os.path.exists(os.path.join(base_dir, static_file)):
                    qrc_content += f'        <file>{static_file}</file>\n'
                    total_files += 1
                else:
                    # I file STATIC sono "da includere SEMPRE": se ne manca uno
                    # il .qrc sarebbe rotto (link/risorse morte). Meglio fermarsi
                    # subito che scrivere un file incompleto con esito "Successo".
                    print(f"❌ ERRORE: File statico non trovato: {static_file} — .qrc NON aggiornato.")
                    raise SystemExit(1)

        for folder in folders:
            abs_folder_path = os.path.join(base_dir, folder)

            if not os.path.exists(abs_folder_path):
                print(f"⚠️  ATTENZIONE: Cartella non trovata: {abs_folder_path}")
                continue
            else:
                print(f"   Scanning: {folder}...")

            for root, dirs, files in os.walk(abs_folder_path):
                for file in files:
                    if file.startswith('.'): continue
                    # I segnaposti dei preset tolti nell'app (LibraryFolders::markRemoved):
                    # arrivano qui copiando la libreria nel repo, e sono dell'utente.
                    if file.endswith('.deleted'): continue

                    abs_file_path = os.path.join(root, file)
                    rel_path = os.path.relpath(abs_file_path, base_dir).replace("\\", "/")

                    qrc_content += f'        <file>{rel_path}</file>\n'
                    total_files += 1

        qrc_content += '    </qresource>\n'

    qrc_content += '</RCC>'

    try:
        with open(qrc_path, 'w') as f:
            f.write(qrc_content)
        print(f"✅ Successo! '{QRC_FILENAME}' aggiornato con {total_files} file.")
    except Exception as e:
        print(f"Errore: {e}")

if __name__ == "__main__":
    generate_qrc()
