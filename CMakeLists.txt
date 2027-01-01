cmake_minimum_required(VERSION 3.16)
# La versione marketing sta QUI e in nessun altro punto del C++: da project()
# viene propagata al bundle (sotto) e al codice come define APP_VERSION, che il
# dialogo About stampa. Prima il numero era scritto a mano anche in
# mainwindow.cpp e restava indietro a ogni bump (bump-version.sh non poteva
# raggiungerlo e si limitava a stampare un promemoria).
# Info.plist e Info-macos.plist non contengono numeri: CFBundleShortVersionString
# e CFBundleVersion arrivano da qui (${MACOSX_BUNDLE_SHORT_VERSION_STRING},
# ${MACOSX_BUNDLE_BUNDLE_VERSION}, sostituiti da CMake anche col generatore Xcode).
project(SurfaceExplorer VERSION 2.0 LANGUAGES CXX)

if(WIN32)
    enable_language(RC)
endif()

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_PCH_INSTANTIATE_TEMPLATES ON)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTORCC ON)

if(MINGW)
    add_compile_options(-Wa,-mbig-obj)
endif()

# 🔹 Trova i moduli necessari di Qt
find_package(Qt6 REQUIRED COMPONENTS
    Core
    Gui
    GuiPrivate
    Widgets
    Concurrent
    Network
    Multimedia
    ShaderTools
    ShaderToolsPrivate
)

# Mai la 6.12.0 su iOS: con l'accessibilita' attiva (VoiceOver, test automatici)
# va in crash alla chiusura di ogni finestra di dialogo (qtbase 0142eda401bd,
# corretto nella 6.12.1). Scelto per sbaglio il kit vecchio, il crash tornava
# senza che niente lo dicesse.
if(IOS AND Qt6_VERSION VERSION_EQUAL "6.12.0")
    message(FATAL_ERROR
        "Qt 6.12.0 su iOS va in crash chiudendo le finestre con l'accessibilita' "
        "attiva: usa il kit Qt 6.12.1.")
endif()
# 🔹 Includi la cartella sorgente locale
include_directories(${CMAKE_CURRENT_SOURCE_DIR})

qt_standard_project_setup()

# GUARDIA ANTI-REGRESSIONE: script_guide.html è già sparito più volte da
# resources.qrc (rimozioni accidentali durante l'editing delle risorse), e il
# link "GLSL Script Writing Guide" nella documentazione muore in SILENZIO.
# Meglio un errore di build chiaro. CONFIGURE_DEPENDS fa rieseguire la
# configure (e quindi il controllo) a ogni modifica del .qrc.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS resources.qrc)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/resources.qrc" _qrc_content)
if(NOT _qrc_content MATCHES "script_guide\\.html")
    message(FATAL_ERROR
        "resources.qrc non contiene <file>docs/script_guide.html</file>: il link "
        "'GLSL Script Writing Guide' nella documentazione sarebbe morto. "
        "Rigenera il .qrc con update_resources.py (STATIC_FILES).")
endif()

# Stessa guardia per le pagine delle finestre Help > Mouse & Touch e Help >
# Game Controller (ControlsWindow::pageUrl): senza, le finestre si aprono
# VUOTE, senza alcun errore. Successo coi DMG del 2026-11-30: il .qrc
# rigenerato da update_resources.py, che non le elencava, le aveva perse.
foreach(_page controls_mouse.html controls_controller.html)
    string(FIND "${_qrc_content}" "<file>docs/${_page}</file>" _pos)
    if(_pos EQUAL -1)
        message(FATAL_ERROR
            "resources.qrc non contiene <file>docs/${_page}</file>: la finestra "
            "dei comandi del menu Help si aprirebbe vuota. "
            "Rigenera il .qrc con update_resources.py (STATIC_FILES).")
    endif()
endforeach()

# Stessa guardia per i capitoli del manuale: documentation.html è ormai solo
# l'INDICE, e ogni voce punta a un doc_*.html. Se uno di questi non finisce nel
# .qrc la sua voce di indice apre una pagina vuota, senza alcun errore visibile.
# I capitoli si LEGGONO dall'indice, come fa update_resources.py, invece di
# stare in una lista a mano: quella di prima aveva perso "scenes" e nell'app il
# capitolo 15 usciva vuoto senza che la build se ne accorgesse.
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS docs/documentation.html)
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/docs/documentation.html" _doc_index)
string(REGEX MATCHALL "href=\"doc_[A-Za-z0-9_-]+\\.html\"" _doc_links "${_doc_index}")
if(NOT _doc_links)
    message(FATAL_ERROR
        "docs/documentation.html non contiene link a doc_*.html: l'indice del "
        "manuale e' cambiato forma e questa guardia non vede piu' i capitoli.")
endif()
foreach(_link IN LISTS _doc_links)
    string(REGEX REPLACE "^href=\"(.*)\"$" "\\1" _page "${_link}")
    string(FIND "${_qrc_content}" "<file>docs/${_page}</file>" _pos)
    if(_pos EQUAL -1)
        message(FATAL_ERROR
            "resources.qrc non contiene <file>docs/${_page}</file>: la voce "
            "corrispondente nell'indice della documentazione aprirebbe una pagina "
            "vuota. Rigenera il .qrc con update_resources.py.")
    endif()
endforeach()
unset(_doc_index)
unset(_doc_links)
unset(_page)
unset(_pos)

# I PRESET DI FABBRICA: l'app contiene solo i file ELENCATI in resources.qrc,
# rcc non guarda la cartella. Un preset messo in presets/ e non elencato
# compilava lo stesso, in silenzio, e Restore Factory Presets non lo installava
# mai (la texture Fine Grain, 2026-11-16); uno elencato e poi cancellato fermava
# rcc con un "Cannot find file" che non dice cosa fare. La cartella e il .qrc
# devono coincidere: se no la build si ferma, coi file e il comando. Con
# CONFIGURE_DEPENDS la cartella si riguarda a ogni build, quindi anche un file
# aggiunto o tolto senza toccare il .qrc rifa' il controllo. Le cartelle sono
# quelle di update_resources.py (RESOURCE_GROUPS, "/library"), che come lui
# salta i file nascosti (.DS_Store) e i segnaposti .deleted dei preset tolti
# nell'app: tenerle allineate.
# 2.0: anche le scene (update_resources.py le elenca, Restore Factory le copia).
set(_preset_dirs surfaces textures records sounds scenes)
set(_presets_on_disk)
foreach(_dir IN LISTS _preset_dirs)
    file(GLOB_RECURSE _found CONFIGURE_DEPENDS LIST_DIRECTORIES false
         RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" "${CMAKE_CURRENT_SOURCE_DIR}/presets/${_dir}/*")
    foreach(_f IN LISTS _found)
        get_filename_component(_name "${_f}" NAME)
        if(NOT _name MATCHES "^\\." AND NOT _name MATCHES "\\.deleted$")
            list(APPEND _presets_on_disk "${_f}")
        endif()
    endforeach()
endforeach()
string(REGEX MATCHALL "<file>presets/[^<]*</file>" _qrc_presets "${_qrc_content}")
list(TRANSFORM _qrc_presets REPLACE "^<file>(.*)</file>$" "\\1")
set(_not_in_qrc ${_presets_on_disk})
set(_not_on_disk ${_qrc_presets})
if(_qrc_presets)
    list(REMOVE_ITEM _not_in_qrc ${_qrc_presets})
endif()
if(_presets_on_disk)
    list(REMOVE_ITEM _not_on_disk ${_presets_on_disk})
endif()
if(_not_in_qrc OR _not_on_disk)
    list(JOIN _not_in_qrc "\n  + " _list_added)
    list(JOIN _not_on_disk "\n  - " _list_removed)
    set(_msg "La cartella presets e resources.qrc non coincidono.\n")
    if(_not_in_qrc)
        string(APPEND _msg "Nella cartella ma non nel .qrc (Restore Factory Presets non li installerebbe):\n  + ${_list_added}\n")
    endif()
    if(_not_on_disk)
        string(APPEND _msg "Nel .qrc ma non nella cartella:\n  - ${_list_removed}\n")
    endif()
    string(APPEND _msg "Rigenera il .qrc dalla cartella:  python3 update_resources.py")
    message(FATAL_ERROR "${_msg}")
endif()
unset(_preset_dirs)
unset(_presets_on_disk)
unset(_qrc_presets)
unset(_not_in_qrc)
unset(_not_on_disk)
unset(_qrc_content)

qt_add_executable(SurfaceExplorer
    resources.qrc

    # --- MAIN & UI ---
    main.cpp
    mainwindow.cpp
    mainwindow.h
    mainwindow.ui
    # MainWindow divisa per argomento: stessa classe, un file per area
    # (intestazione privata comune mainwindow_p.h).
    mainwindow_p.h
    scenestate.h
    mainwindow_scene.cpp
    mainwindow_state.cpp
    mainwindow_objects.cpp
    mainwindow_equations.cpp
    mainwindow_run.cpp
    mainwindow_motion.cpp
    mainwindow_drive.cpp
    mainwindow_volume.cpp
    mainwindow_texture.cpp
    mainwindow_render.cpp
    mainwindow_script.cpp
    mainwindow_library.cpp
    mainwindow_hint.cpp
    # Classi estratte da MainWindow (stato e interfaccia propri).
    scenehintoverlay.cpp
    scenehintoverlay.h
    docsearch.cpp
    docsearch.h
    camerapaths.cpp
    camerapaths.h
    cameradrive.cpp
    cameradrive.h
    drivecollision.cpp
    drivecollision.h
    pathreshape.cpp
    pathreshape.h
    texturecode.cpp
    texturecode.h
    texthelpers.h
    libraryfolders.cpp
    libraryfolders.h
    librarytreefocus.cpp
    librarytreefocus.h
    librarytreewidget.cpp
    librarytreewidget.h

    # --- ENGINE & PARSING ---
    surfaceengine.cpp
    surfaceengine.h
    expressionparser.h

    # --- RENDERING & GL ---
    glwidget.cpp
    glwidget_object.cpp
    glwidget_drive.cpp
    glwidget_volume.cpp
    glwidget.h
    surfaceobject.h
    geometrybuilder.cpp
    geometrybuilder.h
    # Lo spazio iperbolico H3 (punti, isometrie, carte).
    hyperbolicspace.cpp
    hyperbolicspace.h
    # Lo spazio sferico S3 (punti, isometrie, carte, doppia immagine).
    sphericalspace.cpp
    sphericalspace.h
    # I tipi comuni ai due (vettori, matrici 4x4) e la camera delle scene
    # curve, scritta una volta per H3 e S3.
    space4.h
    curvedspace.cpp
    curvedspace.h



    # --- UTILITIES & INPUT ---
    uistylemanager.cpp
    uistylemanager.h
    inputhandler.cpp
    inputhandler.h
    gamepad.cpp
    gamepad.h
    controlswindow.cpp
    controlswindow.h

    # --- NUOVO MANAGER UNIFICATO ---
    librarymanager.cpp
    librarymanager.h
    shaders/common.glsl


    shaders/surface.frag
    shaders/surface.vert

    docs/documentation.html
    synthesizer.h
    synthesizer.cpp
    update_resources.py
    glsltranslator.h
    glsltranslator.cpp
    videorecorder.h
    videorecorder.cpp
    imagecapture.h
    imagecapture.cpp
    sphericalvideo.h
    sphericalvideo.cpp
    librarymenucontroller.h
    librarymenucontroller.cpp
    presetserializer.h
    presetserializer.cpp
    libraryfileoperations.h
    libraryfileoperations.cpp
    librarydragdrophandler.h
    librarydragdrophandler.cpp
    audiocontroller.h
    audiocontroller.cpp
    statusbarscroller.h
    statusbarscroller.cpp
    icon.icns
    $<$<PLATFORM_ID:Windows>:${CMAKE_CURRENT_SOURCE_DIR}/app.rc>
    $<$<PLATFORM_ID:iOS>:${CMAKE_CURRENT_SOURCE_DIR}/Assets.xcassets>
    shaders/raymarch_template.txt
    geodesiccalculator.h
    geodesiccalculator.cpp
    tubecurvesampler.h
    tubecurvesampler.cpp
    inputvalidator.h
    inputvalidator.cpp
    shaders/geodesic.glsl

)

set_source_files_properties(docs/documentation.html PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
set_source_files_properties(icon.icns PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

# Col generatore Xcode (iPhone, iPad, Mac App Store) una build interrotta puo'
# lasciare le risorse vuote, e l'app esce senza: rcc passa da rcc_atomic.sh, che
# non lascia file a meta'. Ninja non ne ha bisogno: cancella da se' cio' che un
# comando interrotto ha lasciato.
if(CMAKE_GENERATOR STREQUAL "Xcode")
    get_target_property(SE_RCC Qt6::rcc LOCATION)
    configure_file(rcc_atomic.sh.in "${CMAKE_CURRENT_BINARY_DIR}/rcc_atomic.sh" @ONLY)
    file(CHMOD "${CMAKE_CURRENT_BINARY_DIR}/rcc_atomic.sh"
         PERMISSIONS OWNER_READ OWNER_WRITE OWNER_EXECUTE)
    set_target_properties(SurfaceExplorer PROPERTIES
        AUTORCC_EXECUTABLE "${CMAKE_CURRENT_BINARY_DIR}/rcc_atomic.sh")
endif()

# 🔹 Collega le librerie Qt
target_link_libraries(SurfaceExplorer PRIVATE
    Qt6::Core
    Qt6::Gui
    Qt6::GuiPrivate
    Qt6::Widgets
    Qt6::Concurrent
    Qt6::Network
    Qt6::Multimedia
    Qt6::ShaderTools
    Qt6::ShaderToolsPrivate
    Qt6::Concurrent
)

# Versione marketing disponibile al C++ (la stampa il dialogo About). Definita
# qui, FUORI dai rami di piattaforma, cosi' vale anche su Windows/Linux/Android
# e non solo nel ramo APPLE dove stanno le proprieta' del bundle.
target_compile_definitions(SurfaceExplorer PRIVATE
    APP_VERSION="${PROJECT_VERSION}"
)

# =========================================================
# CONFIGURAZIONE PIATTAFORMA (iOS Device vs macOS)
# =========================================================

if (IOS OR CMAKE_SYSTEM_NAME STREQUAL "iOS")
    message(STATUS "Configuring for iOS Device...")
    set_target_properties(SurfaceExplorer PROPERTIES QT_PLUGINS "darwinmediaplugin")
    qt_import_plugins(SurfaceExplorer
        INCLUDE Qt6::QDarwinMediaPlugin
        EXCLUDE Qt6::QFFmpegMediaPlugin
    )
    # 1. FORZATURA GLOBALE DELLA FIRMA (Ferma il bulldozer di CMake)
    # TEAM: deve essere quello dei PROFILI DI PROVISIONING installati, non
    # quello del certificato "Apple Development". Sono due team diversi:
    #   BAPKX72394 = Apple Distribution GAETANO MOSCHETTI -> e' il team dei
    #                profili (compreso "iOS Team Store Provisioning Profile"),
    #                l'unico con cui si puo' archiviare per TestFlight;
    #   AJ655XKJR8 = Apple Development adenio@libero.it -> team SENZA alcun
    #                profilo per questo bundle id.
    # Con AJ655XKJR8 l'archive fallisce con "No Account for Team" +
    # "No profiles for 'com.dioscorid.surfaceexplorer' were found".
    set(CMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "BAPKX72394")
    set(CMAKE_XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Automatic")
    set(CMAKE_XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "com.dioscorid.surfaceexplorer")
    # 2. Architettura e Versione
    set(CMAKE_OSX_ARCHITECTURES "arm64")
    # iOS 18: il minimo dei framework di Qt 6.12 (minos 18.0). Piu' basso, l'App
    # Store installerebbe l'app su sistemi dove non parte.
    set(CMAKE_OSX_DEPLOYMENT_TARGET "18.0")
    # 3. Proprietà dell'App
    set_target_properties(SurfaceExplorer PROPERTIES
        MACOSX_BUNDLE TRUE
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
        MACOSX_BUNDLE_GUI_IDENTIFIER "com.dioscorid.surfaceexplorer"
        MACOSX_BUNDLE_BUNDLE_NAME "Surface Explorer"
        XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info.plist"
        VERSION "${PROJECT_VERSION}"
        MACOSX_BUNDLE_BUNDLE_VERSION "62"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        XCODE_ATTRIBUTE_CURRENT_PROJECT_VERSION "62"
        XCODE_ATTRIBUTE_MARKETING_VERSION "${PROJECT_VERSION}"
    )

    # --- App icon via Asset Catalog ---
    # Copia Assets.xcassets nelle Resources del bundle; Xcode lo compila in
    # Assets.car automaticamente. ASSETCATALOG_COMPILER_APPICON_NAME dice a
    # iOS quale icon-set usare come app icon.
    set_source_files_properties(${CMAKE_CURRENT_SOURCE_DIR}/Assets.xcassets
        PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
    set_target_properties(SurfaceExplorer PROPERTIES
        XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIcon"
    )

    # 4. Framework di Sistema iOS
    target_link_libraries(SurfaceExplorer PRIVATE
        "-framework Foundation"
        "-framework UIKit"
        "-framework Metal"
        "-framework QuartzCore"
        "-framework CoreGraphics"
    )

elseif (APPLE)
    # BUNDLE ID DIVERSO PER I DUE CANALI MACOS.
    #
    # DMG (Developer ID) e App Store escono dallo STESSO target e finivano con lo
    # stesso identificatore: per launchd, il Dock e TCC erano LA STESSA
    # applicazione, pur essendo due bundle distinti in /Applications.
    # Conseguenze MISURATE con le due installate insieme:
    #  - condividevano il file di preferenze, quindi NON potevano puntare a
    #    librerie diverse: l'ultima che scriveva libraryRootPath vinceva, e
    #    l'altra si ritrovava la libreria cambiata sotto i piedi;
    #  - il Dock non riusciva a portare avanti la seconda: cliccando l'icona il
    #    sistema considerava l'app gia' in esecuzione e non attivava nulla --
    #    sembrava che "non si aprisse", mentre il processo era vivo e sano
    #    (sample: fermo in mach_msg dentro il run loop, cioe' inattivo).
    #
    # SI RINOMINA IL CANALE DMG, non l'altro: l'id dell'App Store e' l'identita'
    # registrata su App Store Connect e legata alle build gia' su TestFlight;
    # cambiarlo richiederebbe un nuovo record e un nuovo provisioning. Il DMG lo
    # distribuisce l'utente per conto proprio, quindi un id nuovo non rompe
    # nulla a valle (chi aggiorna ritrova le preferenze azzerate: la libreria si
    # ripunta da "Change Library Folder...").
    #
    # IL DISCRIMINANTE E' IL GENERATORE, che e' gia' cio' che separa i due
    # canali: il Mac App Store passa da `xcodebuild` col generatore Xcode
    # (release_testflight_mac.sh), il DMG dalla build normale Ninja/Makefile
    # (release_macos.sh, che firma build/Desktop_Qt_6_10-Release). Non si e'
    # usata una option() perche' andrebbe ricordata a ogni configure manuale: e'
    # esattamente il tipo di passo che si dimentica, e il sintomo tornerebbe
    # silenzioso.
    # ECCEZIONE: SE_APPSTORE_ID forza l'identita' App Store anche senza Xcode.
    # Serve a test_sandbox_local.sh, che compila con Ninja/Makefile ma firma con
    # gli entitlements dell'App Store per provare la sandbox in locale: quella
    # build DEVE avere l'id App Store, altrimenti simula il canale sbagliato.
    # MISURATO senza questa eccezione: l'app di test nasceva con l'id "...dmg",
    # quindi --reset azzerava il container e il dominio dell'App Store mentre
    # l'app leggeva e scriveva quelli del DMG -- il reset sembrava non
    # funzionare e la libreria si riapriva sul percorso precedente. In piu' i
    # due bundle con lo stesso id (test e /Applications) si contendevano
    # l'attivazione, da cui l'icona nel Dock sostituita da un'altra copia.
    # La 2.x DMG ha un'identita' PROPRIA (id "...surfaceexplorer2.dmg" e nome "Surface
    # Explorer v2") per poter stare in Applicazioni accanto alla 1.x: con lo stesso id e lo
    # stesso nome le due app erano la stessa applicazione per launchd, il Dock e TCC, e
    # una sostituiva l'altra. La "v" serve: senza si confonderebbe con "SurfaceExplorer
    # 2", la copia TestFlight in Applicazioni accanto a SurfaceExplorer.app (il "2" lo
    # aggiunge macOS alla cartella). Il suffisso ".dmg" resta: main.cpp lo usa per
    # riconoscere il canale, e il numero dopo "surfaceexplorer" per scegliere il dominio
    # delle impostazioni.
    # LE MINORI DOPO LA .0 HANNO UN'IDENTITA' LORO (dal 2026-11-07, chiesto
    # dall'utente): la 2.1 e' "Surface Explorer v2.1", id "...surfaceexplorer21.dmg", e
    # sta in Applicazioni ACCANTO alla 2.0 invece di sostituirla. Prima il nome portava
    # solo la major, apposta perche' la 2.1 aggiornasse la 2.0. La .0 tiene il nome e
    # l'id di sempre ("Surface Explorer v2", "...surfaceexplorer2.dmg"). Il ramo v2.1
    # (le scene in H3) e' confluito nella 2.0 il 2026-11-09 senza uscire come 2.1:
    # la 2.0 installata ha tenuto la sua identita'.
    # Al primo avvio la 2.1 copia le impostazioni della 2.0 (main.cpp).
    if (CMAKE_GENERATOR STREQUAL "Xcode" OR SE_APPSTORE_ID)
        set(SE_MACOS_BUNDLE_ID "com.dioscorid.surfaceexplorer")        # App Store
        set(SE_MACOS_BUNDLE_NAME "Surface Explorer")
    elseif (PROJECT_VERSION_MINOR EQUAL 0)                              # Developer ID, x.0
        set(SE_MACOS_BUNDLE_ID "com.dioscorid.surfaceexplorer${PROJECT_VERSION_MAJOR}.dmg")
        set(SE_MACOS_BUNDLE_NAME "Surface Explorer v${PROJECT_VERSION_MAJOR}")
    else()                                                              # Developer ID, x.y
        set(SE_MACOS_BUNDLE_ID
            "com.dioscorid.surfaceexplorer${PROJECT_VERSION_MAJOR}${PROJECT_VERSION_MINOR}.dmg")
        set(SE_MACOS_BUNDLE_NAME "Surface Explorer v${PROJECT_VERSION_MAJOR}.${PROJECT_VERSION_MINOR}")
    endif()

    # --- CONFIGURAZIONE NOME APP MACOS ---
    set_target_properties(SurfaceExplorer PROPERTIES
        MACOSX_BUNDLE TRUE

        # 0. PLIST DEDICATO AL MAC — non Info.plist, che e' quello iOS.
        # Quello dichiara LSRequiresIPhoneOS=true e porta chiavi UIKit
        # (UILaunchScreen, orientamenti, status bar) prive di senso qui; in piu'
        # gli manca LSApplicationCategoryType, obbligatoria sul Mac App Store:
        # senza, Distribute App fallisce con "The product archive is invalid".
        MACOSX_BUNDLE_INFO_PLIST "${CMAKE_CURRENT_SOURCE_DIR}/Info-macos.plist"

        # 1. Nome nella BARRA DEI MENU (Accanto alla Mela )
        # (nel DMG il nome porta la major: vedi SE_MACOS_BUNDLE_NAME; Info-macos.plist
        # lo legge da MACOSX_BUNDLE_BUNDLE_NAME)
        MACOSX_BUNDLE_BUNDLE_NAME "${SE_MACOS_BUNDLE_NAME}"

        # 2. Nome dell'icona nel Launchpad/Dock
        MACOSX_BUNDLE_DISPLAY_NAME "${SE_MACOS_BUNDLE_NAME}"

        # 3. Nome del file fisico (.app)
        OUTPUT_NAME "SurfaceExplorer"

        # 4. Identificativo univoco (diverso fra DMG e App Store: vedi sopra)
        MACOSX_BUNDLE_GUI_IDENTIFIER "${SE_MACOS_BUNDLE_ID}"

        # 5. Icona (TUTTO MINUSCOLO!)
        MACOSX_BUNDLE_ICON_FILE "icon.icns"
    )

# Copia documentation.html dentro l'app (risorsa)
    set_source_files_properties(docs/documentation.html PROPERTIES MACOSX_PACKAGE_LOCATION Resources)

    # --- CANALE MAC APP STORE (xcodebuild archive) ---
    # Serve SOLO al generatore Xcode, usato da release_testflight_mac.sh: la
    # build normale (Ninja/Makefile, DMG Developer ID) ignora questi attributi
    # e non cambia comportamento.
    #
    # Gli stessi valori esistono nel ramo iOS qui sopra, ma erano CHIUSI dentro
    # if(IOS): senza duplicarli qui, l'archive macOS non troverebbe team ne'
    # bundle version e fallirebbe la firma automatica.
    # Stesso team del ramo iOS: quello dei profili installati (vedi il commento
    # esteso li' sopra). Se cambia, va cambiato in ENTRAMBI i punti.
    set(CMAKE_XCODE_ATTRIBUTE_DEVELOPMENT_TEAM "BAPKX72394")
    set(CMAKE_XCODE_ATTRIBUTE_CODE_SIGN_STYLE "Automatic")
    # Dalla stessa variabile del bundle id qui sopra, non da una seconda
    # costante: sotto Xcode vale "com.dioscorid.surfaceexplorer" (l'identita'
    # registrata su App Store Connect), e i due punti non possono divergere.
    set(CMAKE_XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${SE_MACOS_BUNDLE_ID}")

    set_target_properties(SurfaceExplorer PROPERTIES
        # Build number e versione marketing: il build number lo incrementa
        # release_testflight_mac.sh; Info-macos.plist li legge da qui.
        MACOSX_BUNDLE_BUNDLE_VERSION "62"
        MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
        XCODE_ATTRIBUTE_CURRENT_PROJECT_VERSION "62"
        XCODE_ATTRIBUTE_MARKETING_VERSION "${PROJECT_VERSION}"

        # Sandbox: obbligatoria sull'App Store. Xcode firma con questi
        # entitlements durante l'archive, senza passare da codesign a mano.
        XCODE_ATTRIBUTE_CODE_SIGN_ENTITLEMENTS
            "${CMAKE_CURRENT_SOURCE_DIR}/ExC/Mac/macos_appstore.entitlements"
    )

elseif (UNIX AND NOT ANDROID)
    # Impostiamo il nome dell'eseguibile finale (tutto minuscolo per standard Linux)
    set_target_properties(SurfaceExplorer PROPERTIES OUTPUT_NAME "surface-explorer")

    # Salva i percorsi delle librerie Qt dentro l'eseguibile per farlo avviare dal menu
        set_target_properties(SurfaceExplorer PROPERTIES
            INSTALL_RPATH "${CMAKE_PREFIX_PATH}/lib"
            INSTALL_RPATH_USE_LINK_PATH TRUE
        )

    # 1. Installa l'eseguibile in /usr/local/bin
    install(TARGETS SurfaceExplorer DESTINATION bin)

    # 2. Installa il file .desktop per il menu
    install(FILES SurfaceExplorer.desktop DESTINATION share/applications)

    # 3. Installa l'icona in tutte le dimensioni standard hicolor
    # (Icon=surface-explorer nel file .desktop cerca surface-explorer.png
    # nella cartella corrispondente alla risoluzione richiesta dal DE)
    foreach(_size 16 22 24 32 48 64 128 256 512)
        install(FILES linux-icons/icon_${_size}.png
            DESTINATION share/icons/hicolor/${_size}x${_size}/apps
            RENAME surface-explorer.png)
    endforeach()
endif()

# =========================================================
# CONFIGURAZIONE ORIENTAMENTO E FIRMA (FIX DEFINITIVO)
# =========================================================

if(ANDROID)
    # Imposta la cartella sorgente per il pacchetto Android (dove sta il Manifest)
    set_property(TARGET SurfaceExplorer PROPERTY QT_ANDROID_PACKAGE_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/android")

    # Configurazioni specifiche per l'APK
    set_target_properties(SurfaceExplorer PROPERTIES
        QT_ANDROID_VERSION_NAME "1.0"
        QT_ANDROID_VERSION_CODE 1
        QT_ANDROID_TARGET_SDK_VERSION 34
        QT_ANDROID_MIN_SDK_VERSION 26
    )
endif()

# --- CONFIGURAZIONE NATIVA PER REGISTRAZIONE VIDEO SU iOS ---
if(IOS)
    # Aggiunge i file Objective-C++ alla compilazione
    target_sources(SurfaceExplorer PRIVATE
        nativevideoencoder.h
        nativevideoencoder_ios.mm
        ioseditmenu.h
        ioseditmenu.mm
    )

    # 1. Framework Apple e librerie di compressione necessarie a FFmpeg
    target_link_libraries(SurfaceExplorer PRIVATE
        "-framework AVFoundation"
        "-framework CoreVideo"
        "-framework CoreMedia"
        "-framework UIKit"
        "-framework Foundation"
        "-framework VideoToolbox"
        "-framework AudioToolbox"
        "-framework Security"
        "-lbz2"
        "-lz"
        "-liconv"
    )

    # 2. Troviamo dinamicamente la cartella "lib" di Qt 6.10
    get_target_property(QT_CORE_LOC Qt6::Core LOCATION)
    get_filename_component(QT_FRAMEWORK_DIR "${QT_CORE_LOC}" DIRECTORY)
    get_filename_component(QT_LIB_DIR "${QT_FRAMEWORK_DIR}" DIRECTORY)
endif()

# --- CONFIGURAZIONE NATIVA PER REGISTRAZIONE VIDEO SU macOS ---
# L'encoder AVFoundation sostituisce ffmpeg su TUTTO macOS (non solo nella build
# App Store): sotto sandbox non si possono lanciare eseguibili esterni al bundle,
# e ffmpeg-kit-full-gpl non e' incorporabile (GPL incompatibile con l'App Store).
if(APPLE AND NOT IOS)
    # Il minimo di macOS, fisso: senza, il dmg prende la versione del Mac che compila
    # (solo Xcode eredita il minimo da Qt). 14.4 e' il minimo dei framework di
    # Qt 6.12 (minos 14.4): piu' basso, l'app si installerebbe su sistemi dove non
    # parte. Stesso valore per dmg e App Store, e per LSMinimumSystemVersion
    # (Info-macos.plist).
    set(CMAKE_OSX_DEPLOYMENT_TARGET "14.4")

    target_sources(SurfaceExplorer PRIVATE
        nativevideoencoder.h
        nativevideoencoder_mac.mm
    )

    target_link_libraries(SurfaceExplorer PRIVATE
        "-framework AVFoundation"
        "-framework CoreVideo"
        "-framework CoreMedia"
        "-framework Foundation"
        "-framework VideoToolbox"
    )
endif()

# --- TEST INTERNI (round-trip dei preset, orologi, scenari d'uso, immagini) ---
# Solo nelle build Debug desktop: sono la rete di sicurezza di chi sviluppa
# (ExC/Mac/Test/*.sh li lanciano sulla build Debug) e nei binari distribuiti
# sarebbero solo peso, piu' quattro opzioni da riga di comando che nessun utente
# deve avere. Le build di rilascio restano fuori da sole: Release di Qt Creator
# e, per l'App Store, il generatore Xcode (multi-config: CMAKE_BUILD_TYPE e'
# vuoto). Su iOS/Android main.cpp non li ha mai chiamati.
# SE_SELF_TESTS e' cio' che main.cpp guarda per agganciarli.
# L'opzione omonima li mette anche in una build OTTIMIZZATA: e' build/Tests,
# quella che usano gli script (piu' veloce della Debug, e separata dalle
# cartelle Debug e Release di Qt Creator). Spenta di default: le build di
# rilascio restano senza test.
option(SE_SELF_TESTS "Test interni anche in una build non Debug (build/Tests)" OFF)
if((CMAKE_BUILD_TYPE STREQUAL "Debug" OR SE_SELF_TESTS) AND NOT ANDROID AND NOT IOS)
    target_sources(SurfaceExplorer PRIVATE
        presetroundtrip.h
        presetroundtrip.cpp
        clocktest.h
        clocktest.cpp
        scenariotest.h
        scenariotest.cpp
        scenariotest_drive.cpp
        scenariotest_volume.cpp
        scenariotest_halfspace.cpp
        scenariotest_lattice.cpp
        imagetest.h
        imagetest.cpp
        testactivity.h
        testactivity.mm
        shadercompilelog.h
    )
    # Fuori da Apple il .mm e' il solo ripiego vuoto: va compilato come C++.
    if(NOT APPLE)
        set_source_files_properties(testactivity.mm PROPERTIES LANGUAGE CXX)
    endif()
    target_compile_definitions(SurfaceExplorer PRIVATE SE_SELF_TESTS)
    # Il nucleo di H3 si prova da solo, senza finestra ne' Qt: hyperbolic-test.sh.
    add_executable(hyperbolic-test hyperbolictest.cpp hyperbolicspace.cpp hyperbolicspace.h)
    set_target_properties(hyperbolic-test PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
    # Il nucleo di S3, lo stesso: spherical-test.sh.
    add_executable(spherical-test sphericaltest.cpp sphericalspace.cpp sphericalspace.h)
    set_target_properties(spherical-test PROPERTIES AUTOMOC OFF AUTOUIC OFF AUTORCC OFF)
endif()

# --- SECURITY-SCOPED BOOKMARK (solo canale App Store, ma compilato ovunque) ---
# Il .mm ha una sezione macOS e un fallback no-op per le altre piattaforme,
# cosi' i punti di chiamata non hanno #ifdef. Fuori da Apple va forzato a C++,
# altrimenti il compilatore lo tratta come Objective-C++ e non compila.
target_sources(SurfaceExplorer PRIVATE
    securitybookmark.h
    securitybookmark.mm
)
if(NOT APPLE)
    set_source_files_properties(securitybookmark.mm PROPERTIES LANGUAGE CXX)
endif()

# --- IL PAD (gamepad.h) ---
# Su macOS, iPadOS e iOS il backend e' il framework GameController. Altrove il
# .mm va compilato come C++, come sopra: su Linux e Windows usa SDL3 se c'e',
# altrimenti resta il ripiego senza pad. Fedora: sudo dnf install SDL3-devel.
# Windows: il pacchetto SDL3-devel-*-mingw.zip di libsdl-org/SDL, estratto in
# %USERPROFILE%\Tools\SDL3-<versione>. Lo si cerca da qui e non con una
# variabile della cache: Qt Creator rimette la sua e la perde, in silenzio.
target_sources(SurfaceExplorer PRIVATE
    gamepad_backend.mm
)
if(APPLE)
    target_link_libraries(SurfaceExplorer PRIVATE "-framework GameController")
else()
    set_source_files_properties(gamepad_backend.mm PROPERTIES LANGUAGE CXX)
    if((UNIX AND NOT ANDROID) OR WIN32)
        set(_sdl3_hints)
        if(WIN32)
            file(TO_CMAKE_PATH "$ENV{USERPROFILE}" _home)
            file(GLOB _sdl3_hints "${_home}/Tools/SDL3-*/SDL3-*/x86_64-w64-mingw32")
        endif()
        find_package(SDL3 CONFIG QUIET HINTS ${_sdl3_hints})
        if(SDL3_FOUND)
            target_link_libraries(SurfaceExplorer PRIVATE SDL3::SDL3)
            target_compile_definitions(SurfaceExplorer PRIVATE SE_GAMEPAD_SDL3)
            message(STATUS "Pad: SDL3 ${SDL3_VERSION}")
            # Su Windows la DLL sta accanto all'exe: senza, l'app non parte.
            # Da li' la prende anche make_standalone.ps1 (windeployqt non la vede).
            if(WIN32 AND TARGET SDL3::SDL3-shared)
                add_custom_command(TARGET SurfaceExplorer POST_BUILD
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different
                        $<TARGET_FILE:SDL3::SDL3-shared> $<TARGET_FILE_DIR:SurfaceExplorer>
                    VERBATIM)
            endif()
        else()
            message(WARNING "SDL3 non trovato: l'app si compila SENZA il supporto del pad")
        endif()
    endif()
endif()
