#ifndef MAINWINDOW_H
#define MAINWINDOW_H

#include <QJsonArray>
#include <QMainWindow>
#include <QSet>
#include <QLabel>
#include <QColor>
#include <functional>
#include <optional>
#include <array>
#include <QButtonGroup>
#include <QProgressBar>
#include <QFileSystemWatcher>
#include <QHash>
#include <QMap>
#include <QJsonValue>

#include "glwidget.h"
#include "scenestate.h"
#include "camerapaths.h"
class CameraDrive;
#include "pathreshape.h"
#include "texturecode.h"
#include "libraryfolders.h"
#include "librarytreefocus.h"
#include "librarymanager.h"
#include "synthesizer.h"

class QLineEdit;
class QSlider;
class QScrollArea;
class QPushButton;
class QCheckBox;
class QComboBox;
class QGroupBox;
class QRadioButton;
class QLabel;
class QTimer;
class QTreeWidget;
class QTreeWidgetItem;
class QListWidget;
class QDoubleSpinBox;
class QDockWidget;
class QAction;
class QMenu;
class SceneHintOverlay;
class Gamepad;
enum class GamepadButton : int;
class QMenuBar;
class VideoRecorder;
class LibraryMenuController;
class PresetSerializer;
class LibraryFileOperations;
class LibraryDragDropHandler;
class AudioController;
class QJsonObject;

QT_BEGIN_NAMESPACE
namespace Ui { class MainWindow; }
QT_END_NAMESPACE

class MainWindow : public QMainWindow
{
    Q_OBJECT
    friend class VideoRecorder;
    friend class LibraryMenuController;
    friend class PresetSerializer;
    friend class LibraryFileOperations;
    friend class LibraryDragDropHandler;
    friend class AudioController;
    friend class DesktopInputFilter;
    friend class MobileInputFilter;
    friend class PresetRoundTrip;   // test di andata e ritorno dei preset
    friend class ClockTest;         // test degli orologi di animazione
    friend class ScenarioTest;      // test degli scenari d'uso
    friend class ImageTest;         // test delle immagini dei preset

    // I TIPI DELLA SCENA vivono in scenestate.h (le classi estratte da
    // MainWindow li usano senza includere questa intestazione); qui i nomi
    // storici, MainWindow::SceneState & co.
    using DiscreteRange = ::DiscreteRange;
    using EquationTexts = ::EquationTexts;
    using EqField = ::EqField;
    using ImplicitTexts = ::ImplicitTexts;
    using RmField = ::RmField;
    using ConstantTexts = ::ConstantTexts;
    using ConstField = ::ConstField;
    using LimitTexts = ::LimitTexts;
    using PathTexts = ::PathTexts;
    using TubeTexts = ::TubeTexts;
    using TubeField = ::TubeField;
    using CameraPathMode = ::CameraPathMode;
    using SceneState = ::SceneState;

public:
    // CHE COSA sta per essere perso: decide sia quando chiedere sia dove il
    // dialogo di salvataggio si apre. Vedi confirmDiscardUnsaved.
    // NB: dichiarato QUI, non accanto alla funzione che lo usa: quella vive in
    // una sezione slot, dove moc rifiuta le dichiarazioni di tipo (stesso
    // motivo di RunOutcomeGuard), e un tipo usato in una firma deve comunque
    // essere gia' noto al compilatore in quel punto.
    enum DiscardScope {
        ScopeScene,     // tutta la scena (altro preset, default, NEW, cambio modalita')
        ScopeTexture,   // la sola texture (se ne sta caricando un'altra)
        ScopeSound      // il solo suono
    };

    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow();

    // La larghezza che fa entrare tutta la barra di stato, barra di avanzamento
    // del REC compresa: main.cpp ci apre la finestra (dove lo schermo basta).
    int statusBarFullWidth() const;

    AudioController *m_audioController;


private slots:
    // ==========================================================
    // UI & STATE MANAGEMENT
    // ==========================================================
    void switchToMainMode();
    void switchTo3DMode();
    void switchTo4DMode();
    void update4DButtonState();
    void updateRenderState();
    // Slider trasparenza su campo implicito a prodotto: tooltip al caricamento (slider
    // abilitato), riabilitazione tornando a un campo sano. Il blocco+popup avviene al
    // TOCCO utente in onAlphaSliderMovedIllCheck. Vedi definizioni in .cpp.
    void syncImplicitAlphaSlider(bool isImplicitMode, bool newSurface = false);
    void onAlphaSliderMovedIllCheck(int value);
    // SOLO ANDROID: popup di avviso (NON blocca) al primo tocco dell'alpha su una
    // superficie implicita la cui trasparenza puo' degradare (Gyroid, script RM).
    void onAlphaSliderMovedWarnCheck();
    void applyModeDependentStepUI(bool isImplicit);
    // Pulizia totale + superficie di default della modalita' indicata (0 =
    // parametrico, 1 = ray marching). Gestore di tabModeSelector::currentChanged,
    // richiamato anche dal clic sulla linguetta GIA' attiva ("ricomincia da
    // capo"): unica sede del reset di modalita', mai duplicarne il contenuto.
    void applyModeTabReset(int index);
    // Il corpo di applyModeTabReset, parametrizzato sulla superficie finale.
    // loadDefaultSurface = true  -> comportamento storico (toro/sfera a schermo);
    //                    = false -> SCENA VUOTA: stessa identica pulizia, ma i
    //                      campi restano vuoti e non si compila/carica nulla
    //                      (tasto New). La configurazione di MODALITA' (engine
    //                      mode, label e range di S/Steps) e il reset della VISTA
    //                      girano in entrambi i casi: senza, la scena vuota
    //                      resterebbe con slider etichettati e tarati sull'altra
    //                      modalita'. Unica sede del reset: mai duplicarne il
    //                      contenuto in un secondo percorso.
    void resetScene(int index, bool loadDefaultSurface);
    // Un edit dell'utente su un campo che definisce la superficie: se il campo
    // appartiene a un dock diverso da quello che ha prodotto la superficie a
    // schermo, mostra UNA VOLTA l'avviso non bloccante che consiglia di
    // resettare prima. `source` e' il campo editato. (Il lavoro non salvato non
    // passa piu' di qui: si confronta lo stato, vedi sceneFingerprint.)
    void noteSceneEdited(QWidget *source = nullptr);
    bool hasUnsavedWork() const;
    // Save / Don't save / Cancel prima di un'azione che scarta il lavoro.
    // false = l'utente ha annullato: il chiamante NON deve procedere.
    // UNICA conferma per il lavoro non salvato. Con ScopeScene elenca tutto
    // cio' che e' sporco (scena, texture, suono) e salva una volta sola dalla
    // radice dell'albero, dove "records" tiene insieme l'intera scena; con
    // ScopeTexture/ScopeSound guarda il solo flag di quel modulo e punta
    // diritto al suo ramo. false se l'utente annulla: non si procede.
    bool confirmDiscardUnsaved(DiscardScope scope);
    // La texture di libreria non puo' andare sul bersaglio corrente: le Ray
    // Marching (funzioni di un punto 3D) non vanno su una superficie
    // parametrica, sullo sfondo o sul bordo; le parametriche non vanno su una
    // superficie Ray Marching. Le immagini vanno ovunque. Unica regola: la
    // usano il click nella Library (niente domanda sul lavoro non salvato per
    // una texture che non verra' applicata) e handleTextureSelection.
    bool textureIncompatible(const LibraryItem &data) const;
    // Se incompatibile: un avviso, il focus della Library torna sulla texture
    // in vigore, e true (la scena resta com'e').
    bool refuseIncompatibleTexture(const LibraryItem &data);
    // LO SFONDO DI S3 NON HA TEXTURE (GLWidget::backgroundTextureDrawable;
    // decisione dell'utente, 2026-12-07): col bersaglio Background in S3 ogni
    // texture, dalla Library o dal dock Script, si rifiuta con un avviso, e
    // Background resta per il colore di fondo, che e' la nebbia. Prima veniva
    // applicata senza vedersi, e compariva cambiando spazio.
    bool backgroundTextureRefusedHere() const;
    // Se rifiutata: l'avviso, il focus della Library sulla texture in vigore, e true.
    bool refuseBackgroundTextureHere();
    // Codice della superficie da cui si deducono le sue costanti A-F (equazioni
    // o script, secondo il modo). Unica sede, vedi la definizione.
    QString surfaceConstantSource() const;
    // Il testo dei TUBI da cui si deducono le costanti della superficie (curva
    // e spessore; lo script, se da' lui la curva, sta gia' con la superficie),
    // piu' il campo Meshes, che vale anche per le superfici. Unica sede per i tre controlli: slider
    // accesi (updateConstantsUIState), costanti libere azzerate al load di una
    // texture (constantsNotUsedBySurface), costanti contese
    // (surfaceConstantSource).
    QString tubeConstantSource() const;
    // Avviso INFORMATIVO al caricamento di un record: lettere A-F usate da piu'
    // parti (superficie, texture, sfondo), che uno stesso slider muove insieme.
    // Il controllo al caricamento di una texture non copriva i record, che
    // portano le tre parti gia' combinate. "Don't show again" vale per quel
    // record e per quelle lettere.
    void warnSharedConstantsOnRecordLoad(const QString &recordPath);
    // Unico punto da cui si mostra un errore di compilazione all'utente.
    void showShaderError(const QString &title, const QString &errorLog);
    // La POSA mossa dall'utente (mouse, touch, tasti di camera): l'unico
    // lavoro che si segue per eventi, perche' la posa la muovono anche i moti
    // automatici. A scena vuota non marca nulla.
    void noteViewControlUsed();
    // Collega i comandi di posa a noteViewControlUsed().
    void wireViewControlsTracking();
    // IL PAD (gamepad.h): lo crea, lo da' alla vista e avvisa nella barra di
    // stato quando si collega o si scollega.
    void setupGamepad();
    // I PULSANTI DEL PAD (Gamepad::buttonPressed; scelta dell'utente,
    // 2026-11-23). Come i tasti sullo schermo, alle loro condizioni: Cross
    // START/STOP, Circle RESET (runReset senza domanda), Triangle
    // prospettiva, Square l'inquadratura d'apertura, L1/R1 il preset
    // precedente/successivo, croce su e giu' verso W (P+/P-), a destra e a
    // sinistra l'oggetto successivo/precedente della scena. REC e NEW mai dal
    // pad. Niente durante il REC ne' sotto una finestra modale.
    void onGamepadButton(GamepadButton button);
    // Il preset precedente (-1) o successivo (+1) nella cartella della
    // linguetta aperta della Library, a partire dalla voce corrente: lo
    // carica come un clic (stessa strada, conferma compresa). Le cartelle si
    // saltano; alle estremita' non succede niente.
    void stepLibraryPreset(int step);

    // true quando il motore non ha niente da disegnare (stato prodotto dal
    // tasto NEW). Guarda il MOTORE, non i campi della UI: l'utente puo' aver
    // gia' ricominciato a scrivere senza aver ancora premuto Run.
    bool isSceneEmpty() const;
    // La scena vuota di NEW per intero: la sola superficie, senza altri
    // oggetti, e niente da disegnare. START, RESET e Projection agiscono sulla
    // superficie: qui lo dicono con un popup (showEmptySceneNotice) invece di
    // non fare nulla in silenzio o, la proiezione, di sporcare la scena.
    bool isWholeSceneEmpty() const;
    // Le costanti A..F/S che la SUPERFICIE non usa (equazioni, geodetica,
    // script, limiti, path): quelle che un caricamento di texture puo'
    // riportare al default senza cambiare la forma a schermo.
    QSet<QString> constantsNotUsedBySurface() const;
    // Scena vuota + click su una texture: ricostruisce la superficie di DEFAULT
    // del tab corrente (percorso resetScene, lo stesso del cambio tab) cosi' la
    // texture ha su cosa apparire. Ritorna true se ha ricostruito.
    bool ensureSurfaceForTexture();
    // Applica (o toglie) il blocco dei controlli di resa sulla scena vuota.
    // Sede unica: la chiamano updateRenderState e updateMasterButtonState.
    void applyEmptySceneGating();
    void checkParametricDependency();
    void updateConstraintState();
    void updateConstantsUIState();
    void performMasterStop();
    void masterStartWhileRecording();
    void performEquationsStop();
    void applyStartSideEffects();

    // ==========================================================
    // RENDERING & VISUALS
    // ==========================================================
    void onColorTargetChanged();
    // Seleziona "Surface" come target colore a segnali bloccati, garantendo
    // l'esclusività cross-gruppo (deseleziona Color1/Color2, che vivono in un
    // QButtonGroup diverso dalla coppia Surface/Background). Sostituisce
    // il vecchio radioEditSurf->setChecked(true), che otteneva la deselezione
    // gratis dall'esclusività del singolo m_colorGroup a quattro.
    void selectSurfaceColorTarget();
    // Deseleziona un radio che appartiene a un QButtonGroup ESCLUSIVO. setChecked(false)
    // diretto è un no-op sull'unico bottone acceso di un gruppo esclusivo (Qt insiste a
    // tenerne uno selezionato): bisogna togliere temporaneamente l'esclusività. Serve per
    // l'esclusività MANUALE fra tripla (m_bgTargetGroup) e color slot (m_colorGroup).
    void uncheckInExclusiveGroup(QAbstractButton *btn);
    // Evidenzia nell'albero texture la voce corrispondente al codice attivo
    // (sfondo col bersaglio Background, altrimenti texture superficie).
    void syncTextureTreeSelection();
    void scheduleTextureGeneration();
    void handleTextureSelection(int index);
    // Riporta la trasparenza all'opacità piena (alpha=1). Va chiamata quando si
    // ricade su una superficie di DEFAULT (toro/sfera) per cui la trasparenza
    // del preset/superficie precedente non ha più senso: cambio tab o texture
    // incompatibile col modo corrente (RM su parametrica e viceversa).
    void resetTransparency();

    // ==========================================================
    // EQUATIONS & MATHEMATICS
    // ==========================================================
    // LIMITI SPAZIALI X/Y/Z (Ray Marching): legge i sei campi, valida e applica
    // il taglio della scena. Chiamata dal RUN, come per ogni altra modifica del
    // modulo equazioni -- non dall'Invio. notify=true mostra il popup sul primo
    // campo illeggibile; false applica in silenzio (chiamate di inizializzazione).
    // Ritorna false se un campo non e' valutabile: in quel caso NON si applica
    // nulla e il Run si ferma, come per un'equazione con errore di sintassi.
    // reapply: rivaluta i testi dell'ultimo taglio applicato (costanti cambiate)
    // invece di quelli scritti; li tiene m_spaceLimitsApplied.
    bool applySpaceLimits(bool notify, bool reapply = false);
    bool updateULimits();
    bool updateVLimits();
    bool updateWLimits();
    void refreshLimitsFromConstants();

    // ==========================================================
    // ANIMATION, MOTION & TIMERS
    // ==========================================================
    void onStartClicked();
    void onStopClicked();
    // Tasto RESET della status bar. Se nella scena c'e' qualcosa che si muove
    // (rotazioni, path, animazioni in t) chiede che cosa rimettere all'inizio:
    // la vista, i moti o entrambi. Altrimenti rimette tutto senza chiedere.
    void onResetClicked();
    // Il RESET, da chiunque venga: `askWhenBoth` falso (il pad, che non puo'
    // rispondere a una finestra) dove il tasto chiederebbe rimette i moti --
    // la vista la rimette un altro pulsante (resetView).
    void runReset(bool askWhenBoth);
    // Vista: l'inquadratura con cui la scena e' stata aperta -- camera (zoom
    // compreso), FOV, osservatore 4D, quota della sezione.
    void resetView();
    // Moti, alla posizione iniziale: rotazioni alla posa d'apertura, path a
    // t = 0, orologi di geometria, texture, sfondo e fasce all'origine, flusso
    // geodetico a geoTime 0. Cio' che gira riparte dall'inizio, cio' che e'
    // fermo resta fermo; un path fermo ripartira' da capo al Departure (che da
    // solo riprende da dove si era fermato).
    // `camPath`: il path che ha la camera (cameraPath()), letto dal chiamante
    // prima di un eventuale reset della vista, che a path fermo gliela toglie.
    void resetMotions(std::optional<CameraPaths::Path> camPath);
    void resetMotions() { resetMotions(cameraPath()); }
    // L'inquadratura a cui View riporterebbe (quella d'apertura, zoom
    // compreso), e se cambierebbe qualcosa: con la camera gia' li' View non fa
    // nulla, e il RESET non lo chiede.
    GLWidget::Framing viewResetFraming() const;
    bool viewResetChangesSomething() const;
    // Il gemello per i moti: un path non a t = 0, l'ambiente o un oggetto non
    // all'orientamento d'apertura, un orologio o un flusso geodetico non
    // all'origine. Se no Motions non fa nulla, e il RESET non lo chiede.
    bool motionsResetChangesSomething() const;
    // IL RESET DI UN OGGETTO della scena (selezionato, non l'ambiente): due
    // parti come il RESET della scena, la GRANDEZZA (la scala d'apertura) e i
    // MOTI (orientamento d'apertura, orologi, flusso geodetico); il popup solo
    // se tutte e due hanno qualcosa da rimettere. Posizione, path, camera e
    // gli altri oggetti restano. Fino al 2026-11-11 solo i moti (decisione
    // dell'utente del 2026-10-21, cambiata da lui: la scala data con la
    // rotella non tornava piu').
    void resetSelectedObject();
    void resetObjectMotions();
    void resetObjectSize();
    bool objectSizeResetChangesSomething() const;
    bool objectMotionsResetChangesSomething() const;
    void captureObjectStartPose();
    // Il flusso geodetico di un oggetto non selezionato al suo tempo (dalla
    // sessione): il passo di advanceGeodesicObjectsBy, e il RESET della scena.
    bool updateGeodesicObject(int index);
    // Il path che ha la camera: quello in corsa, o l'ultimo partito se la
    // camera lo segue ancora da fermo (la modalita' path persiste dopo lo stop).
    std::optional<CameraPaths::Path> cameraPath() const;
    // Tasto NEW della status bar: scena vuota (campi e schermo). Stessa pulizia
    // del reset di modalita', ma senza superficie di default e senza cambiare
    // tab. Chiede conferma se c'e' lavoro non salvato.
    void onNewSceneClicked();
    void onNavTimerTick();
    // Readout numerico dei 7 tasti a scatto del dock 4D (X, Y, Z, P, Omega,
    // Phi, Psi). Mostra la VARIAZIONE rispetto a un riferimento, non il valore
    // assoluto del motore: e' cio' che serve a chi preme i tasti ("di quanto mi
    // sono mosso"), e evita di esporre numeri che sembrano sporchi ma non lo
    // sono -- la P parametrica e' una DISTANZA di camera che parte da 4.0, il
    // T^3 del Cross Section nasce con omega=0.5 e P=0.015 di inquadratura.
    // UNA SOLA funzione, chiamata da ogni punto che tocca quello stato (tasti
    // nav, path 4D, load/reset di scena), cosi' un nuovo percorso non rischia
    // di dimenticare l'aggiornamento -- non e' un timer a se stante.
    void updateNav4DReadout();
    // Fotografa lo stato 4D corrente come nuovo ZERO dei campi. Si chiama dove
    // la scena cambia per una scelta dell'utente che non sia premere i tasti:
    // load di preset/record (il preset diventa il riferimento), reset, New,
    // cambio tab/sotto-tab.
    void resetNav4DBaseline();
    void onDepartureClicked();
    void checkPathFields();
    void onDeparture3DClicked();
    void checkPath3DFields();
    // (Camera dei path al tempo t: CameraPaths::applyCameraAt, unica
    // implementazione per i tick dal vivo e il loop di registrazione.)
    // Avanzamento del flusso geodetico di dtSeconds: unica implementazione,
    // condivisa tra il tick di m_geoAnimTimer e il loop di registrazione
    // (VideoRecorder passa il dt virtuale del frame). Converte il dt nella
    // stessa velocita' vista a schermo (0.015 unita' per tick nominale).
    bool advanceGeodesicFlowBy(double dtSeconds);
    // Compilazione delle equazioni path dai campi UI (pulizia input +
    // validazione + popup d'errore): unica implementazione, usata dal
    // Departure e dal commit live con Invio a path in corsa (nuova costante
    // o espressione entra subito, senza stop/ripartenza; i VALORI delle
    // costanti sono gia' live via symbol table per riferimento).
    bool compilePath4DFromFields();
    bool compilePath3DFromFields();
    // Mutua esclusivita' GO / Departure 3D / Departure 4D: attivando uno di questi
    // tre moti gli altri due si spengono. Questi helper fermano gli "altri" senza
    // duplicare la logica di pulizia UI. Ognuno e' un no-op se il suo moto e' fermo.
    void stopPathAnimations();   // ferma i due path (4D e 3D), coi loro tasti
    void stopRotationMotion();   // ferma il moto GO (rotazioni superficie/4D)
    // Avvia il GO dell'AMBIENTE (il moto della camera), qualunque oggetto sia
    // selezionato: esclusivo coi path e con la guida libera, come il suo tasto.
    void startEnvironmentRotation();
    void onToggleViewClicked();    // toggle vista path 4D (pushView)
    void onToggleView3DClicked();  // toggle vista path 3D (pushView3D)
    // I pulsanti Tangent/Center View rispecchiano i rispettivi Departure:
    // attivi se il proprio path e' in corsa o i suoi campi sono compilati
    // (pre-selezione della vista, anche per il subentro con handoff mentre
    // l'altro path gira). Chiamato agli avvii/stop e a ogni modifica dei
    // campi path (via checkPathFields/checkPath3DFields).
    void updateViewButtonsEnabled();
    // >=3 dei 4 campi X/Y/Z/P compilati: sotto quella soglia non c'e' una
    // superficie da costruire. Gate del Run parametrico e del master START,
    // omologo di hasPath4DInput per il tasto Departure.
    bool hasParametricEquationInput() const;
    // Gate del tasto RUN del dock Equations: oltre a >=3 campi X/Y/Z/P pretende
    // il dominio (limiti degli assi IN USO, compilati e con min<max) e i campi
    // obbligatori del tab attivo del pannello (Composition: le definizioni
    // delle maiuscole citate; Geodesic Flow: almeno una direzione iniziale non
    // nulla). I vincoli sono facoltativi e non entrano nel conto, e un campo
    // vuoto vale zero: non si pretende di riempire tutto. Nessun popup: e' un
    // predicato di UI chiamato a ogni carattere.
    // NON const: legge i limiti con parseLimitField, che risolve la cascata
    // delle costanti A..F/S e non e' un metodo const.
    bool hasCompleteParametricInput();
    bool hasPath4DInput() const;   // >=2 campi path 4D compilati (gate Departure/View 4D)
    bool hasPath3DInput() const;   // >=2 campi path 3D compilati (gate Departure/View 3D)
    // Il MODULO EQUAZIONI e' in moto: geometria animata da 't' col suo orologio
    // acceso, oppure flusso geodetico in corsa. E' il criterio con cui il tasto
    // Run del dock diventa "Stop", ed e' cosa diversa dal master button, che e'
    // su STOP solo quando TUTTI i moduli accendibili sono accesi (masterActivity).
    // UNICO lettore autorizzato di questo stato: lo usano updateMasterButtonState
    // (testo/abilitazione dei Run) e i filtri tastiera (l'Invio applica al volo
    // solo a modulo in moto). Mai ricostruirlo a mano: e' la stessa famiglia di
    // bug delle copie di stato live nel recorder.
    bool isEquationModuleMoving() const;
    // Routing GEODETICO attivo: le equazioni citano U/V/W maiuscole (o c'e' uno
    // script metrico, che rende la mappa X/Y/Z/P libera di non citarle), i campi
    // del flusso sono compilati e siamo nel tab Parametric. E' la condizione con
    // cui updateGeodesicMesh sostituisce la mesh parametrica: la stessa che
    // decidono checkAndTriggerMeshUpdate, commitFieldsOnEnter,
    // commitUiFieldsDuringMotion e commitLimitFieldOnEnter, che la ricostruivano
    // ognuno per conto proprio (con metricScriptActive incluso in alcuni e non in
    // altri). Sede unica, cosi' non divergono.
    bool isGeodesicRoutingActive() const;
    // Le equazioni X/Y/Z/P a schermo sono ancora quelle dell'ultimo Run
    // (snapshot m_eqApplied)? Serve al COMMIT DI SERVIZIO del ramo parametrico
    // standard (RunOrigin::ServiceCommit: Invio o uscita da una costante) per decidere se
    // puo' spegnere il tasto Run one-shot: puo' solo se la MAPPA non ha
    // modifiche in sospeso, perche' quelle il Run le deve ancora applicare.
    // Snapshot assente = mai fatto un Run: non si puo' affermare che coincidano.
    bool mapEquationsMatchSnapshot() const;
    // Moto GO (rotazioni) davvero in corsa: timer attivo E tasto non su "GO".
    // UNICO lettore autorizzato del testo di btnStart_2 come stato — master
    // button e VideoRecorder passano da qui, mai confronti locali sul testo.
    bool isRotationMotionRunning() const;

    // ==========================================================
    // SCRIPTING ENGINE
    // ==========================================================
    void onToggleScriptMode();
    void onRunCurrentScript();
    void onRunScriptClicked();
    void runMetricScript(const QString& fullText);
    void exitMetricScriptMode();
    void onApplyTextureScriptClicked();
    void onRunRaymarchTextureClicked();
    void onRunSoundClicked();

    // ==========================================================
    // LIBRARY & WORKSPACE MANAGEMENT
    // ==========================================================
    void onExampleItemClicked(QTreeWidgetItem *item, int column);
    // PER VALORE, NON PER RIFERIMENTO -- e non e' una svista.
    // L'argomento e' un elemento di m_surfaces/m_motions dentro LibraryManager.
    // Queste funzioni aprono un QMessageBox (immagine del record non trovata):
    // il suo exec() fa girare il ciclo di eventi, e li' possono scattare i timer
    // che chiamano refreshRepositories() -> m_libraryManager.clear() distrugge
    // la lista mentre l'argomento la sta ancora leggendo. Con un riferimento,
    // tutto cio' che viene letto DOPO il popup (FOV, proiezione, velocita',
    // angoli iniziali, hasPath4D/3D) arriva da memoria liberata: la scena si
    // carica con l'inquadratura e il moto di un ALTRO record. La copia rende il
    // caricamento indipendente da quante volte la libreria si ricostruisce nel
    // frattempo. Il costo e' una copia di stringhe per caricamento: irrilevante
    // rispetto a ricostruire mesh e shader.
    // asObject (2.0): il preset va nell'oggetto SELEZIONATO, appena creato
    // (addPresetAsObject), e la scena non si tocca: camera, FOV, proiezione,
    // sfondo, path, suono, luce 4D e di riempimento, quota di sezione, hint.
    void applySurfaceExample(LibraryItem data, bool asObject = false);
    // asObject: il record come OGGETTO della scena (il salvataggio della scena
    // scrive ogni oggetto come un record, per non perdere texture e moti). Si
    // applica la sola parte dell'oggetto: superficie, colori, texture, fasce,
    // rotazione, angoli, velocita', luce e bordo, orologi. Camera, path,
    // sfondo, suono, luce 4D e quota della sezione restano della scena.
    void applyMotionExample(LibraryItem data, bool asObject = false);
    void deleteSelectedExample();
    void onUndoDelete();
    // I quattro bool sono lo stato dei moti PRIMA che showMenu li fermasse: la
    // voce di menu lo cattura e lo passa, perche' dopo lo stop non e' piu'
    // leggibile (vedi refreshLibraryPreservingMotion). I default false valgono
    // per l'altro chiamante, actionSelectFolder, che non ferma nulla.
    void onAddRepositoryClicked(bool wasRotating = false, bool wasPath4D = false,
                                bool wasPath3D = false, bool wasTimeAnimating = false);
    void onCreateFolderClicked();
    // RENAME dal menu contestuale della Library (file o cartella): chiede il
    // nome, avvisa se la voce e' un'immagine o un audio (chi la cita per nome
    // non la trova piu'), poi renameLibraryPath e la Library riletta con la
    // voce rinominata selezionata.
    void renameLibraryItem(QTreeWidgetItem *item);
    // Il lavoro, senza dialoghi (lo usa anche il test): rinomina sul disco e
    // riallinea i percorsi che l'app ricorda (record in scena, texture
    // caricata, appunti di Copia/Taglia). Ritorna il percorso nuovo, o vuoto
    // con il motivo in *error.
    QString renameLibraryPath(const QString &path, QString newName, QString *error);
    // I percorsi che l'app ricorda (record e texture caricati, appunti di
    // Taglia) seguono una voce della Library rinominata o spostata: senza, un
    // Save successivo riscriverebbe il file nel posto vecchio.
    void remapLibraryPaths(const QString &oldPath, const QString &newPath, bool isDir);
    // Library riletta con le voci appena spostate o incollate selezionate, la
    // prima col focus. Il refresh ritrova la selezione dal percorso
    // nell'albero, che per una voce spostata e' cambiato: il focus si perdeva.
    void refreshAndFocusPaths(const QStringList &paths);
    void onSyncPresetsClicked();

    // ==========================================================
    // FILE I/O & CLIPBOARD
    // ==========================================================
    void saveSurfaceToFile(const QString &suggestedPath = QString());
    void onPasteExample(const QString &destDirOverride = QString());
    void onPasteTexture(const QString &destDirOverride = QString());
    void performCut(QTreeWidgetItem* item = nullptr);
    void performCopy(QTreeWidgetItem* targetItem = nullptr);
    void onSaveTextureClicked();
    void onSaveScriptClicked();
    void onSaveMotionClicked();

    // ==========================================================
    // AUDIO & MEDIA
    // ==========================================================
    void onSoundItemClicked(QTreeWidgetItem *item, int column);


private:
    // Estrae la sezione opzionale //CUTOUT_BEGIN..//CUTOUT_END da uno script
    // parametrico (dock Script): la traduce con GlslTranslator e la rimuove dal
    // testo restituito, cosi' NON finisce mai iniettata in getRawPosition() nel
    // vertex shader (romperebbe la compilazione: due "return" di tipo diverso
    // nella stessa funzione). Un solo punto per i due chiamanti che oggi
    // rialimentano lo script parametrico (onRunScriptClicked e la ripresa da
    // Master Start/dock Run): erano diventati due copie della stessa estrazione
    // e la seconda non toglieva mai il cutout -> errore di compilazione.
    QString extractCutoutSection(const QString &fullText, QString *outCutoutGlsl);

    // Estrae le sezioni ripetibili //MESH_BEGIN..//MESH_END (multi-mesh) e le
    // rimuove dal testo restituito, per lo stesso motivo del cutout: non devono
    // finire iniettate in getRawPosition(). Ogni sezione dichiara il dominio e
    // la risoluzione di UNA parte di mesh; lo script distingue il ramo con
    // u_meshIndex. Senza sezioni l'elenco resta vuoto = una mesh sola come
    // sempre. Va chiamata negli STESSI punti dell'estrazione del cutout,
    // altrimenti si ripete il bug "funziona da Run ma non da Master Start".
    QString extractMeshSections(const QString &fullText, std::vector<MeshPart> *outParts,
                                QVector<bool> *outHasU = nullptr);

    // ==========================================================
    // CORE UI COMPONENTS
    // ==========================================================
    Ui::MainWindow *ui;
    // Campo implicito della scena vuota in Ray Marching: una costante positiva
    // non viene mai intersecata dal marcher (niente hit, solo sfondo). Non si
    // puo' usare la stringa vuota: createImplicitFragmentShader la sostituisce
    // con la sfera di default. Costante condivisa fra chi la SCRIVE (resetScene)
    // e chi la RICONOSCE (isSceneEmpty): separarle romperebbe il gate in
    // silenzio.
    static constexpr const char *kEmptyImplicitField = "1.0";

    // true finche' il blocco "scena vuota" e' applicato ai controlli di resa.
    // Serve a riaccenderli UNA sola volta quando la superficie torna: senza,
    // il ramo di riabilitazione girerebbe a ogni giro e scavalcherebbe le
    // regole normali (wireframe, ray marching, ambito mesh).
    bool m_emptySceneGated = false;

    QPushButton *m_btnStart;
    QPushButton *m_btnNew;
    QPushButton *m_btnResetView;
    QPushButton *m_btnProjection;
    QPushButton *m_btnRec;
    QLabel *m_statusLabel;
    // Messaggio in sovrimpressione sulla scena: la VISTA dei tre messaggi qui
    // sotto (vedi scenehintoverlay.h). Creato al primo messaggio.
    SceneHintOverlay *m_hintOverlay = nullptr;
    // Il pad (setupGamepad).
    Gamepad *m_gamepad = nullptr;
    // Messaggio del record attualmente caricato: va ricordato qui perche' un
    // risalvataggio non lo perda. Si edita dal dialogo che compare al
    // salvataggio (askSceneHint in presetserializer.cpp): non ha un campo fisso
    // nell'interfaccia, che per un messaggio occasionale sarebbe ingombro.
    QString m_currentHintText;
    float   m_currentHintSeconds = 6.0f;
    // La scena viene da un preset del ramo Surfaces: il suo messaggio, da
    // solo, non ha bisogno dell'etichetta "Surface" (vedi composedHintText).
    bool    m_sceneHintFromSurfacePreset = false;

    // Messaggio della TEXTURE caricata, tenuto SEPARATO da quello della scena.
    // I due vivono in file diversi (il .json della texture e quello della
    // superficie/record) e non devono mischiarsi: caricare una texture con hint
    // non deve far finire quel testo nel preset della superficie al primo Save,
    // ne' viceversa. Come per la scena non c'e' UI di editing, quindi si ricorda
    // qui perche' un risalvataggio della texture non lo perda.
    QString m_currentTextureHintText;
    float   m_currentTextureHintSeconds = 6.0f;
    // Messaggio della texture DI SFONDO: terzo, separato dagli altri due per la
    // stessa ragione. Prima non esisteva, e lo sfondo non poteva dire a cosa
    // serve un suo slider: caricandolo dalla libreria il suo hint non compariva,
    // e scriverlo in m_currentTextureHintText l'avrebbe fatto passare per quello
    // della superficie al primo salvataggio. Nel record: "background"/"hintText".
    QString m_currentBgTextureHintText;
    float   m_currentBgTextureHintSeconds = 6.0f;
    // I messaggi uniti, come li vede l'utente: scena, texture e sfondo possono
    // nominare costanti diverse e vanno mostrati TUTTI. Sede unica, cosi' non
    // si torna a farne vincere uno solo. Vuoto = niente da mostrare.
    QString composedHintText() const;
    QString shownBorderTextureHint() const;
    // Ridisegna l'overlay coi soli messaggi delle TEXTURE (superficie e sfondo),
    // sospendendo per la chiamata quello della scena: serve al Sync, dove sono
    // cambiate le texture e non la scena. Non modifica nessuno dei tre testi.
    void showTextureHintsOnly(float seconds);
    // Il messaggio della texture appena presa dalla Library, da solo, nel suo
    // posto (texture di superficie o di fascia, sfondo, bordo); vuoto =
    // toglie da schermo quello che c'era. Non modifica nessuno dei testi.
    void showLoadedTextureHint(const QString &texture, const QString &background,
                               const QString &border, float seconds);
    // Ridisegna l'overlay dalla coppia corrente senza modificare i due testi.
    void refreshSceneHint(float seconds);


    // Minimi CONTINUI dichiarati con "F := min(0.3);": la costante resta
    // frazionaria ma non scende sotto la soglia. Serve dove sotto un certo
    // valore la figura degenera (i tubi di Clifford collassano sull'asse).
    // Applicati insieme ai discreti, dagli stessi punti.

    // MESH_VISIBLE := <espressione>;  (es. "MESH_VISIBLE := E;")
    // Quante delle mesh dichiarate sono davvero A SCHERMO. Serve perche' un
    // //CUTOUT puo' spegnerne una parte (nei tori di Hopf lo slider E ne accende
    // da 1 a 9), ma il cutout e' GLSL eseguito sulla GPU: la CPU non puo' sapere
    // quante ne sopravvivono senza rieseguirne la logica, ed e' proprio il tipo
    // di duplicazione che va evitato. Percio' lo dichiara lo SCRIPT.
    // Si tiene l'ESPRESSIONE, non il numero: dipende dalle costanti (qui E) e va
    // rivalutata a ogni loro cambio. Vuota = nessuna direttiva, valgono tutte le
    // mesh dichiarate (comportamento storico).
    QString m_meshVisibleExpr;
    // Valore corrente della direttiva, 0 = non dichiarata/non valutabile.
    int meshVisibleCount() const;

    QProgressBar *m_renderProgress;
    QButtonGroup *m_colorGroup;
    QButtonGroup *m_modeGroup;
    // Coppia esclusiva Surface / Background: scelta del target di editing (cosa
    // pilotano slider/texture/colore). radioSurface = superficie, radioBackground = sfondo.
    // Sono la VISTA di m_editTarget (editingBackground()): non leggerli. I color slot
    // (radioTexColor1/2) stanno in m_colorGroup a parte; l'esclusività fra i due gruppi
    // è manuale.
    QButtonGroup *m_bgTargetGroup;

    // Coppia esclusiva All / Mesh (ambito dell'aspetto: tutta la superficie
    // oppure la sola mesh scelta nello spinbox).
    // Serve un QButtonGroup ESPLICITO: l'esclusivita' automatica dei
    // QRadioButton vale solo fra fratelli con lo STESSO genitore, e nella .ui
    // radioMeshOne e' finito dentro il contenitore groupMeshOne (insieme a
    // spinMeshSel) mentre radioMeshAll e' rimasto in widgetMeshSel. Diversi
    // genitori = due gruppi da uno: si potevano selezionare e deselezionare
    // entrambi. Il gruppo li riunisce a prescindere da dove stanno nel layout,
    // quindi il riquadro attorno a "Mesh" si puo' spostare liberamente.
    QButtonGroup *m_meshScopeGroup = nullptr;

    // Le DUE coppie dei controlli di resa: Shell/Solid e Fast/Precise.
    // Servono gruppi ESPLICITI per il motivo OPPOSTO a m_meshScopeGroup qui
    // sopra: non genitori diversi da riunire, ma lo STESSO genitore da separare.
    // I quattro radio vivono nella griglia gridRenderControls (che li allinea in
    // colonne condivise), quindi sono fratelli -- e l'esclusivita' automatica
    // dei QRadioButton li tratta come UN UNICO gruppo da quattro: accendere
    // "Precise" spegneva "Shell". Finche' stavano in due pannelli separati i
    // pannelli facevano da gruppi impliciti e il problema non si vedeva.
    QButtonGroup *m_shellSolidGroup = nullptr;
    QButtonGroup *m_marcherGroup = nullptr;

    // ==========================================================
    // MATHEMATICAL CONSTANTS & LIMITS
    // ==========================================================
    const float TWO_PI = 6.28318530718f;
    float uMin = 0.0f;
    float uMax = TWO_PI;
    float vMin = 0.0f;
    float vMax = TWO_PI;
    float wMin = 0.0f;
    float wMax = 0.1f;
    int m_lastParametricSteps = 100;
    int m_lastImplicitSteps = 400;
    double m_lastImplicitS = 0.4;
    // Spessore del guscio com'era prima del clic su Solid (-1 = niente da
    // ricordare). In Solid lo slider va al minimo, ma tornando a Shell la parete
    // riprende questo valore invece del default. Lo azzera setShellThicknessUI,
    // cioe' ogni load e reset: non deve riemergere su un'altra scena.
    float m_shellThicknessBeforeSolid = -1.0f;
    QTimer* m_stepsDebounce = nullptr;
    QTimer* m_meshDebounce = nullptr;
    bool m_constantPopupActive = false;
    // True mentre il popup di rallentamento e' a schermo: evita che segnali
    // performanceWarning gia' in coda aprano box sovrapposti (raffica).
    bool m_perfPopupActive = false;
    // Stessa ragione: buildPipeline puo' fallire piu' volte di fila (un tentativo
    // per ricostruzione) e senza guardia si aprirebbe un popup per ciascuno.
    bool m_shaderErrorPopupActive = false;
    // Stessa ragione, per l'immagine di texture non decodificabile: un preset
    // puo' innescare piu' caricamenti in sequenza (superficie e sfondo).
    bool m_textureImageErrorPopupActive = false;
    // Stessa ragione, per i preset non scaricati da iCloud: il fsWatcher puo'
    // far ripartire refreshRepositories molte volte di fila sulla stessa
    // cartella. Si riarma quando la libreria torna completa.
    bool m_datalessWarningShown = false;
    // Profondita', non un bool: refreshRepositories puo' annidarsi (il rebuild
    // riemette segnali che ne innescano un altro), e un bool verrebbe azzerato
    // dal primo a uscire lasciando scoperti i livelli ancora aperti.
    // Vedi libraryRebuildInProgress().
    int m_libraryRebuildDepth = 0;
    // True mentre una guardia trasparenza (forceOpaqueForHeavyRM) sta mostrando
    // il suo popup: fa scartare un performanceWarning gia' in coda (emesso sui
    // primi frame trasparenti prima dell'ack) che altrimenti aprirebbe il box del
    // watchdog SOPRA quello della guardia. Vedi il gestore di performanceWarning.
    bool m_transparencyGuardActive = false;
    QHash<QLineEdit*, float> m_lastValidConst;
    QTimer* m_geoAnimTimer = nullptr;   // timer del flusso geodetico (creato al primo updateGeodesicMesh)
    // IL FLUSSO DEL SELEZIONATO E' IN MOTO? Uno stato solo, letto e scritto da
    // tutti con queste due: fuori dal REC e' m_geoAnimTimer acceso; durante il REC
    // il timer resta spento (il tempo lo detta il loop, advanceSceneBy) e lo stato
    // e' m_recGeoFlowRunning, che selezione, master, Stop del dock ed errori
    // cambiano come cambierebbero il timer. Prima il recorder ne teneva una copia
    // fatta all'avvio: cambiando oggetto il flusso lasciato si salvava fermo
    // (fermo nel video), quello riselezionato riaccendeva il timer dal vivo, e lo
    // STOP del master non lo fermava.
    bool selectedGeoFlowRunning() const;
    void setSelectedGeoFlowRunning(bool on);
    bool m_recGeoFlowRunning = false;
    QTimer* m_geoObjectsTimer = nullptr; // flusso degli oggetti non selezionati (syncGeodesicObjectsTimer)
    // IL FLUSSO GEODETICO DEGLI OGGETTI NON SELEZIONATI (2.0): ognuno col suo
    // tempo e coi suoi ingressi gia' applicati (sessione, motore, costanti
    // dell'oggetto). Unica implementazione per il tick (m_geoObjectsTimer) e il
    // loop di registrazione, come advanceGeodesicFlowBy per il selezionato.
    void advanceGeodesicObjectsBy(double dtSeconds);
    // m_geoObjectsTimer acceso se almeno un oggetto non selezionato ha il
    // flusso in moto (e la finestra e' visibile).
    void syncGeodesicObjectsTimer();
    // Il calcolo del flusso di UN oggetto: la griglia al tempo t dal suo motore,
    // poi la sua mesh. Lo usano updateGeodesicMesh (il selezionato) e
    // advanceGeodesicObjectsBy (gli altri).
    struct GeodesicInputs {
        QString x, y, z, p, u, v, w, du, dv, dw, conform, metric;
        float uMin = 0, uMax = 0, vMin = 0, vMax = 0;
        int steps = 0;
        QMap<QString, float> constants;
    };
    enum class GeoMeshResult { Ok, EmptyGrid, MeshRejected };
    GeoMeshResult computeGeodesicMesh(int index, const GeodesicInputs &in, double t, QString *shaderError);
    bool m_geodesicErrorPending = false;
    bool m_inGeoAnimTick = false;
    // Esito dell'ultimo calcolo del flusso geodetico e popup gia' mostrato per
    // l'azione in corso (riarmato da runScene e dai load).
    enum class GeoError { None, Singularity, NonFinite, Syntax };
    GeoError m_geoErrorType = GeoError::None;
    bool m_geoErrorShown = false;
    double m_geoTime = 0.0;          // tempo del flusso: advanceGeodesicFlowBy
    bool m_geoInitialLoad = false;   // primo calcolo dopo il load di un preset
    bool m_geoAnimTimerWasRunning = false;  // fermato da hideEvent, riparte in showEvent
    bool m_collapseErrorShown = false;      // popup di collasso gia' mostrato
    // Script di texture toccato a mano dopo l'ultimo load/applicazione: chiede
    // conferma prima di spegnere la texture.
    bool m_textureModified = false;
    // Campi in cui l'utente ha DIGITATO (textEdited) senza ancora confermare:
    // solo questi si validano all'uscita. I setText del programma li tolgono.
    QSet<const QObject*> m_pendingUserEdits;
    void setUserEditPending(const QObject *w, bool on)
    { if (!w) return; if (on) m_pendingUserEdits.insert(w); else m_pendingUserEdits.remove(w); }
    bool userEditPending(const QObject *w) const { return m_pendingUserEdits.contains(w); }

    // ==========================================================
    // RENDERING & COLOR STATE
    // ==========================================================
    // True quando il ramo Texture del dock Library e' collassato+grigio perche'
    // siamo in surface-wireframe. Traccia la transizione: applichiamo il grigio
    // (o lo togliamo) solo quando lo stato cambia, non a ogni updateRenderState.
    bool m_textureLibraryGrayed = false;
    // Guardia "popup gia' mostrato / slider bloccato per campo a prodotto": il popup
    // compare UNA volta, al primo TOCCO dell'utente sullo slider su un campo a prodotto.
    // Resettata tornando a un campo sano (syncImplicitAlphaSlider). Vedi onAlphaSliderMovedIllCheck.
    bool m_implicitAlphaDisabled = false;
    // SOLO ANDROID. Guardia "avviso trasparenza gia' mostrato": il popup di avviso
    // (NON bloccante) compare UNA volta, al primo tocco dell'alpha su Gyroid / script
    // RM. Resettata per ogni nuova superficie (syncImplicitAlphaSlider newSurface=true).
    bool m_implicitWarnShown = false;
    // Guardia "conferma trasparenza-su-scena-pesante gia' accettata" (tutte le
    // piattaforme, MISURATA: scatta solo se renderingUnderHeavyLoad). Alzata solo
    // se l'utente sceglie "Apply anyway" — un "Keep it opaque" NON la alza, cosi'
    // un nuovo tentativo richiede di nuovo. Resettata per ogni nuova superficie
    // (syncImplicitAlphaSlider newSurface=true).
    bool m_alphaHeavyWarnShown = false;
    // Anti-rientranza del box di conferma: i valueChanged della PRESA ancora in
    // corso, consegnati nel loop annidato di exec(), non devono impilare altri box.
    bool m_alphaHeavyPopupActive = false;
    // "Keep it opaque" dato durante la presa corrente: i valueChanged residui dello
    // stesso gesto vengono riassorbiti a 100 SENZA riaprire il box (falso positivo:
    // finestra che permane/ricompare). Riarmata da una nuova presa (sliderPressed)
    // o dal cambio superficie (syncImplicitAlphaSlider).
    bool m_alphaHeavyDeclined = false;
    // SOLO MOBILE (no-op su desktop): dopo un apply RM riuscito, se il displacement
    // e' stato introdotto/cambiato mentre alpha<1 porta l'alpha a 1 (il costo arriva
    // CON la texture: la conferma misurata non puo' prevederlo). prevDisp = valore
    // di currentDisplacementCode() catturato PRIMA dell'apply.
    void guardTransparencyOnDisplacementApply(const QString &prevDisp);
    // SOLO MOBILE (no-op su desktop): guardia POST-LOAD, chiamata a fine
    // applyCommonData quando lo STATO FINALE caricato e' RM + alpha<1 +
    // displacement. Il load imposta alpha e displacement in modo PROGRAMMATICO
    // (m_settingAlphaProgrammatic), quindi ne' la conferma misurata ne' la
    // guardia interattiva scattano: e' la falla del "record con alpha<1 nel JSON".
    // Porta alpha a 1, avvisa, zittisce il watchdog (come la guardia interattiva).
    void guardTransparencyOnImplicitLoad();
    // Corpo condiviso dalle due guardie displacement: porta alpha a 1 (opaco),
    // zittisce il watchdog per questa scena (acknowledgePerformanceWarning) e
    // mostra `message`. Presuppone il contesto gia' verificato dal chiamante.
    void forceOpaqueForHeavyRM(const QString &message);
    // TUTTE LE PIATTAFORME (desktop compreso). Guardia sul commit RM quando la
    // scena e' gia' trasparente e il codice appena applicato porta un
    // DISPLACEMENT: e' il displacement il moltiplicatore, non la texture di
    // colore. Nel template (raymarch_template.txt) %DISPLACEMENT_CODE% e'
    // iniettato in rawField(), quindi gira dentro OGNI map() del marcher --
    // MAX_FACES x 3 marchNextLayer x MAX_LAYER_STEPS x 4 map() per pixel sul ramo
    // trasparente; %TEXTURE_CODE% sta invece nello shading finale e costa UNA
    // valutazione per pixel, trasparenza o meno. Una texture di colore, per
    // quanto elaborata, non giustifica di fermare la scena.
    // Copre la falla del Cross Section di default, che parte da solo ad alpha
    // 0.75 + Ray Steps 600 (set PROGRAMMATICO, quindi ne' la conferma misurata
    // dell'alpha slider ne' le guardie displacement mobile, che sono #if mobile,
    // lo vedono mai): il collasso e' istantaneo e il watchdog, che lavora su una
    // EMA, puo' solo constatarlo DOPO il magenta.
    // Ferma il moto, porta alpha a 1 e CHIEDE: ripristinare trasparenza+moto a
    // proprio rischio, oppure restare opaco e fermo. Torna true se l'utente ha
    // scelto di proseguire trasparente (o se la guardia non si applicava).
    bool guardTransparencyOnHeavyTextureApply(const QString &newDispCode);
    // Anti-rientranza di guardTransparencyOnHeavyTextureApply: il suo box e'
    // modale e fa girare l'event loop (un commit puo' rientrare da li').
    bool m_heavyTexGuardActive = false;
    // Displacement per cui la guardia ha GIA' chiesto, qualunque sia stata la
    // risposta. Senza, il box si riapriva a raffica senza fine: scegliendo
    // "Restore" l'alpha torna <1 e il commit successivo (che il riavvio stesso
    // puo' innescare) ritrova le identiche condizioni e richiede. Confrontare il
    // CODICE e non un bool rende il riarmo automatico e preciso: un displacement
    // davvero diverso richiede, ricompilare la stessa scena no. Vuota = mai
    // chiesto. Vedi guardTransparencyOnHeavyTextureApply.
    QString m_heavyTexGuardAskedFor;
    // Alzata mentre impostiamo lo slider trasparenza DA CODICE (load preset,
    // resetTransparency): l'handler valueChanged distingue cosi' il set programmatico
    // dall'interazione utente e non fa scattare il blocco/popup sui load. Vedi setAlphaSliderProgrammatic.
    bool m_settingAlphaProgrammatic = false;
    // (Colore e alpha GLOBALI della superficie vivono solo nel motore:
    // globalColor / globalAlpha. Colore e colori 1/2 dello sfondo stanno nella
    // scena, m_scene.bgColor / bgTexColor1/2.)

    // ==========================================================
    // TEXTURE & SCRIPTING STATE
    // ==========================================================
    enum ScriptMode {
        ScriptModeSurface,
        ScriptModeTexture,
        ScriptModeSound
    };
    ScriptMode m_currentScriptMode = ScriptModeSurface;

    // ----------------------------------------------------------
    // DOCK SCRIPT: STATO E VISTA
    // ----------------------------------------------------------
    // L'editor (txtScriptEditor) e' UN widget per cinque testi. Lo STATO sono
    // gli slot: ognuno e' il testo del suo modulo COSI' COM'E' SCRITTO, eseguito
    // o no (l'intenzione: e' cio' che il Save scrive). L'editor e' la VISTA
    // dello slot che il dock mostra adesso (shownScriptSlot): chi scrive uno
    // slot passa da setScriptText, chi digita nell'editor scrive lo slot
    // mostrato, e nessuno legge l'editor.
    // Cio' che e' A SCHERMO sta altrove: m_scene.surfaceScriptApplied (script di
    // superficie dell'ultimo Run o del preset), m_scene.surfaceTextureCode e
    // m_scene.bgTextureCode (texture compilate), MeshPart::textureCode (fasce).
    // "Modificato e non eseguito" = slot diverso dall'applicato.
    // Prima l'editor era anche stato: il testo in sospeso viveva solo li', e
    // ogni cambio di modulo o di bersaglio lo travasava nello slot -- che
    // faceva pure da "ultima versione eseguita". Bastava un giro dei moduli
    // perche' uno script mai eseguito risultasse eseguito (tasto Run spento) e
    // la superficie risultasse "da script" (tasti Run delle equazioni spenti).
    enum ScriptSlot {
        SlotNone,               // Texture di superficie in Ray Marching: sta nel dock Equations
        SlotSurface,            // script della superficie (parametrica o implicita)
        SlotSurfaceTexture,     // texture parametrica di superficie
        SlotMeshTexture,        // texture della fascia selezionata
        SlotBorderTexture,      // texture del bordo (bersaglio Border)
        SlotBackgroundTexture,  // texture di sfondo
        SlotVolumeTexture,      // texture del volume della scena (bersaglio Volume)
        SlotSound               // suono
    };
    // Lo slot della TEXTURE su cui agiscono i comandi adesso: sfondo, fascia
    // selezionata o superficie (bersaglio del dock Renderer e ambito All/Mesh).
    ScriptSlot targetTextureSlot() const;
    // Lo slot che il dock Script mostra adesso (modulo + bersaglio + fascia).
    ScriptSlot shownScriptSlot() const;
    QString scriptText(ScriptSlot slot) const;
    // Scrive lo slot; se e' quello mostrato, l'editor lo segue (a segnali
    // bloccati: e' una scrittura del programma, non una digitazione).
    void setScriptText(ScriptSlot slot, const QString &text);
    // La VISTA: porta nell'editor lo slot mostrato. La chiama
    // updateScriptButtonText, quindi ogni riallineamento dei tasti riallinea
    // anche l'editor; non tocca nulla se il testo e' gia' quello (cursore e
    // undo restano dove sono).
    void refreshScriptEditor();
    // L'applicato che fa da riferimento per "modificato e non eseguito".
    QString appliedScriptText(ScriptSlot slot) const;
    // Slot della FASCIA: non e' della scena (la texture della fascia sta nella
    // MeshPart), e' il testo in lavorazione per la fascia selezionata. Si
    // ricarica dal motore quando cambia la fascia o la sua texture.
    void syncMeshTextureSlot() const;
    mutable QString m_meshTextureScriptText;
    mutable QString m_meshTextureScriptBase;   // texture efficace della fascia al caricamento dello slot
    mutable int m_meshTextureScriptPart = -1;
    // Slot del BORDO, stesso schema: la texture del bordo sta nel motore
    // (GLWidget::borderTextureCode), lo slot e' il testo in lavorazione e si
    // ricarica quando la texture del bordo cambia.
    void syncBorderTextureSlot() const;
    mutable QString m_borderTextureScriptText;
    mutable QString m_borderTextureScriptBase;
    // Il testo che la vista ha messo nell'editor (o che l'utente vi ha scritto):
    // refreshScriptEditor confronta con questo, non col contenuto del widget,
    // che normalizza gli a capo e riaprirebbe il confronto a ogni giro.
    QString m_scriptEditorText;

    // ----------------------------------------------------------
    // DOCK EQUATIONS: STATO (superficie parametrica e flusso geodetico)
    // ----------------------------------------------------------
    // I testi del dock Equations COSI' COME SONO SCRITTI (m_scene.eq) e com'erano
    // all'ultimo Run o al load (m_eqApplied: cio' che e' a schermo). La logica
    // legge m_scene.eq, non i widget: i campi ne sono l'editor, e bindEquationFields
    // li tiene allineati a livello di DOCUMENTO -- quindi anche quando un campo
    // viene scritto a segnali bloccati. Chi scrive un campo dal programma
    // senza volerne le reazioni (textChanged) passa da setEqText.
    // L'applicato erano 17 property dinamiche ("active_lineX", ...) scritte e
    // lette per nome: ora lo snapshot e' una copia della struct.
    // Vuoto finche' non c'e' stato un Run, un load o un reset.
    std::optional<EquationTexts> m_eqApplied;
    // Quanti snapshot (snapshotActiveEquations): RunOutcomeGuard ci vede se
    // dopo quello del prologo di runScene un ramo ha applicato le equazioni.
    quint64 m_eqSnapshotSerial = 0;
    // Aggancia i campi a m_scene.eq (e quelli Ray Marching a m_scene.rm, qui sotto). Subito
    // dopo setupUi: il suo gestore deve girare PRIMA di ogni altro textChanged,
    // che lo stato lo legge.
    void bindEquationFields();
    class QPlainTextEdit *equationFieldEdit(EqField field) const;
    // Scrive un campo dal programma, a segnali bloccati (m_scene.eq segue).
    void setEqText(EqField field, const QString &text);

    // ----------------------------------------------------------
    // RAY MARCHING: STATO dei testi
    // ----------------------------------------------------------
    // Come m_scene.eq, per i quattro campi del Ray Marching: lo SCRITTO. L'applicato
    // qui non e' una copia in MainWindow: sta nel motore (GLWidget::
    // activeImplicitEquation, currentTextureCode, currentDisplacementCode).
    class QPlainTextEdit *implicitFieldEdit(RmField field) const;
    // Scrive un campo dal programma, a segnali bloccati (m_scene.rm segue).
    void setRmText(RmField field, const QString &text);

    // ----------------------------------------------------------
    // COSTANTI A..F, S E STEPS: STATO
    // ----------------------------------------------------------
    // I testi dei campi delle costanti COSI' COME SONO SCRITTI (numeri o
    // espressioni a cascata, "A/10"): sono la fonte. Gli slider sono la vista
    // dei valori risolti (syncConstantSliders), il motore il derivato
    // (setEngineConstants). In Ray Marching il campo S e' lo Step Relax del
    // marcher. La logica legge m_scene.constants, non i widget.
    // Un QLineEdit non ha un documento separato che segua le scritture a
    // segnali bloccati: chi scrive un campo dal programma passa da
    // setConstText, la digitazione arriva dal textChanged (bindConstantFields).
    // I sette campi nell'ordine della cascata (B puo' citare A, S tutte).
    static const std::array<ConstField, 7> &constantFields();
    static QString constantName(ConstField field);
    QLineEdit *constantFieldEdit(ConstField field) const;
    QSlider *constantSlider(ConstField field) const;
    // Aggancia i campi a m_scene.constants e lo slider Steps a m_scene.steps. Subito dopo
    // setupUi, come bindEquationFields.
    void bindConstantFields();
    // Scrive un campo dal programma, a segnali bloccati. Lo slider NON lo
    // tocca: dopo una o piu' scritture, refreshConstantSliders (o una
    // pushConstantsToEngine, che li riallinea anche lei).
    void setConstText(ConstField field, const QString &text);
    void setConstValue(ConstField field, double value);   // formato 'g', 6
    // Tutti e sette in blocco (load: constantTextsFromItem), stessa regola.
    void setConstTexts(const ConstantTexts &k);
    void refreshConstantSliders();
    // ----------------------------------------------------------
    // LIMITI E PATH: STATO dei testi dei campi a una riga
    // ----------------------------------------------------------
    // Il dominio u/v/w, il taglio spaziale x/y/z del Ray Marching e i campi
    // dei path 4D e 3D COSI' COME SONO SCRITTI (numeri o espressioni). La
    // logica e il Save leggono m_scene.lim e m_scene.path, non i QLineEdit. L'aggancio e'
    // il textChanged del campo (bindLineFields): arriva per la digitazione e
    // per setText/clear a segnali vivi, i cui gestori sono solo derivazioni.
    // Le scritture a segnali BLOCCATI passano da setLineText. I validatori che
    // mettono il cursore sul campo sbagliato ricevono ancora il widget.
    // I testi x/y/z (min, max) dell'ultimo taglio applicato da applySpaceLimits:
    // lo slider di una costante li rivaluta, lo scritto dopo aspetta il Run.
    QString m_spaceLimitsApplied[6];
    // I 23 campi con la loro stringa nello stato.
    QList<QPair<QLineEdit *, QString *>> lineFieldTable();
    void bindLineFields();
    // Il testo dello stato per il campo `edit`, per le funzioni che ricevono
    // il campo come puntatore. Per un campo che non e' fra questi: il suo testo.
    QString lineText(const QLineEdit *edit) const;
    // Dal programma, a segnali bloccati: `state` e' un membro di m_scene.lim o m_scene.path.
    void setLineText(QString &state, const QString &text);
    // La VISTA dei 23 campi: i testi dello stato nei campi, a segnali bloccati
    // (nessuna conferma pendente, cursore all'inizio), poi le derivazioni che
    // i campi accenderebbero coi loro textChanged -- costanti in uso e tasti
    // Departure -- una volta sola. Chi assegna m_scene.lim / m_scene.path in
    // blocco (load, reset) la chiama dopo.
    void showLineFields();
    // I testi dei campi a una riga DAL PRESET, funzioni pure del file.
    static LimitTexts limitTextsFromItem(const LibraryItem &d);
    static PathTexts pathTextsFromItem(const LibraryItem &d);
    // Il ramo SCRIPT del load: il preset ha uno script e lo dichiara, o non ha
    // equazioni X valide (stessa condizione di applyCommonData).
    static bool loadsFromScript(const LibraryItem &d);
    // Equazioni, composizione, vincoli e flusso geodetico DAL PRESET.
    static EquationTexts equationTextsFromItem(const LibraryItem &d);
    // Domini delle costanti DAL PRESET: discrete ("A := int(1,6)") e minimi
    // ("F := min(0.3)"). Dallo script se la scena viene dallo script,
    // altrimenti dalla chiave "discreteConstants" del file (i minimi non ne
    // hanno una).
    static void constantDomainsFromItem(const LibraryItem &d,
                                        QHash<QString, DiscreteRange> *discrete,
                                        QHash<QString, float> *mins);
    // Le costanti DAL PRESET: i valori del file nel formato del load ('g', 6),
    // gia' scattati sui domini qui sopra.
    static ConstantTexts constantTextsFromItem(const LibraryItem &d);
    // Lo scatto di UNA costante sul suo dominio: intero piu' vicino dentro
    // [lo, hi], poi la soglia del minimo. Unica sede della regola.
    static float snapConstant(float v, const QString &letter,
                              const QHash<QString, DiscreteRange> &discrete,
                              const QHash<QString, float> &mins);
    // Equazione 3D, sezione 4D e rilievo DAL PRESET (la texture no: e' del
    // concetto texture). Un preset parametrico li lascia vuoti.
    static ImplicitTexts implicitTextsFromItem(const LibraryItem &d);
    // L'equazione 3D da dare al MOTORE: vuota o senza '=' (formato vecchio)
    // diventa la sfera di default, che non fa scattare il popup d'errore.
    static QString safeImplicitEquation(const QString &eq);
    // Steps: in parametrico la risoluzione della mesh, in Ray Marching i Ray
    // Steps. Lo slider e il campo ne sono la vista; il motore (setResolution /
    // setRaySteps) lo scrive chi chiama. setSteps: dal programma, a segnali
    // bloccati, col fondo corsa dello slider sul valore (pushStepsRange).
    void setSteps(int steps);
    // Fondo corsa dello slider Steps quando il valore si SCRIVE (campo, load):
    // kStepsSliderMax, o il valore se e' piu' grande. Lo slider stesso non lo
    // cambia: trascinandolo il fondo corsa resta quello scritto, come negli
    // slider delle costanti. A segnali bloccati: chi chiama non deve
    // stringerlo sotto il valore corrente.
    void pushStepsRange(int steps);
    // Il massimo che il campo Steps accetta (vedi kStepsPointBudget).
    int stepsLimit() const;

    bool m_blockTextureGen = false;
    // Alzato durante un cambio tab AUTOMATICO, cioe' deciso dal preset che si
    // sta caricando e non dall'utente. Due casi, stessa ragione:
    //  - una texture incompatibile col modo corrente (parametrica su RM o
    //    viceversa), che per essere mostrata impone il cambio;
    //  - un RECORD di modo opposto a quello a schermo (applyMotionExample
    //    forza il tab in base a data.isImplicitMode).
    // Quel setCurrentIndex fa scattare applyModeTabReset -> resetScene, che
    // richiude i rami della Library e ne azzera la selezione: giusto quando
    // l'utente scarta una superficie (tasto NEW, riclic sulla linguetta),
    // sbagliato qui, dove sta CARICANDO qualcosa e l'albero gli si chiuderebbe
    // sotto le dita perdendo il focus sull'item appena scelto.
    bool m_texModeSwitchInProgress = false;
    // Il ramo della Library da cui arriva cio' che ha IMPOSTO il cambio:
    // treeTextures per la texture incompatibile, treeMotions per il record di
    // modo opposto, treeScenes per l'ambiente di una scena (m_loadingSceneFile).
    // resetScene non lo deseleziona. Lo dichiara chi alza il flag
    // qui sopra, invece di dedurlo da m_lastLoadedLibraryItem: le texture non
    // aggiornano quel puntatore, quindi dopo un record una texture incompatibile
    // lasciava "protetto" il ramo Record e il vecchio record restava evidenziato
    // su una scena che non era piu' la sua.
    QTreeWidget *m_modeSwitchSourceTree = nullptr;
    // Alzato quando l'utente ANNULLA il cambio di modalita' dal dialogo del
    // lavoro non salvato: tabBarClicked non puo' impedire a Qt di cambiare
    // linguetta, quindi si lascia scattare currentChanged e si dice ad
    // applyModeTabReset di non resettare nulla; subito dopo il tab torna
    // dov'era. Senza, "Cancel" avrebbe comunque distrutto la scena.
    bool m_suppressNextModeTabReset = false;
    // Gemello del precedente per il sotto-tab implicito (3D <-> Cross Section):
    // il cambio di sotto-tab carica la superficie di default e butta via la
    // scena esattamente come il cambio di modalita', quindi la conferma del
    // lavoro non salvato passa dallo stesso schema. Vedi il connect su
    // subTabImplicit->tabBar().
    bool m_suppressNextSubTabReset = false;
    // Gemello per il sotto-tab parametrico (Surface <-> Tubes), stesso schema:
    // vedi il connect su subTabParametric->tabBar().
    bool m_suppressNextTubesTabReset = false;

    // Riclic sulla linguetta GIA' ATTIVA ("ricomincia da capo"), distinto dal
    // cambio di modalita' vero. resetScene riceve solo l'indice di arrivo e non
    // puo' dedurlo: senza questo flag, tornare in Parametrico ripristinava
    // nell'editor lo script della texture appena azzerata, perche' il ramo di
    // allineamento non sa che questa volta la texture non sopravvive.
    bool m_sameTabRestart = false;

    QString lastTextureFolder;
    // NOME della texture di libreria attualmente in uso, salvato nel record
    // come texture["libName"] e riletto per ritrovarla nell'albero.
    // Serve perche' il focus in libreria si decide per UGUAGLIANZA DEL CODICE
    // (TextureCode::itemMatchesCode): un record porta la sua copia del sorgente, e
    // BASTA ritoccare la texture in libreria -- aggiungere uno slider, correggere
    // un commento -- perche' i record che la usano non la riconoscano piu'.
    // E' lo stesso schema con cui le texture IMMAGINE non hanno mai avuto il
    // problema: li' il confronto passa dal nome file nel tag //IMG:, che
    // sopravvive a qualunque modifica del codice attorno.
    // Vuoto = texture scritta a mano (non viene da libreria): in quel caso
    // l'unico aggancio possibile resta il codice.
    // Vale per la SOLA texture globale di superficie: lo sfondo ha la sua ancora,
    // qui sotto. Leggerla per cercare lo sfondo portava il focus sulla superficie.
    // Ancora gemella per la texture DI SFONDO: stesso ruolo, stesso ciclo di vita
    // (scritta caricando la texture dalla libreria col bersaglio Background,
    // salvata nel record in "background"/"libName", letta al load, azzerata dal
    // reset di scena). Senza, uno sfondo il cui codice e' cambiato in libreria
    // perdeva il focus e nessun Sync poteva riallinearlo.
    // Ancora del SUONO: nome della voce della Library Sounds da cui viene
    // l'audio in scena, salvato nel record come "soundLibName". Il suono vive
    // solo come codice dentro texture.code (//MUSIC: o blocco SOUND_BEGIN),
    // quindi un ritocco dello script in libreria (es. il volume finale) gli
    // faceva perdere il focus. Scritta dal click in Library, letta al load,
    // azzerata dal reset di scena e dal load di una superficie.

    // File del RECORD attualmente in scena. Serve a "Sync Focused Texture", che
    // deve agire solo quando il click destro cade sul record caricato: la
    // selezione dell'albero non basta, segue il click e non dice cosa c'e'
    // davvero a schermo. Vuoto = nessun record caricato (scena costruita a mano,
    // superficie sola, o dopo un NEW).
    QString m_currentRecordPath;
    QString m_currentTexturePresetPath;

    // Lo script di superficie dell'ultimo Run o del preset: quello a schermo, e
    // quello che il Save scrive. (Era la property dinamica "rawSurfaceScript".)
    // Corpo GLSL dello script metrico (direttive := rimosse, non tradotto).
    // Non vuoto = il flusso geodetico usa il tensore g_ij dello script invece
    // della metrica indotta dall'embedding X/Y/Z/P.
    QString m_metricScriptBody;
    // Run dello script lanciato dal LOAD di un preset: lo stato salvato
    // (limiti, costanti, steps e condizioni iniziali, eventualmente modificati
    // dall'utente dopo il Run), gia' assegnato da applyCommonData, ha la
    // precedenza sulle direttive := dello script, che valgono solo al Run
    // dell'utente (parseAndApplyScriptParams non applica i valori; lo script
    // metrico riempie solo le condizioni iniziali vuote).
    bool m_scriptRunFromLoad = false;
    // Firma dell'ultima combinazione metrica+condizioni per cui è già stato
    // mostrato l'avviso "costante ambigua": evita di ripeterlo a ogni frame di
    // animazione o a ogni tweak di slider con la stessa configurazione.
    QString m_lastAmbiguousConstSig;
    void checkMetricConstantAmbiguity();
    // COSTANTE CONTESA fra superficie e texture. Le sette costanti A..F/S sono
    // un solo set globale (un unico mathParams nell'UBO): se la texture che si
    // sta applicando rivendica una lettera gia' usata dalla superficie, quello
    // slider ne muove due insieme -- es. la massa del buco nero e la densita'
    // delle scanline. Non e' un errore (puo' essere voluto), quindi si CHIEDE:
    // false = l'utente ha annullato, la texture non va applicata.
    // La libreria di fabbrica non ha conflitti: il caso nasce quando l'utente
    // unisce una superficie e una texture scritte separatamente.
    // forBackground: la texture in arrivo va sullo SFONDO. Cambia solo CONTRO
    // COSA si confronta -- sfondo vs (superficie + texture), texture vs
    // (superficie + sfondo) -- perche' i tre moduli leggono lo stesso
    // mathParams e ogni coppia puo' contendersi una lettera.
    bool confirmTextureConstantClash(const QString& texCode, const QString& dispCode,
                                     bool forBackground);
    // Mappa di visualizzazione (embedding) di uno script metrico. Salva i campi
    // x/y/z/p in root solo se sono una mappa custom (non la carta identità);
    // applica al load reimpostando i campi. Vuoto = identità, non serializzato.
    void writeMetricDisplayMap(QJsonObject& root) const;
    bool metricDisplayMapIsCustom() const;

    // ==========================================================
    // MOTION & PATHS
    // ==========================================================
    QTimer *navTimer;
    // Attesa fra lo scatto della pressione e la ripetizione continua di
    // navTimer (vedi connectNavButton): un clic e' UNO scatto esatto.
    QTimer *m_navRepeatDelay = nullptr;
    QSet<int> activeNavActions;
    // Uno scatto delle azioni date, con la misura dei delta del readout 4D:
    // onNavTimerTick lo chiama su tutte le azioni attive, la pressione di un
    // tasto sulla sola azione di quel tasto.
    void stepNavActions(const QSet<int> &actions);
    // Tasti di spostamento a click dei dock 3D/4D (X±, Y±, left, right, roll, ...),
    // raccolti in connectNavButton per abilitarli/disabilitarli in blocco: durante
    // un path la telecamera segue il percorso e questi comandi non hanno senso.
    QVector<QPushButton*> m_navButtons;

    // I PATH DELLA CAMERA (4D e 3D): orologi, tempi, posa del path 4D e la
    // camera che ne segue la traiettoria (camerapaths.h). Creati in
    // setupMotionDocks; nullptr fino ad allora, e qualcuno chiede gia' prima se
    // un path e' in corso (updateProjectionButtonText, ~700 righe prima nel
    // costruttore): per questo si chiede SEMPRE a pathRunning, che regge il
    // nullptr. Un puntatore non inizializzato faceva crashare l'avvio su iOS
    // (EXC_BAD_ACCESS in QBindingStorage::registerDependency).
    CameraPaths *m_paths = nullptr;
    bool pathRunning(CameraPaths::Path p) const { return m_paths && m_paths->isRunning(p); }

    // LA GUIDA LIBERA (cameradrive.h, mainwindow_drive.cpp). Il tasto
    // DRIVE nella barra di stato, accanto a Perspective, la accende e la
    // spegne (anche Esc sulla vista, e il master STOP). E' il terzo moto della
    // camera dell'ambiente, esclusivo col path e con le rotazioni
    // dell'ambiente: accenderla li ferma (in una scena gli altri oggetti
    // continuano), e un Departure o un GO dell'ambiente la congedano col suo
    // volo (releaseDriveCamera), come una scena nuova. Spenta tiene la camera
    // come un path fermo: il cursore T e il RESET muovono il volo registrato.
    CameraDrive *m_drive = nullptr;
    QPushButton *m_btnDrive = nullptr;
    QLabel *m_driveHud = nullptr;       // l'indicatore sulla vista (non entra nei video)
    // GLI STICK E I TASTINI A TOCCO sulla vista (iPhone, iPad, Android): li
    // disegna un pannello trasparente, il tocco lo gestisce InputHandler.
    QWidget *m_driveTouchOverlay = nullptr;
    bool m_driveTouchUiForced = false;  // i test li accendono anche sul desktop
    // Accesa da una vista esterna di una scena curva (l'ortogonale di H3, la
    // stereografica e l'ortogonale di S3): la sua proiezione. Si vola in
    // prospettiva, e spegnendo si torna li'; -1 se si e' partiti da dentro.
    int m_driveLeftProjection = -1;
    bool driveTouchUi() const;
    // Si puo' accendere: solo in una scena (3D, 4D, H3, S3), non in vista 2D.
    bool driveAvailable() const;
    bool driveRunning() const;
    // Accesa, e non sta rifacendo un volo registrato: la camera la porta chi guida.
    bool drivePiloted() const;
    bool driveOwnsCamera() const;
    void setupDrive();
    void onDriveClicked();
    void startDrive();
    // IL MOTO CHE DRIVE HA FERMATO (scelta dell'utente, 2026-12-04): la
    // rotazione o il path dell'ambiente in corso all'accensione ("rotation",
    // "path4D", "path3D"; vuoto se non si muoveva niente). Le uscite
    // dell'utente (il tasto, Esc, il cerchio del pad) lo fanno ripartire (la
    // rotazione da dove la guida ha lasciato la camera, il path dalla sua
    // traiettoria), e il volo si scarta (T ha un solo padrone); se non c'era
    // niente, il volo resta. Il master STOP, il cambio
    // di spazio e la vista 2D spengono la guida senza farlo ripartire
    // (resumeEnvironmentMotion falso): il master START lo riavvia, come ogni
    // moto della camera, e non riaccende mai DRIVE, che ha il suo tasto.
    QString m_driveStoppedMotion;
    void stopDrive(bool resumeEnvironmentMotion = false);
    // I PULSANTI A SCATTO del pad nella guida (onGamepadButton li passa qui
    // per primi): Triangle accende e spegne DRIVE, anche da fuori; a guida
    // accesa Circle la spegne, la croce su e giu' raddoppia o dimezza le
    // velocita', gli altri non fanno niente (i tenuti li legge
    // DriveControls::setPad). true = il pulsante e' della guida.
    bool handleDrivePadButton(GamepadButton button);
    void releaseDriveCamera();
    void refreshDriveButton();
    void refreshDriveHud();
    // IN VOLO NELLE SCENE H3 E S3 LA PROIEZIONE E' LA PERSPECTIVE (scelta
    // dell'utente, 2026-12-16): le viste da fuori mostrano un modello dello
    // spazio dove la camera non si vede. true = il tasto Projection e' spento.
    bool driveLocksProjection() const;
    void refreshProjectionForDrive();
    // Verso W si va dove vanno i tasti P+/P- del dock 4D.
    bool driveMovesW() const;
    // LA SELEZIONE NELLA GUIDA (scelta dell'utente, 2026-12-11): l'ambiente,
    // finche' DRIVE e' acceso. I comandi del volo che dipendono dal
    // selezionato (W: la sezione o l'osservatore 4D, driveMovesW e
    // GLWidget::cutsSection) agivano sull'oggetto scelto, che cambiava
    // dimensioni. startDrive seleziona l'ambiente; l'elenco degli oggetti, il
    // selettore della barra di stato e Add si spengono (refreshObjectsUi), e
    // le selezioni dall'interfaccia e Add to Scene si rifiutano (true = no).
    bool driveRefusesSelection(int index) const;
    void refreshDriveSelectionLock();
    // Il volo di un record o di una scena (LibraryItem::driveFlight): la
    // camera all'inizio del volo, e col moto "drive" la guida riparte, come
    // il path di un record. Salvato a guida spenta (CameraDrive::stoppedAt):
    // spenta, con la vista e il T di allora.
    void applyDriveFlight(const LibraryItem &d);

    // ==========================================================
    // IL VOLUME DELLA SCENA (mainwindow_volume.cpp)
    // ==========================================================
    // Il bersaglio Volume del Renderer (nelle scene R3, H3 e S3) e i suoi
    // cursori Scale, Reach, Density, Quality. Lo stato e' in m_scene: il volume
    // del selezionato (ObjectState::volume; dell'ambiente il gas della scena,
    // di un oggetto il gas dentro di lui), Reach e Quality della scena; il
    // motore ne e' la copia (syncVolumeToEngine).
    void setupVolumeControls();
    // Il radio Volume c'e' solo in una scena R3, H3 o S3, e per un oggetto se
    // ha un dentro (GLWidget::objectVolumeHasInside); senza, col bersaglio
    // Volume il dock torna sullo sfondo.
    void refreshVolumeTargetAvailability();
    bool volumeTargetAvailable() const;
    // I cursori e le loro etichette dallo stato.
    void refreshVolumeControls();
    // Il clic su Volume: lo stato, poi checkbox, colori, Script e Library.
    void enterVolumeTarget();
    void onVolumeCheckboxToggled(bool checked);
    void applyLibraryTextureToVolume(const LibraryItem &data);
    // Il Run del dock Script col bersaglio Volume: compila e applica.
    void applyVolumeScript(const QString &code);
    // Il motore dalla scena: acceso, codice, colori, cursori.
    void syncVolumeToEngine();
    // L'orologio del volume secondo le regole degli altri: master, stop a mano, tempo nel codice.
    bool volumeWantsClock() const;
    // IL VOLUME DEL SELEZIONATO NEL MOTORE (2026-12-11): l'ambiente ha il volume
    // della scena (GLWidget::setVolume*), un oggetto il suo (setObjectVolume*).
    // Chi agisce sul volume del dock passa di qui.
    bool editedVolumeAnimating() const;
    void setEditedVolumeAnimating(bool animating);
    void resetEditedVolumeTime();
    bool editedVolumeShown() const;
    QString editedVolumeError() const;
    bool validateEditedVolumeCode(const QString &code, QString *error) const;
    void pushVolumeColors();
    bool volumeHasContent() const;
    // Il blocco "volume" del record dell'ambiente, e il suo contrario.
    QJsonObject volumeJson() const;
    static void volumeFromJson(const QJsonObject &json, SceneState *s);
    QRadioButton *m_radioVolume = nullptr;
    QWidget *m_volumePanel = nullptr;
    QSlider *m_volumeScaleSlider = nullptr;
    QSlider *m_volumeReachSlider = nullptr;
    QSlider *m_volumeDensitySlider = nullptr;
    QSlider *m_volumeQualitySlider = nullptr;
    QLabel *m_volumeScaleLabel = nullptr;
    QLabel *m_volumeReachLabel = nullptr;
    QLabel *m_volumeDensityLabel = nullptr;
    QLabel *m_volumeQualityLabel = nullptr;

    // LA TRAIETTORIA DEI PATH DELLA CAMERA MODELLATA COL MOUSE (pathreshape.h).
    // Col tasto MOUSE: PATH (seconda riga dei dock dei path, accanto a RESET),
    // con l'ambiente selezionato e fuori dal REC, il mouse ruota (sinistro; con
    // Maiuscole verso W nel path 4D), sposta (destro) e scala (rotella) la
    // traiettoria del path che ha la camera, in corsa o fermo; il risultato si
    // riscrive nei campi e si ricompila al volo (fermo, la camera va subito
    // sulla traiettoria nuova, allo stesso t). A path in corsa il tasto e'
    // spento su PATH (SCENE non farebbe nulla); lo Stop torna a SCENE, il
    // mouse di sempre. RESET riporta i campi di prima del
    // primo gesto. Solo l'ambiente: con un oggetto selezionato i campi sono i
    // suoi e il mouse resta quello di prima.
    PathReshape m_reshape3D{3};
    PathReshape m_reshape4D{4};
    // I testi dell'ultima compilazione riuscita del path 4D
    // (compilePath4DFromFields): un Invio o un Departure che li cambia e' un
    // salto della traiettoria (GLWidget::markPathUpJump); il mouse la cambia a
    // piccoli passi.
    QStringList m_compiledPath4D;
    QPushButton *m_btnPathReset3D = nullptr;
    QPushButton *m_btnPathReset4D = nullptr;
    QPushButton *m_btnPathMouse3D = nullptr;
    QPushButton *m_btnPathMouse4D = nullptr;
    bool m_mouseShapesPath = false;      // MOUSE: PATH
    bool m_reshapeSawRunning = false;    // un path era in corsa al refresh di prima
    void setupPathReshape();
    // Il path da modellare e' quello che ha la camera (cameraPath).
    bool pathReshapeAllowed() const;
    void onPathReshapeGesture(int gesture, float dx, float dy);
    PathReshape &pathReshape(CameraPaths::Path p) { return p == CameraPaths::Path4D ? m_reshape4D : m_reshape3D; }
    // Le coordinate della traiettoria nello stato della scena: X, Y, Z (e W
    // nel 4D) dell'ambiente.
    QList<QString *> pathReshapeSlots(CameraPaths::Path p);
    QStringList pathReshapeFields(CameraPaths::Path p);
    // Scrive i campi (a segnali bloccati: e' il programma che scrive) e, a
    // path in corsa, ricompila come l'Invio.
    void writePathReshapeTexts(CameraPaths::Path p, const QStringList &texts);
    void resetPathReshape(CameraPaths::Path p);
    // Sessione nuova (load, NEW): le modifiche di prima non si riportano piu'.
    void forgetPathReshapes();
    // RESET acceso solo se c'e' una modifica ancora nei campi; una modifica
    // che non e' piu' nei campi (digitati, caricati) si dimentica qui.
    void refreshPathReshapeButtons();
    // Gli assi dello schermo (lato, alto, indietro; nel 4D anche W) nelle
    // coordinate delle equazioni del path, e quanto vale un pixel alla
    // distanza della camera dal centro delle equazioni.
    struct PathAxes { QVector4D right, up, back, ana; float pixel = 0.0f; };
    bool pathScreenAxes(CameraPaths::Path p, PathAxes *axes);

    // Avanzamento per tick dei due path. STATO: m_scene.pathSpeed3D/4D, in unita'
    // dello slider (1..100); speed3DSlider/speed4DSlider ne sono la vista
    // (setPathSpeed3D/4D a segnali bloccati; il trascinamento scrive lo stato).
    float pathSpeed3D() const;
    float pathSpeed4D() const;
    void setPathSpeed3D(int speed);
    void setPathSpeed4D(int speed);

    // (FOV dei path: m_scene.fov.)

    // (Base dell'orientamento 4D del path e "primo Departure della sessione":
    // in CameraPaths, captureBase4D e takeFirstStart.)

    // Vista dei due path: UNICO punto che scrive m_scene.pathViewMode4D /
    // m_scene.pathViewMode3D e il testo dei loro tasti (pushView / pushView3D).
    void setPathViewModes(CameraPathMode mode4D, CameraPathMode mode3D);
    // Comandi dei moti camera ai default della scena nuova (NEW, cambio di
    // modalita' o di sotto-tab, load): viste Tangent, velocita' dei path 10,
    // nessun moto "ultimo avviato", nessun path compilato nel motore. I record
    // riscrivono subito dopo i propri valori.
    void resetMotionControls();
    // Ultimo moto camera avviato ("rotation" | "path4D" | "path3D", "" = mai):
    // con rotazioni e path entrambi compilati, applyStartSideEffects riavvia
    // SOLO questo (la vecchia cascata faceva vincere sempre il path 3D). Al
    // load di un record viene impostato dalla chiave JSON "activeMotion".

    bool m_masterStopped = false;
    // L'utente ha fermato il suono ESPLICITAMENTE (tasto Stop Sound): in tal caso
    // applyStartSideEffects() non deve riaccenderlo a ogni re-commit di equazione/
    // texture (Enter ad animazione attiva passa per onStartClicked). Si riarma solo
    // su un vero master Start. Stesso pattern di m_masterStopped.
    bool m_userStoppedSound = false;

    // Stessa famiglia di m_userStoppedSound, per gli altri moduli: l'utente ha
    // fermato ESPLICITAMENTE il clock (Stop del dock texture/script o del dock
    // Equations). Senza questi flag lo stop viveva solo nel GLWidget e ogni
    // ricalcolo globale (applyAnimationState) lo sovrascriveva: con path,
    // rotazioni o t-motion in corso, accendere lo sfondo o togglare la checkbox
    // Texture faceva RIPARTIRE la texture (o la geometria) fermata a mano.
    // Si riarmano su Run esplicito del proprio modulo, load di preset/record
    // e master Start (il master governa tutti i moduli).
    bool m_userStoppedTexClock  = false;
    bool m_userStoppedBgClock   = false;
    bool m_userStoppedVolumeClock = false;
    bool m_userStoppedGeomClock = false;
    // CHI CHIEDE IL RUN (punto 5, tappa 5.5). Prima lo si deduceva da sender(),
    // da flag alzati attorno alla chiamata (Invio, commit di servizio) e da
    // m_populatingFields (load): ora e' un argomento di runScene.
    enum class RunOrigin {
        Program,        // altri percorsi del programma (texture dalla libreria...)
        MasterButton,   // tasto master START/STOP
        DockRun,        // tasti Run del dock Equations (parametrico / Ray Marching)
        EnterKey,       // Invio su un campo equazione: come il Run, riaccende il
                        // clock della geometria fermato a mano (gli altri
                        // percorsi senza tasto non devono)
        ServiceCommit,  // commit di servizio (Invio su una costante o su un
                        // limite): applica senza far ripartire moto, rotazioni
                        // e audio
        Load            // il Run lanciato dal load di un preset: la scena e' il
                        // file, niente popup di equazioni incomplete
    };
    // Il corpo del Run. onStartClicked (lo slot dei tasti) ricava l'origine dal
    // sender; dockBtn e' il tasto del dock premuto (per il suo STOP).
    void runScene(RunOrigin origin, QPushButton *dockBtn = nullptr);

    // Campi numerici del dock 4D: quanto l'utente ha mosso COI TASTI da
    // resetNav4DBaseline in poi. Si ACCUMULA qui a ogni scatto, invece di
    // dedurlo per differenza da una fotografia dello stato 4D.
    // La differenza non funzionava: omega/phi/psi avanzano anche da soli
    // (GLWidget::advanceRotationsBy, rotazioni 4D in corsa) e la stessa camera
    // e' mossa dal path, quindi "stato corrente - baseline" conteneva pure il
    // moto automatico. Bastava premere un tasto qualsiasi perche' il campo di
    // omega saltasse di colpo a tutta la rotazione accumulata nel frattempo --
    // un numero che l'utente non aveva prodotto.
    // Accumulando solo gli scatti, ogni campo riporta i suoi e nient'altro, e
    // i moti automatici non lo toccano.
    QVector4D m_nav4DDeltaObs = QVector4D(0.0f, 0.0f, 0.0f, 0.0f); // X/Y/Z, e W = P parametrico
    float     m_nav4DDeltaCsP   = 0.0f;   // P in Ray Marching (quota della sezione)
    float     m_nav4DDeltaOmega = 0.0f;
    float     m_nav4DDeltaPhi   = 0.0f;
    float     m_nav4DDeltaPsi   = 0.0f;
    // Stesso ruolo, per gli orologi delle SINGOLE mesh: alzato dallo Stop in
    // ambito "Mesh", impedisce ai ricalcoli di applyAnimationState (commit di
    // equazione, load, toggle sfondo) di riaccendere una fascia fermata a mano.
    // Non distingue QUALE fascia: e' un gate sul ricalcolo di massa, non lo
    // stato dei singoli orologi, che vivono in MeshPart::texAnimating.
    bool m_userStoppedMeshTexClock = false;
    // Stesso ruolo per l'orologio della texture del BORDO: alzato dallo Stop
    // del dock Script col bersaglio Border, riarmato da master Start, Run,
    // Library e da una scena nuova (setBorderUI).
    bool m_userStoppedBorderTexClock = false;

    // Moto CAMERA (path 4D/3D o rotazioni GO) fermato ESPLICITAMENTE: STOP su
    // Departure, pausa del GO o master STOP. Senza questo flag un commit di
    // equazione (Enter -> onStartClicked -> applyStartSideEffects) riavviava
    // m_scene.lastCameraMotion pur con tutto fermo a mano. Si riarma su master Start,
    // avvio esplicito di un moto camera e load di preset/record (applyCommonData).
    bool m_userStoppedCameraMotion = false;

    // LAVORO NON SALVATO, PER VALORE. La scena e' "da salvare" quando il suo
    // stato DIFFERISCE da quello dell'ultimo momento pulito (load di un preset o
    // di un record, reset, salvataggio), non quando un controllo e' stato
    // toccato: riportare uno slider dov'era la rende di nuovo pulita, e un
    // comando che nessuno aveva cablato e' protetto lo stesso.
    //
    // Lo stato si legge dall'IMPRONTA della scena (sceneFingerprint): cio' che
    // Save Record scriverebbe adesso, appiattito in chiave -> valore. Ogni
    // chiave appartiene a una parte, e le parti seguono le regole decise per
    // l'avviso "vuoi salvare?":
    //   PartCore        comandi che agiscono subito (aspetto, costanti, moti,
    //                   path, limiti per-mesh...): contano appena cambiano.
    //   PartSurfaceText equazioni, limiti, script della superficie: contano
    //                   solo DOPO che sono andati a schermo (m_appliedSurface),
    //                   non mentre sono testo scritto e mai eseguito o che da'
    //                   errore.
    //   PartTexture     texture di superficie, di sfondo e delle fasce: lavoro
    //                   del MODULO texture, col suo avviso e il suo ramo.
    //   PartSound       il suono: lavoro del MODULO suono.
    // La POSA (camera, angoli 4D, osservatore) non e' nell'impronta: la muovono
    // anche rotazioni e path, da soli. Che l'abbia mossa l'utente lo dicono gli
    // eventi (m_viewTouched), come lo stato di esecuzione in genere.
    using SceneFingerprint = QMap<QString, QJsonValue>;
    enum FingerprintPart { PartCore, PartSurfaceText, PartTexture, PartSound };
    static FingerprintPart fingerprintPart(const QString &key);
    SceneFingerprint sceneFingerprint() const;
    static SceneFingerprint fingerprintSlice(const SceneFingerprint &fp, FingerprintPart part);

    SceneFingerprint m_cleanScene;      // tutta l'impronta all'ultimo momento pulito della scena
    SceneFingerprint m_appliedSurface;  // PartSurfaceText com'era l'ultima volta che e' andato a schermo
    SceneFingerprint m_cleanTexture;    // PartTexture all'ultimo momento pulito del MODULO
    SceneFingerprint m_cleanSound;      // PartSound, idem
    // Texture e suono presi dalla LIBRARY dopo l'ultimo momento pulito della
    // scena: non sono lavoro del modulo (sono gia' su disco), ma la scena che li
    // usa e' cambiata, e il record e' l'unico file che lo conserva.
    SceneFingerprint m_pickedTexture;
    SceneFingerprint m_pickedSound;
    bool m_viewTouched = false;         // posa mossa dall'utente (mouse, touch, tasti di camera)
    // Le texture la cui inquadratura 2D e' stata mossa nella vista piatta (per
    // nome, vedi textureOwnerOfKey).
    QSet<QString> m_textureViewTouched;
    bool m_lastSaveSucceeded = false;   // esito dell'ultimo salvataggio (lo legge confirmDiscardUnsaved)

    // LE TEXTURE DEL MODULO. Il modulo texture e' fatto di texture
    // indipendenti -- della superficie, dello sfondo, del bordo, di ogni
    // fascia -- e una scelta in Library, un Save Texture o il checkbox che la
    // spegne agiscono sulla SOLA texture del bersaglio. L'avviso deve
    // difendere quella e nessun'altra: guardando il modulo intero, caricare
    // uno sfondo chiedeva di salvare la texture della superficie modificata,
    // che restava dov'era. E dopo il caricamento l'intero modulo risultava
    // pulito: la texture della superficie, ancora modificata, non era piu'
    // difesa da nessuno.
    // Il nome di una texture e' il primo tratto delle sue chiavi
    // nell'impronta: "texture" (superficie), "background", "border",
    // "meshParts[i]".
    static QString textureOwnerOfKey(const QString &key);
    QString targetTextureOwner() const;   // la texture del bersaglio corrente

    // I momenti PULITI. Scena: tutto e' su disco o appena caricato. Surface:
    // Save Surface (i moduli texture/suono restano com'erano). Texture/suono
    // "picked": presi dalla Library; "saved": scritti nel loro file.
    void markSceneClean();
    void markSurfaceSaved();
    // La texture `owner` e' quella appena presa dalla Library: diventa pulita,
    // e con lei cio' che il caricamento ha cambiato rispetto a `before`. Le
    // altre texture restano com'erano, modificate comprese.
    void markTexturePicked(const SceneFingerprint &before, const QString &owner);
    void markTextureSaved();   // la texture del bersaglio e' su disco
    void markSoundPicked();
    void markSoundSaved();
    // Il testo della superficie e' andato a schermo (Run riuscito, limite
    // confermato): da qui conta per l'avviso. `prefixes` vuoto = tutte le chiavi.
    void noteSurfaceApplied(const QStringList &prefixes = QStringList());
    // `owner` vuoto = una texture qualunque del modulo.
    bool textureModuleDirty(const QString &owner = QString()) const;
    bool soundModuleDirty() const;
    // Le chiavi che rendono sporchi scena e moduli ("scena:colors/alpha"...):
    // per i test e per la diagnosi.
    QStringList unsavedKeys() const;
    // La parte di unsavedKeys che riguarda l'OGGETTO SELEZIONATO (con la
    // scena che lui vede): il confronto delle impronte di sempre. Il resto
    // (2.0) sono gli oggetti aggiunti/tolti/spostati e gli altri oggetti
    // lasciati modificati (ObjectSession::dirtyAtClose).
    QStringList objectUnsavedKeys() const;
    // Scena salvata o caricata: ogni oggetto torna pulito (lo si seleziona
    // per fotografarlo), e gli oggetti non risultano piu' cambiati.
    void markWholeSceneClean();
    // Oggetti aggiunti, tolti o spostati dall'ultimo momento pulito.
    bool m_sceneObjectsChanged = false;
    // Cambi che NON sono lavoro dell'utente (il checkbox che mostra/nasconde la
    // texture, la trasparenza tolta dal watchdog): cio' che cambia mentre la
    // guardia e' viva entra anche nei riferimenti puliti, cosi' una scena pulita
    // resta pulita e una sporca resta sporca.
    void absorbChangesSince(const SceneFingerprint &before);
    struct AbsorbChangesGuard {
        MainWindow *w;
        SceneFingerprint before;
        explicit AbsorbChangesGuard(MainWindow *mw) : w(mw), before(mw->sceneFingerprint()) {}
        ~AbsorbChangesGuard() { w->absorbChangesSince(before); }
    };
    // Scelta in Library, qualunque uscita abbia: all'uscita la texture del
    // bersaglio e' quella della Library (markTexturePicked). Bersaglio e
    // impronta si leggono all'INGRESSO, prima che il caricamento li cambi.
    struct TexturePickedGuard {
        MainWindow *w;
        SceneFingerprint before;
        QString owner;
        explicit TexturePickedGuard(MainWindow *mw)
            : w(mw), before(mw->sceneFingerprint()), owner(mw->targetTextureOwner()) {}
        ~TexturePickedGuard() { w->markTexturePicked(before, owner); }
    };
    // Momento pulito all'uscita da un load o da un reset, qualunque uscita sia.
    // E' anche l'apertura della scena: la sua posa e' quella a cui torna il RESET.
    struct SceneCleanGuard {
        MainWindow *w;
        ~SceneCleanGuard() { w->markSceneClean(); w->captureStartPose(); }
    };
    // POSA D'APERTURA DELLA SCENA (load, reset, NEW, avvio). Non al Save: il
    // RESET riporta a come la scena si e' presentata, non all'istante in cui
    // e' stata salvata.
    void captureStartPose();
    GLWidget::Framing m_startFraming;
    // LA CAMERA D'APERTURA ESATTA, quando la Framing libera non la sa dire: una
    // scena passata da H3 a R3 (switchSceneSpace) la cui camera d'apertura ha
    // l'alto lungo z guardando nel piano xy (GLWidget::freeCameraReaches). Il
    // RESET View in R3 la rimette (setEuclideanCameraPlacement). La azzerano
    // captureStartPose, l'ingresso in H3 e la fine della scena.
    std::optional<QMatrix4x4> m_startCameraPlacement;
    GLWidget::Orientation m_startOrientation;
    // La rotazione della scena data dall'ambiente (GLWidget::sceneRotation)
    // all'apertura: quella del file per una scena, dritta altrimenti.
    GLWidget::SceneRotation m_startSceneRotation;
    float m_startFov = 45.0f;

    // Salvataggio in corso DENTRO la conferma "vuoi salvare?": la libreria si
    // aggiorna ma il focus non si sposta sul file salvato, perche' subito dopo
    // viene caricato un altro preset ed e' QUELLO che si sta guardando. Lo
    // legge refreshAndSelectPreset, che i writer chiamano a 100ms -- cioe' a
    // caricamento gia' avvenuto. Rilasciato con lo stesso ritardo, dopo che
    // quei timer sono scattati.
    bool m_suppressSelectAfterSave = false;

    // ULTIMO ITEM DELLA LIBRARY EFFETTIVAMENTE CARICATO (superficie o record).
    // Serve a rimettere il focus dov'era quando l'utente ANNULLA il caricamento
    // di un preset: senza, l'albero resta deselezionato e non indica piu' nulla.
    // Puo' vivere in un albero diverso da quello cliccato (una superficie mentre
    // si clicca un record), per questo si risale a `previous->treeWidget()`.
    // Azzerato dove gli alberi vengono ricostruiti (refreshLibrary): non essendo
    // QTreeWidgetItem un QObject, nessun QPointer lo azzera da solo e il
    // puntatore resterebbe pendente.
    QTreeWidgetItem *m_lastLoadedLibraryItem = nullptr;

    // All'uscita dello scope, se durante la sua vita nessun errore e' stato
    // mostrato all'utente, il Run e' RIUSCITO: le costanti si riallineano e il
    // testo della superficie conta come andato a schermo (noteSurfaceApplied). Da istanziare in cima a OGNI
    // funzione che applica la superficie (onStartClicked, onRunCurrentScript):
    // funziona qualunque sia l'uscita presa, e quelle funzioni ne hanno decine.
    // NB: dichiarata fuori dalle sezioni slot -- moc rifiuta le struct li'.
    struct RunOutcomeGuard {
        MainWindow *w;
        quint64 before;
        bool armed;
        // false quando la chiamata non ha portato a schermo il testo della
        // superficie (Stop del dock o del master) o non le equazioni (commit di
        // servizio, che riusa quelle gia' applicate).
        bool surfaceApplied = true;
        bool equationsApplied = true;
        // LO SNAPSHOT DEL PROLOGO di runScene (m_eqApplied, nei Run dati dal
        // tasto) si prende prima di validare: chi legge l'applicato durante il
        // Run lo trova gia' nuovo. Se il Run fallisce prima che un ramo applichi
        // le equazioni (nessuno snapshot dopo il suo, m_eqSnapshotSerial), lo
        // snapshot torna com'era: a schermo c'e' la superficie di prima, e il
        // campo modificato resta segnato come non applicato. Prima restava lo
        // scritto, e il segno spariva (P rifiutata in una scena 3D, errori di
        // sintassi, collasso). Vuoto = il Run non l'ha preso.
        std::optional<std::optional<EquationTexts>> eqAppliedBefore;
        quint64 eqSnapshotSerial = 0;
        int eqObject = -1;   // l'oggetto selezionato allo snapshot
        explicit RunOutcomeGuard(MainWindow *mw, bool arm = true);
        ~RunOutcomeGuard();
    };

    // QUALE DOCK DEFINISCE LA SUPERFICIE A SCHERMO. Stato ESPLICITO, non
    // dedotto: la versione precedente lo indovinava a ogni battitura guardando
    // se i campi erano pieni ("default a schermo" + "script non vuoto"), e
    // la deduzione si sfasava dalla realta' in entrambi i versi -- m_scene.surfaceScriptText
    // non veniva mai svuotato da un Run delle equazioni (avviso a sproposito),
    // e chi costruiva nel dock Script partendo dal default lasciava il flag di
    // default acceso per sempre (avviso mai piu' mostrato).
    //
    // Cambia SOLO al load di preset/record e al reset di modalita'. Il Run NON
    // la sposta: all'altro dock non ci si arriva in stato scrivibile senza aver
    // gia' visto l'avviso, e farla trasferire dal Run generava ereditarieta' di
    // impostazioni fra i due moduli.
    enum SurfaceOrigin {
        OriginDefault,     // toro/sfera di partenza: nessun dock e' "impegnato"
        OriginEquations,   // dock Equations (x/y/z/p o equazione implicita)
        OriginScript,      // dock Script (script di superficie)
        // SCRIPT METRICO (return mat3): i due dock non si contendono la scena,
        // la descrivono INSIEME -- la metrica g_ij nello script, la carta e le
        // condizioni iniziali del flusso geodetico nelle Equations (vedi
        // doc_geodesic, "Script & Equations: who decides"). Un preset del genere
        // popola legittimamente entrambi i dock, quindi non deve mai generare
        // l'avviso di conflitto: e' compatibile con qualunque dock si scriva.
        OriginBoth
    };
    SurfaceOrigin m_surfaceOrigin = OriginDefault;

    // AVVISO "un altro dock e' gia' carico": mostrato una volta per SITUAZIONE,
    // non a ogni tasto premuto. La situazione e' la coppia (dock in cui scrivo,
    // dock sorgente): una coppia diversa e' un conflitto diverso e merita il suo
    // avviso. Riarmato dal reset e da ogni nuovo load.
    // OriginDefault = nessun avviso ancora mostrato.
    SurfaceOrigin m_warnedEditedDock = OriginDefault;
    SurfaceOrigin m_warnedOrigin     = OriginDefault;

    // true mentre un load (applyCommonData, applyMotionExample) o un reset
    // (resetScene) riempie la scena. NON serve piu' a distinguere la
    // digitazione dalle scritture del programma: load e reset scrivono i campi
    // a segnali bloccati (setEqText, setRmText, setScriptText, setConstText),
    // e i gestori pensati per l'utente stanno su segnali che solo lui emette
    // (textChanged dei campi multilinea, textEdited, clic); il Run del load ha
    // la sua origine (RunOrigin::Load). Lo legge soltanto il test degli
    // scenari, che controlla che nessun campo di testo emetta textChanged
    // mentre e' alzato.
    bool m_populatingFields = false;
    // Load e reset scartano la digitazione in attesa di conferma nei campi
    // limite (userEditPending): la scena che l'utente stava modificando non c'e'
    // piu', e un editingFinished arrivato dopo (il Run del load sposta il
    // focus) non deve applicare un testo che non ha scritto.
    void discardPendingLimitEdits();

    // Run del dock Equations (tab Parametric) senza animazione (nessun 't'):
    // dopo aver applicato la modifica grafica il tasto va DISABILITATO finché le
    // equazioni non vengono modificate di nuovo. true = già applicato, niente da
    // rieseguire. Per le equazioni animate il tasto resta Run/Stop e questo flag
    // non lo tocca (vedi updateMasterButtonState). Parte da true: all'avvio la
    // superficie di default è già renderizzata, quindi non c'è nulla da applicare.
    bool m_parametricApplied = true;

    // Stessa logica per il Run del tab Ray Marching (btnImplicit): senza 't'
    // nell'EQUAZIONE implicita (il displacement è del modulo texture, non conta)
    // il tasto si disabilita dopo l'applicazione finché l'equazione non cambia.
    // Parte da true: all'avvio la sfera implicita di default è già renderizzata.
    bool m_implicitApplied = true;

    // Stessa logica one-shot per il Run della TEXTURE Ray Marching (btnTextureCode,
    // alimentato da lineTexture + lineVariations): senza 't' negli script il tasto
    // si disabilita dopo l'applicazione finché uno dei due script non cambia. Con
    // animazione resta Run/Stop. Se entrambi i campi sono vuoti il tasto è
    // disabilitato a prescindere (vedi updateMasterButtonState). Parte da true:
    // all'avvio non c'è texture da applicare.
    bool m_rmTextureApplied = true;

    // false durante la costruzione di MainWindow, true alla fine. Scrivere le
    // equazioni di default in costruzione emette textChanged, che invocherebbe
    // updateMasterButtonState() quando sotto-oggetti come m_audioController
    // (QMediaPlayer interno) non sono ancora pronti -> crash in Release. La
    // guardia in updateMasterButtonState() salta finché la UI non è completa.
    bool m_uiReady = false;

    // ==========================================================
    // LIBRARY & FILE SYSTEM
    // ==========================================================
    LibraryManager m_libraryManager;
    LibraryMenuController* m_menuController;
    PresetSerializer *m_presetSerializer;
    LibraryFileOperations *m_fileOps;
    LibraryDragDropHandler *m_dragDropHandler;

    QList<DeletionBackup> m_undoStack;
    QStringList m_cutFilePaths;
    QStringList m_cutTexturePaths;
    bool m_isCopyOperation = false;
    bool m_libraryInitialized = false;

    QFileSystemWatcher *m_fsWatcher = nullptr;
    QTimer *m_fsSyncTimer = nullptr;

    // ==========================================================
    // MEDIA & RECORDING
    // ==========================================================
    VideoRecorder *m_videoRecorder;

    bool m_isRecording = false;
    // I dialoghi del REC (VideoRecorder::toggleRecord, prima di m_isRecording):
    // la guida libera sta ferma, come gli altri moti.
    bool m_recSetup = false;
    bool m_stopRecordingRequested = false;
    bool m_isProcessingVideo = false;
    QString m_recFolder;

    // ==========================================================
    // PRIVATE HELPER METHODS
    // ==========================================================

    // --- Data & Initialization ---
    void setupDefaultFolders();
    // Sezioni del costruttore, chiamate nell'ordine (vedi MainWindow::MainWindow).
    void setupStyling();
    void setupDockLayout();
    void setupActionsAndMenus();
    // Le finestre dei comandi (ControlsWindow), voci del menu Help e, su iPad,
    // iPhone e Android, del menu del tasto in alto a sinistra.
    QAction *m_actionMouseControls = nullptr;
    QAction *m_actionControllerControls = nullptr;   // solo dove c'e' il pad (Apple, Linux con SDL3)
    void openControlsWindow(int kind);
    void setupStatusBar();
    void setupEquationsDock();
    void setupRendererDock();
    void setupMotionDocks();
    void setupScriptDock();
    void setupLibraryDock();
    void finishStartup();
    void setupDesktopFilters();
    // DOCK. Se ne vede uno alla volta: toggleDock apre il dock chiudendo gli
    // altri, o lo chiude se e' gia' aperto (noDebounce: il cambio di linguetta
    // del dock unico, dove un tocco rapido non e' un rimbalzo).
    void toggleDock(QDockWidget *dock, bool noDebounce = false);
    // I DOCK DURANTE IL REC (scelta dell'utente, 2026-12-16). La vista non si
    // ridisegna durante il REC (videorecorder.cpp, setUpdatesEnabled): un dock
    // chiuso lasciava sporca la sua striscia, e col motore Screen la vista che
    // cambia misura cambiava i fotogrammi. Il dock aperto all'avvio resta,
    // largo uguale, senza chiudersi, staccarsi o ridimensionarsi; si passa a un
    // altro (i comandi entrano nel video), che prende la sua larghezza. Senza
    // dock aperto non se ne apre nessuno.
    void lockDocksForRecording(bool on);
    // I COMANDI DURANTE IL REC (scelta dell'utente, 2026-12-16): la chiama il
    // recorder all'avvio e alla fine, a m_isRecording gia' scritto. I dock
    // (lockDocksForRecording); spenti col perche' nel tooltip NEW, RESET,
    // Projection, DRIVE, Scene e lo spazio della scena (svuotano, saltano o
    // ricostruiscono a meta' video; la cattura e' decisa all'avvio; in volo i
    // comandi non si leggono); il master comanda i moti senza Run
    // (masterStartWhileRecording); la Library non carica (refusedWhileRecording).
    void enterRecordingUi(bool on);
    QHash<QWidget*, QString> m_recSavedTooltips;   // i tooltip di prima dei tasti spenti
    // true = rifiutato con un avviso: un caricamento durante il REC.
    bool refusedWhileRecording();
    bool m_docksLockedForRec = false;
    int m_recDockWidth = 0;   // la larghezza del dock aperto, 0 = nessuno
    QHash<QDockWidget*, QPair<int, int>> m_recDockLimits;   // minimo e massimo di prima
    // Cio' che serve prima di aprire un dock: la Library chiede la cartella
    // della libreria se manca, Objects si riallinea alla scena.
    void prepareDock(QDockWidget *dock);
    // I sette dock, nell'ordine delle linguette.
    QList<QDockWidget*> dockPanels() const;
    // Larghezza di un dock su mobile: 400; sul telefono meta' della larghezza
    // utile della finestra, colonna delle linguette compresa.
    int dockPanelWidth() const;
    // Proporzioni che la vista avrebbe A DOCK CHIUSI (GLWidget::setFullViewAspect,
    // per la texture procedurale di sfondo): ricalcolate a ogni cambio di misura
    // della vista (GLWidget::viewResized).
    void updateFullViewAspect();
    // TELEFONO (iPhone): un solo pulsante Docks nella barra di stato e, a destra
    // di ogni dock, la stessa colonna di linguette verticali (Equations,
    // Renderer, View, Script, Objects, Library): a schermo e' un pannello unico
    // a linguette. Sotto restano i sette QDockWidget, uno alla volta come
    // altrove, quindi i loro legami (visibilityChanged di 3D/4D, REC, scenari)
    // non cambiano. View raccoglie 3D View e 4D View, scelti in cima alla
    // pagina. Senza barra del titolo: il nome lo dice la linguetta.
    // Desktop e tablet: invariati (m_dockTabs falso).
    bool m_dockTabs = false;
    QDockWidget *m_lastDockPage = nullptr;   // riaperto da Docks; nella sessione
    QDockWidget *m_lastViewDock = nullptr;   // dock3D o dock4D: la scelta di View
    QHash<QDockWidget*, QWidget*> m_dockPageContent;   // il contenuto di prima
    void setupDockTabs();
    void onDocksButtonClicked();
    // Il contenuto del dock senza la colonna delle linguette: e' cio' che il
    // REC disabilita, cosi' le linguette restano vive (3D e 4D lo sono).
    QWidget *dockContent(QDockWidget *dock) const;
    void connectSidePanels();
    void connectNavButton(QPushButton *btn, int action);
    // Abilita/disabilita in blocco i tasti di spostamento dei dock 3D/4D e blocca i
    // comandi mouse 3D (rotazione/zoom) del glWidget mentre un path e' attivo.
    void setNavControlsEnabled(bool enabled);

    // --- Library & File I/O ---
    void refreshRepositories();

    // RILETTURA DELLA LIBRERIA CHE NON SPEGNE I MOTI.
    //
    // Da usare al posto di refreshRepositories() nelle voci di menu che cambiano
    // cartella. Rilegge la libreria e poi RIMETTE i moti come stavano PRIMA che
    // showMenu li fermasse -- stato che il chiamante deve catturare prima, e
    // passare qui, perche' a quel punto i timer sono gia' fermi e non lo direbbero
    // piu'. Vedi la spiegazione estesa in librarymenucontroller.cpp.
    void refreshLibraryPreservingMotion(bool wasRotating, bool wasPath4D,
                                        bool wasPath3D, bool wasTimeAnimating);

    // Rimette i moti come erano, SENZA ricostruire la libreria. Per le uscite
    // anticipate delle voci di menu (dialogo annullato, cartella rifiutata):
    // li' non e' cambiato nulla, ma showMenu li ha gia' fermati e il suo
    // ripristino gira prima della singleShot che non verra' mai schedulata.
    void restoreMotionState(bool wasRotating, bool wasPath4D,
                            bool wasPath3D, bool wasTimeAnimating);

    // "E' in corso una ricostruzione degli alberi della libreria."
    //
    // Il rebuild fa riemettere customContextMenuRequested e RIENTRA in
    // showMenu, che ferma i moti, ne legge lo stato e lo ripristina in fondo.
    // Ma quella lettura avviene a timer GIA' fermi -- li ha fermati la
    // chiamata esterna -- quindi il rientro registra "fermo" e alla sua uscita
    // spegne moti che l'utente aveva acceso.
    // Con questo flag showMenu non tocca affatto i moti durante un rebuild: ne'
    // li ferma ne' li ripristina, quindi non puo' falsarli. Chi ha avviato il
    // rebuild sa qual era lo stato vero e lo rimette lui.
    // NON e' la guardia di rientranza tentata (e revertita) il 2026-08-19:
    // quella impediva l'APERTURA del menu, che qui resta intatta.
    bool libraryRebuildInProgress() const { return m_libraryRebuildDepth > 0; }
    void refreshAndSelectPreset(QTreeWidget *tree, const QString &path);
    void updateWatcherPaths();
    void copyPath(QString src, QString dst);
    QTreeWidgetItem* getCurrentLibraryItem();
    // I RAMI DELLA LIBRARY lato interfaccia, sede unica: per ciascuno il ramo
    // sul disco (LibraryFolders::branches, stesso ordine = ordine delle
    // linguette), il tipo dei suoi preset (che e' anche il ruolo delle sue
    // voci, LibraryManager::itemRole), il suo albero e la sua linguetta. Chi
    // deve fare qualcosa "per ogni ramo" (rilettura, osservatore, reset, menu)
    // gira su questa lista: un ramo nuovo si aggiunge qui e in branches().
    struct LibraryBranch {
        LibraryFolders::BranchInfo info;
        LibraryType type;
        QTreeWidget *tree;
        QWidget *tab;
    };
    const QList<LibraryBranch> &libraryBranches() const;
    // Il ramo di un albero o di un tipo di preset; nullptr se non e' uno dei rami.
    const LibraryBranch *libraryBranch(const QTreeWidget *tree) const;
    const LibraryBranch *libraryBranch(LibraryType type) const;
    // L'albero della linguetta aperta della Library, e il ramo di un albero
    // (None se non e' uno dei rami): con LibraryFolders::branchDir danno la
    // radice del ramo da cui l'utente sta lavorando.
    QTreeWidget *currentLibraryTree() const;
    LibraryFolders::Branch branchOfTree(const QTreeWidget *tree) const;
    // Il SALVATAGGIO di un ramo nella cartella dir: "Save ... Here" e "Save New
    // ..." senza sorgente, "Save ... As" a partire dal preset `source`. Unica
    // scelta per ramo della funzione di salvataggio (il menu la ripeteva tre
    // volte).
    void saveInBranch(LibraryFolders::Branch branch, const QString &dir, const QString &source = QString());
    mutable QList<LibraryBranch> m_libraryBranches;   // vedi libraryBranches()
    // Collassa e ingrigisce (grayed=true) o ripristina (false) il ramo Texture del
    // dock Library. Usato per riflettere che in surface-wireframe la texture non e'
    // applicabile. Idempotente sul colore; il collasso e' one-shot (non riespande).
    void setTextureLibraryGrayed(bool grayed);
    // Per valore come applySurfaceExample/applyMotionExample: e' chiamata da
    // entrambe e ne condivide il rischio (vedi il commento la' sopra).
    // `file` e' la scena del preset (sceneFromItem), calcolata una volta dal
    // chiamante: la testa la assegna a m_scene, concetto per concetto.
    void applyCommonData(LibraryItem data, const SceneState &file, bool asObject = false);
    // Shell/Solid del Ray Marching: UNICA implementazione condivisa fra i due
    // rami di load (equazione implicita e script implicito) e il reset alla
    // sfera di default. I due rami avevano il ripristino solo nel ramo
    // EQUAZIONE, e siccome quasi tutti i record RM sono da SCRIPT i radio non
    // si resettavano mai caricando un record; resetScene non lo faceva affatto.
    void applyImplicitShellMode(bool shell);
    // Shell/Solid senza il motore: stato + radio a segnali bloccati. Per un
    // preset parametrico, dove la modalita' globale del motore e' la resa
    // (Basic/Phong) e non va toccata.
    void setImplicitShell(bool shell);
    // Shell/Solid: lo STATO (m_scene.implicitShell); i radio ne sono la vista, la
    // modalita' globale del motore in Ray Marching (1 = Shell) il derivato.
    // Lo scrivono solo setImplicitShell e applyImplicitShellMode.
    bool implicitShellSelected() const { return m_scene.implicitShell; }
    // Testo dell'equazione implicita del sotto-tab ATTIVO (3D o Cross Section).
    // Da usare ovunque serva "l'equazione a schermo": leggere ui->lineEquation
    // fisso ignora il Cross Section.
    QString activeImplicitEquationText() const;
    // Porta motore, slider ed etichetta allo spessore di guscio indicato. Lo
    // slider ha una curva QUADRATICA (piu' risoluzione sui valori sottili),
    // quindi posizionarlo richiede la funzione inversa: sta qui, in un solo
    // posto, invece di essere ricalcolata a ogni punto di caricamento.
    // A segnali bloccati: il valore arriva da un preset, non dall'utente.
    void setShellThicknessUI(float thickness);
    // Solo lo slider dello spessore, a segnali bloccati: per mostrare quello
    // di un oggetto appena selezionato senza toccare motore e ricordo di Solid.
    void showShellThickness(float thickness);
    // Radio Fast/Precise del marcher: scrive motore e radio a segnali bloccati.
    void setMarcherUI(bool precise);
    // Luce di riempimento: motore + slider + etichetta, a segnali bloccati.
    void setFillLightUI(float v);
    // BORDO (dock Renderer): spessore, colore, modalita' e densita' nel motore,
    // slider ed etichetta a segnali bloccati. Per load e reset, che non sono
    // modifiche dell'utente.
    void setBorderUI(const GLWidget::BorderStyle &style);
    // Superficie di default del sotto-tab Cross Section (T^3, 3-toro): stessa
    // idea della sfera di default per il tab 3D, ma per l'equazione a 4
    // variabili (x,y,z,p). Riusata sia da resetScene (arrivo su Implicit) sia
    // dal cambio di sotto-tab (3D <-> Cross Section) — vedi CLAUDE.md, mai
    // duplicare logica live: unica implementazione condivisa.
    void loadCrossSectionDefaultSurface();
    // ACCENSIONE DELLA TEXTURE DI SUPERFICIE nel motore, derivata dall'intenzione
    // m_scene.surfaceTextureState. Vedi l'implementazione.
    void applySurfaceTextureToEngine();
    // ----------------------------------------------------------
    // DOCK RENDERER: BERSAGLIO E CHECKBOX TEXTURE
    // ----------------------------------------------------------
    // Il checkbox "Texture" e' UN widget per tre texture: lo sfondo (bersaglio
    // Background), la fascia selezionata (ambito Mesh) o la superficie. E' una
    // VISTA: lo stato sta altrove (lo sfondo nel motore, la fascia nella sua
    // MeshPart, la superficie in m_scene.surfaceTextureState), e chi vuole sapere se
    // una texture e' accesa lo chiede allo stato, non al checkbox -- che col
    // bersaglio su Background mostra lo sfondo. Leggendolo come "la texture di
    // superficie e' accesa", master Start e Run non riavviavano la texture
    // della superficie se lo sfondo era spento.
    //
    // La texture che il checkbox mostra col bersaglio SURFACE: quella della
    // fascia selezionata (ambito Mesh) o della superficie; spenta in wireframe,
    // dove non si disegna.
    bool surfaceTextureShown() const;
    // La texture del bersaglio corrente: lo sfondo, o surfaceTextureShown().
    bool targetTextureOn() const;
    // Il MODULO texture di superficie disegna qualcosa: la texture mostrata
    // qui sopra o quella di una fascia qualunque. Vale col dock su qualunque
    // bersaglio: e' la domanda di chi governa l'orologio della texture.
    bool surfaceTextureModuleActive() const;
    // Il codice del modulo texture di superficie nella modalita' corrente: in
    // Ray Marching colore e rilievo, in parametrico la texture globale e quelle
    // delle fasce (allSurfaceTextureCode).
    QString surfaceTextureModuleCode() const;
    // LA VISTA: etichetta, abilitazione e spunta del checkbox dal bersaglio e
    // dallo stato della sua texture. A segnali bloccati.
    void refreshTextureCheckbox();
    // Riporta il bersaglio su Surface dal programma (reset, load), a segnali
    // bloccati, e riallinea il checkbox. Il resto del dock lo riallinea chi
    // chiama, come prima.
    void showSurfaceTarget();
    // MODALITA' Parametric / Implicit (Ray Marching): STATO. La linguetta
    // principale (ui->tabModeSelector) ne e' la vista; la modalita' del motore
    // (GLWidget::getEngineMode) il derivato, scritto da resetScene e dai load.
    // Chi vuole sapere la modalita' chiede a implicitMode(), non alla linguetta.
    bool implicitMode() const { return m_scene.implicitMode; }
    // Dal programma: stato + linguetta a segnali bloccati, SENZA il reset del
    // clic (load che riscrivono la scena da se', ripristino dopo Annulla). Chi
    // vuole il reset cambia la linguetta a segnali vivi, come un clic.
    void setImplicitMode(bool on);
    // AMBITO All / Mesh: STATO. I radio ne sono la vista; nel motore ne
    // derivano setMeshAppearanceUniform e la parte attiva (-1 in All). Chi
    // vuole sapere l'ambito chiede a meshScopeAll(), non ai radio.
    bool meshScopeAll() const { return m_scene.meshScopeAll; }
    // Dal programma (gate del selettore, ambito del preset al load): stato +
    // radio a segnali bloccati. Il motore lo scrive chi chiama.
    void setMeshScopeAll(bool all);
    // SOTTO-TAB DEL RAY MARCHING (3D / Cross Section): STATO. La linguetta
    // (ui->subTabImplicit) ne e' la vista; il ramo che il motore compila
    // (GLWidget::implicitUsesCrossSection) e' l'applicato. Chi vuole sapere
    // quale sotto-tab e' attivo chiede a crossSectionTab(), non alla linguetta.
    bool crossSectionTab() const { return m_scene.crossSectionTab; }
    // Dal programma (load, ripristino dopo Annulla): stato + linguetta a
    // segnali bloccati, senza il reset che fa il clic.
    void setCrossSectionTab(bool on);
    // SOTTO-TAB DEL PARAMETRICO (Surface / Tubes): STATO, m_scene.tubesTab.
    // La linguetta (ui->subTabParametric) ne e' la vista. Sulla linguetta Tubes
    // i limiti v e w non servono (il tubo ha come variabili il parametro della
    // curva e lo spessore): le loro righe lasciano il posto alla riga
    // Thickness. tubesShown(): Tubes e' davanti (tab Parametric e sotto-tab
    // Tubes), cioe' il Run costruisce un tubo.
    bool tubesShown() const { return m_scene.tubesTab && !implicitMode(); }
    // Dal programma: stato + linguetta a segnali bloccati, poi la vista.
    void setTubesTab(bool on);
    void refreshTubeControls();
    bool m_tubeControlsShown = false;   // ultima vista applicata da refreshTubeControls
    // Campi del sotto-tab Tubes: QPlainTextEdit per la curva, QLineEdit per
    // lo spessore (lo scritto sta in m_scene.tube, bindEquationFields).
    QWidget *tubeFieldEdit(TubeField field) const;
    void setTubeText(TubeField field, const QString &text);
    // SPESSORE DEL TUBO: il numero del campo; il raggio nel motore e'
    // spessore * kTubeRadiusUnit (1 = il tubo del trifoglio di default, tarato
    // con l'utente il 2026-10-07). Minimo kTubeThicknessMin (a 0 il tubo
    // sparisce). kTubeThicknessMax e' il massimo dello SLIDER, non del campo:
    // come per le costanti, un valore scritto piu' grande allarga lo slider.
    static constexpr float kTubeRadiusUnit = 0.12f;
    static constexpr float kTubeThicknessMin = 0.01f;
    static constexpr float kTubeThicknessMax = 3.0f;
    // Spessore dal suo campo, almeno kTubeThicknessMin (vuoto o illeggibile
    // -> ok false: Run spento).
    float tubeThicknessValue(bool *ok = nullptr) const;
    // Invio sul campo dello spessore (dai filtri tastiera): vuoto -> 1, il
    // default (campo, slider e tubo riallineati); illeggibile -> popup e focus
    // di nuovo sul campo. Solo all'Invio: uscire dal campo (anche cliccando
    // NEW) non tocca nulla, il Run resta spento.
    void commitTubeThicknessOnEnter();
    // Spessore -> slider (range e valore, a segnali bloccati) e motore
    // (u_tubeRadius).
    void pushTubeThickness();
    // IL BERSAGLIO Surface / Border / Background: su cosa agiscono slider
    // colore, checkbox Texture, Library, dock Script e vista 2D. E' STATO; i tre
    // radio, lo slider dello spessore del bordo e il bersaglio della vista 2D
    // nel motore (GLWidget::setFlatViewTarget) ne sono le viste. Chi vuole
    // sapere dove si edita chiede a editingBackground() / editingBorder(), non
    // al radio. Col bersaglio Border gli slider RGB editano il colore del bordo
    // (o il Color 1/2 della sua texture), lo slider Border Thickness il suo
    // spessore, il checkbox Texture e la Library la sua texture.
    // VOLUME (scene 3D, mainwindow_volume.cpp): il gas che riempie la scena;
    // agiscono su di lui checkbox, colori, Library > Textures > Volumes e dock
    // Script, e i suoi cursori prendono il posto della forma dello sfondo.
    enum class EditTarget { Surface, Border, Background, Volume };
    EditTarget m_editTarget = EditTarget::Surface;
    bool editingBackground() const { return m_editTarget == EditTarget::Background; }
    bool editingBorder() const { return m_editTarget == EditTarget::Border; }
    bool editingVolume() const { return m_editTarget == EditTarget::Volume; }
    // Sfondo o volume: i bersagli della SCENA, non dell'oggetto. I controlli
    // della superficie (modi, mesh, FOV...) non li riguardano.
    bool editingSceneLayer() const { return editingBackground() || editingVolume(); }
    // Unico scrittore del bersaglio e delle sue viste (radio a segnali
    // bloccati, slider dello spessore, vista 2D). NON fa la transizione del
    // dock (editor, checkbox, colori, comandi spenti): quella la fa il gestore
    // del clic, o chi chiama.
    void setEditTarget(EditTarget target);
    // IL BERSAGLIO SEGUE LA TEXTURE (richiesta dell'utente, 2026-12-06;
    // mainwindow_volume.cpp): una texture di Textures > Volumes scelta nella
    // Library porta il bersaglio sul Volume (nelle scene R3, H3 e S3), un'altra
    // lo riporta da dove si era venuti (m_targetBeforeVolume, che setEditTarget
    // ricorda entrando nel Volume). Il clic vero sul radio, per la transizione
    // del dock. true se il bersaglio e' cambiato.
    bool retargetForTexture(const LibraryItem &data);
    QAbstractButton *radioForTarget(EditTarget target) const;
    EditTarget m_targetBeforeVolume = EditTarget::Surface;
    // Il bersaglio Volume (e il suo zoom) attraverso un giro degli oggetti.
    struct VolumeTarget { bool editing; bool zoom; EditTarget before; };
    VolumeTarget volumeTarget() const;
    void restoreVolumeTarget(const VolumeTarget &target);

    SceneState m_scene;

    // ==========================================================
    // OGGETTI DELLA SCENA (2.0, mainwindow_objects.cpp)
    // ==========================================================
    // Cio' che MainWindow tiene di UN oggetto: la sua parte dei dock
    // (ObjectState) e lo stato di lavoro che segue l'oggetto selezionato
    // (applicato, slot delle fasce e del bordo, stop manuali degli orologi,
    // memoria degli Steps...). Una per oggetto del GLWidget, nello stesso
    // ordine. Quella del selezionato e' APERTA nei membri di MainWindow
    // (m_scene e gli altri): la sua copia qui non vale finche' resta
    // selezionato, e si riscrive quando si cambia oggetto.
    struct ObjectSession {
        QString name;   // il nome nell'elenco degli oggetti (dal preset)
        // La scala con cui e' entrato (sceneFitScale): la danno anche le sue copie.
        float openingScale = 1.0f;
        // E' entrato con la P (itemHasP del suo preset): in una scena 3D o H3
        // solo da un file di scena, che non passa da Add to Scene. Lui la
        // tiene; agli altri un Run non la da' (refuseSceneObjectP).
        bool enteredWithP = false;
        // Una Cross Section scritta per il taglio della sfera (itemIsSphericalSection):
        // non segue la scena in R3 (switchSceneSpace).
        bool sphericalSection = false;
        // Una superficie di S3 (itemIsSphericalNative): il suo punto e' gia' di S3.
        bool sphericalNative = false;
        // La voce della Library (percorso) da evidenziare quando l'oggetto e'
        // selezionato: la scena dell'ambiente, la Shape/il record dell'oggetto.
        QString libraryPath;
        // Solo nella sessione 0: il file della scena caricata, che resta
        // evidenziato nella linguetta Scenes qualunque oggetto sia selezionato.
        QString scenePath;
        ObjectState state;
        std::optional<EquationTexts> eqApplied;
        std::array<QString, 6> spaceLimitsApplied;
        QString meshVisibleExpr;
        // Il campo Meshes dell'oggetto (countMeshParts): sezioni dello script,
        // copie applicate e se la sorgente usa `mesh`. Erano solo di MainWindow:
        // lasciato un oggetto a 60 mesh, sul successivo il 60 scritto valeva
        // come "gia' applicato" e applyMeshCount non faceva nulla.
        int lastSectionCount = 0;
        int lastAppliedMeshCount = 1;
        bool lastSourceUsesMesh = false;
        // LA BOZZA DEI SUOI PATH: il testo dei campi (3D e 4D, X Y Z P) scritto
        // e non applicato. Resta suo quando si seleziona un altro oggetto, come
        // il testo delle equazioni (state); vuota = i campi mostrano il path
        // applicato. Prima ogni cambio di selezione, e ogni refreshObjectsUi,
        // rimetteva nei campi il path applicato (noteObjectPathDraft).
        std::optional<std::array<std::array<QString, 4>, 2>> pathDraft;
        int lastParametricSteps = 100;
        int lastImplicitSteps = 400;
        double lastImplicitS = 0.4;
        float shellThicknessBeforeSolid = -1.0f;
        bool textureModified = false;
        bool implicitAlphaDisabled = false;
        bool implicitWarnShown = false;
        QString metricScriptBody;
        QString currentTexturePresetPath;
        QString textureHintText;
        float textureHintSeconds = 6.0f;
        // IL SUONO DELL'OGGETTO (2.0): il testo e l'ancora della Library, e se
        // l'utente l'ha fermato. Vale per l'oggetto NON selezionato; quello
        // selezionato li ha aperti in m_scene.soundScriptText/soundLibName e
        // m_userStoppedSound, come ogni altra parte della sessione.
        QString soundScriptText, soundLibName;
        bool userStoppedSound = false;
        bool userStoppedGeomClock = false;
        bool userStoppedTexClock = false;
        bool userStoppedMeshTexClock = false;
        bool userStoppedBorderTexClock = false;
        bool userStoppedVolumeClock = false;   // il suo volume (dell'ambiente il gas della scena)
        QString meshTextureScriptText, meshTextureScriptBase;
        int meshTextureScriptPart = -1;
        QString borderTextureScriptText, borderTextureScriptBase;
        int surfaceOrigin = 0;   // m_surfaceOrigin: equazioni, script o entrambi
        // I Run "one-shot" dei suoi dock (m_parametricApplied & co.): true =
        // niente da applicare, come all'avvio. Senza, il load di un oggetto
        // parametrico (che riarma i Run Ray Marching) lasciava acceso il Run
        // di un ambiente implicito gia' applicato.
        bool parametricApplied = true, implicitApplied = true, rmTextureApplied = true;
        // LAVORO NON SALVATO dell'oggetto: le sue impronte pulite (vedi
        // markSceneClean) e, alla chiusura della sessione, se era modificato.
        SceneFingerprint cleanScene, appliedSurface, cleanTexture, pickedTexture, cleanSound, pickedSound;
        bool viewTouched = false;
        QSet<QString> textureViewTouched;   // vedi m_textureViewTouched
        bool dirtyAtClose = false;
        // Il messaggio della sua Shape (hintText), mostrato alla selezione.
        QString hintText;
        float hintSeconds = 6.0f;
        // FLUSSO GEODETICO dell'oggetto quando non e' selezionato: il suo
        // tempo (m_geoTime) e se avanza (m_geoAnimTimer acceso). Lo fa avanzare
        // advanceGeodesicObjectsBy; alla selezione torna a m_geoTime e al timer.
        double geoTime = 0.0;
        bool geoAnimating = false;
        // ORIENTAMENTO E SCALA D'APERTURA dell'oggetto (aggiunto, duplicato,
        // scena aperta): a questi lo riporta il RESET (captureObjectStartPose).
        // La scala e' quella del file o di Add to Scene; openingScale invece
        // e' solo quella calcolata per Add to Scene (e per le sue copie).
        GLWidget::Orientation startOrientation;
        float startScale = 1.0f;
        // I SUOI MODULI PER IL MASTER, quando lo si e' lasciato (masterActivity
        // dell'oggetto in quel momento): finche' non e' selezionato non
        // cambiano, tranne il flusso geodetico (fromGeo: il suo moto e'
        // geoAnimating) e le rotazioni (lette dal motore). Vedi sceneMasterState.
        struct Activity {
            bool eqAvailable = false, eqRunning = false;
            bool texAvailable = false, texRunning = false, texAnyRunning = false;
            bool borderAvailable = false, borderRunning = false;
            bool rotationAvailable = false;
            bool fromGeo = false;
            bool volAvailable = false;   // il suo volume, acceso, disegnato e animato
        } activity;
    };
    std::vector<ObjectSession> m_objectSessions = std::vector<ObjectSession>(1);
    // L'oggetto selezionato: chiude la sua sessione nella copia, apre quella
    // dell'oggetto index e ridisegna i dock (showSelectedObject). Il motore non
    // si tocca: ogni oggetto ha gia' il suo stato nel GLWidget.
    void selectSceneObject(int index);
    // Un oggetto nuovo in coda (vuoto: lo riempie chi chiama, vedi il load come
    // oggetto) e la sua sessione; non lo seleziona. Ritorna l'indice.
    int addSceneObject(const QString &name);
    // Toglie un oggetto, mai l'ambiente (indice 0): se era il selezionato si
    // torna all'ambiente.
    void removeSceneObject(int index);
    void saveObjectSession(ObjectSession &s) const;
    void openObjectSession(const ObjectSession &s);
    // I dock mostrano l'oggetto selezionato: testi e scelte dallo stato,
    // colori, luce, trasparenza, resa, bordo e rotazioni dal motore. Solo
    // vista: nessuna scrittura nel motore che ne cambi lo stato.
    void showSelectedObject();
    // Evidenzia nella Library la voce del percorso dato (superfici, record,
    // scene), a segnali bloccati. Le texture le segue syncTextureTreeSelection.
    void focusLibraryPath(const QString &path);
    // UNA SHAPE COME OGGETTO della scena (Add to scene): oggetto nuovo,
    // selezionato, col preset caricato senza toccare la scena. Ritorna
    // l'indice; l'oggetto resta selezionato.
    int addPresetAsObject(const LibraryItem &d, const QString &name);
    // Torna al solo ambiente (modalita' Superficie): lo chiamano i load normali
    // e i reset, che riscrivono la scena intera.
    void resetToSingleObject();
    bool m_loadingAsObject = false;   // dentro addPresetAsObject
    bool m_loadingSceneFile = false;  // dentro loadSceneFile: il record e' l'ambiente
    bool m_sceneCameraStopped = false;   // e il moto della sua camera era fermo (stoppedModulesJson)
    // I path della camera tenuti fermi da un menu della Library: per chi salva
    // da li' sono in corsa.
    bool m_heldPath4D = false, m_heldPath3D = false;
    // Una scena dalla linguetta Scenes: ambiente e oggetti (vedi il formato in
    // PresetSerializer::buildSceneJson). False se il file non e' una scena.
    bool loadSceneFile(const QString &path);
    // Il percorso di un preset della Library scritto nel file di una scena:
    // "<cartella del ramo>/<percorso nel ramo>" (es. "surfaces/Implicit/T3.json"),
    // indipendente da dove l'utente tiene la libreria. Vuoto se il file non sta
    // in un ramo. librarySourceToPath fa il giro inverso: vuoto se il file non
    // c'e' piu'.
    static QString librarySourceKey(const QString &path);
    static QString librarySourceToPath(const QString &key);
    // Add to Scene (menu delle Shapes): la Shape come oggetto, nell'origine.
    void addShapeToScene(const QString &shapePath);
    // Una Shape scritta per il taglio della sfera non si apre da sola: scena S3
    // nuova, con lei dentro.
    void openInSphericalScene(const QString &shapePath);
    // La scala a cui la Shape, dalla camera della scena, si vede grande come
    // nel suo preset. 1 con la camera su un path.
    float sceneFitScale(const LibraryItem &shape) const;
    // Una Shape come oggetto nuovo, coi valori del load dal ramo Shapes:
    // nell'origine, alla scala data, niente path ne' finestra. La
    // usano Add to Scene e Duplicate. Ritorna l'indice dell'oggetto.
    int addShapeObject(const LibraryItem &shape, const QString &name, float scale);

    // DOCK OBJECTS (2.0): l'elenco degli oggetti della scena, la posizione del
    // selezionato, Duplicate e Remove. Creato in codice (setupObjectsDock) e
    // aperto dal tasto "Objects" come gli altri dock: su mobile uno alla volta.
    QDockWidget *m_dockObjects = nullptr;
    QListWidget *m_objectList = nullptr;
    QDoubleSpinBox *m_objectPos[3] = { nullptr, nullptr, nullptr };
    // La scala del selezionato (SurfaceObject::scale): le sue equazioni per
    // questo numero. La cambiavano solo rotella e pinch, e non si leggeva da
    // nessuna parte (richiesta dell'utente, 2026-11-25).
    QDoubleSpinBox *m_objectScale = nullptr;
    // Il campo Scale mostra la scala del selezionato (a segnali fermi).
    void showObjectScale();
    // Timeline: finestra di comparsa del selezionato e T nella barra di stato.
    QDoubleSpinBox *m_objectWindowIn = nullptr;
    QDoubleSpinBox *m_objectWindowOut = nullptr;
    // Fisso: l'oggetto selezionato come parte dell'ambiente (SurfaceObject::fixed).
    QCheckBox *m_objectFixed = nullptr;
    // Il riferimento del path 3D della camera (GLWidget::cameraPathFrame):
    // Environment o un oggetto, fisso o mobile.
    QComboBox *m_pathFrameCombo = nullptr;
    // Il riferimento dell'oggetto selezionato (SurfaceObject::frame).
    QComboBox *m_objectFrameCombo = nullptr;
    // Il path del selezionato: X(t), Y(t), Z(t) sommati alla posizione, P(t)
    // lungo la quarta coordinata (solo nelle scene 4D). Si scrive nei campi dei
    // dock 3D e 4D, che seguono la selezione, slider Speed compreso: con
    // l'ambiente sono i path della camera (m_scene.path), con un oggetto i suoi
    // due, 3D e 4D, alternativi come quelli della camera (R, alfa, beta e gamma
    // spenti, l'oggetto non li ha). Qui il testo nei campi, forse non applicato,
    // per tipo (SurfaceEngine::ObjectPathKind) e formula (X, Y, Z, P).
    QString m_objectPathText[2][4];
    bool pathFieldsShowObject() const;
    // Dove sta il testo del campo, nullptr per quelli che l'oggetto non ha.
    QString *objectPathSlot(const QLineEdit *edit);
    // m_objectPathText = i path applicati del selezionato.
    void loadObjectPathText();
    // Campi e slider Speed mostrano cio' che e' selezionato (a segnali bloccati).
    void showPathFields();
    void setSelectedObjectPathSpeed(int kind, int speed);
    // Il cursore della timeline (decimi di secondo) e il T che mostra, nella
    // barra di stato dentro m_sceneTimeBox (setupStatusBar), sempre visibile.
    QWidget *m_sceneTimeBox = nullptr;
    QSlider *m_sceneTimeSlider = nullptr;
    QLabel *m_sceneTimeValue = nullptr;
    // IL RAGGIO DI CURVATURA della scena H3 (GLWidget::setHyperbolicCurvatureRadius):
    // la riga del dock Objects, visibile solo in H3. Cursore logaritmico da 0.5 a
    // 50 unita' della scena (il default, 2, a 60 su 200).
    QWidget *m_h3CurvatureRow = nullptr;
    QSlider *m_h3CurvatureSlider = nullptr;
    QLabel *m_h3CurvatureValue = nullptr;
    // LA NEBBIA della scena S3 (GLWidget::setSphericalFogDensity): la riga
    // del dock Objects sotto il raggio, visibile solo in S3. Lineare, 0..100
    // -> 0..kS3MaxFogDensity per raggio di curvatura (s3FogDensityFromSlider);
    // il default 0.3 a 15. Si salva nel blocco "s3" della scena.
    QWidget *m_s3FogRow = nullptr;
    QSlider *m_s3FogSlider = nullptr;
    QLabel *m_s3FogValue = nullptr;
    static double s3FogDensityFromSlider(int v);
    static int s3FogSliderFromDensity(double density);
    // La riga: visibile in S3, accesa solo da dentro (Perspective), col
    // valore della scena e il tooltip della vista.
    void refreshFogControls();
    // La texture dello sfondo nel dock Render quando la scena passa fra
    // "si dipinge" e "non si dipinge" (in S3 no,
    // GLWidget::backgroundTextureDrawable); m_bgTextureDrawableShown e' la
    // condizione che il dock mostra.
    void refreshBackgroundTextureControls();
    bool m_bgTextureDrawableShown = true;
    // IL PANNELLO DEL RETICOLO DELLA SCENA, visibile in H3 ({4,3,5}), in S3,
    // nelle scene 3D ({4,3,4}) e nelle 4D (l'ipercubo diviso in celle: densita'
    // una tacca per parte -> setHyperLatticeParts, lato -> setHyperLatticeSide): la casella (GLWidget::setSceneLattice), in S3
    // le celle, poi una riga ciascuno per densita' (0..100 ->
    // setSceneLatticeDensity; accanto la distanza raggiunta, in raggi in H3, in
    // unita' della scena in R3; in S3 una tacca per livello ->
    // setSphericalLatticeSubdivisions, accanto le parti),
    // spessore dei tubi (latticeThicknessFromSlider -> setSceneLatticeThickness;
    // accanto quello disegnato, in unita' della scena), in R3 il lato
    // (latticeSideFromSlider -> setFlatLatticeSide) e colore. Le righe accese
    // col reticolo.
    QGroupBox *m_latticePanel = nullptr;
    QCheckBox *m_latticeCheck = nullptr;
    QWidget *m_latticeDensityRow = nullptr;
    QSlider *m_latticeDensity = nullptr;
    QLabel *m_latticeDensityValue = nullptr;
    QWidget *m_latticeThicknessRow = nullptr;
    QSlider *m_latticeThickness = nullptr;
    QLabel *m_latticeThicknessValue = nullptr;
    // Tubi in prospettiva o linee uniformi (GLWidget::setSceneLatticeUniform).
    QWidget *m_latticeLinesRow = nullptr;
    QComboBox *m_latticeLines = nullptr;
    QWidget *m_latticeSideRow = nullptr;
    QSlider *m_latticeSide = nullptr;
    QLabel *m_latticeSideValue = nullptr;
    // Solo in S3: quale dei quattro reticoli regolari (GLWidget::
    // setSphericalLatticeTiling), nell'ordine delle celle: 8 cubi, 24
    // ottaedri, 120 dodecaedri, 600 tetraedri (s3TilingFromCells).
    QWidget *m_latticeCellsRow = nullptr;
    QComboBox *m_latticeCells = nullptr;
    static S3::Tiling s3TilingFromCells(int cells);
    static QString s3TilingSymbol(S3::Tiling tiling);
    // Il colore base del reticolo (GLWidget::setSceneLatticeColor): un
    // pulsante che mostra il colore, e apre la palette al clic.
    QWidget *m_latticeColorRow = nullptr;
    QPushButton *m_latticeColor = nullptr;
    // Il pannello del reticolo: testi e tooltip dello spazio, stato e valori.
    // Lo spazio lo cambia setSceneSpace, che lo richiama; anche
    // updateProjectionButtonText: in H3 la distanza raggiunta dipende dalla
    // proiezione (il pezzo della vista da fuori e' piu' grande).
    void refreshLatticeControls();
    // Lo stato dello spazio curvo acceso, suo e non della scena: il raggio; in
    // S3 la nebbia, le celle del reticolo e le loro parti. Nei blocchi "h3" e
    // "s3" del file, e messo da parte dal cambio di spazio (m_h3SceneMemory,
    // m_s3SceneMemory). Rimesso: una chiave che manca lascia il default.
    void writeCurvedSpaceState(QJsonObject &json) const;
    void applyCurvedSpaceState(const QJsonObject &json);
    // Il reticolo della scena (acceso, densita', colore, spessore), con le
    // stesse chiavi nei blocchi "h3", "s3" e "r3"; lo spessore che manca e'
    // quello delle scene di prima della chiave nello spazio del blocco.
    void writeSceneLattice(QJsonObject &json) const;
    void applySceneLatticeJson(const QJsonObject &json, double defaultThickness);
    // Il blocco "h3" o "s3" della scena a schermo (PresetSerializer::buildSceneJson):
    // lo stato dello spazio, il reticolo e la camera; e il suo inverso, per
    // una scena riaperta da file (loadSceneFile), a spazio gia' acceso.
    QJsonObject curvedSceneJson() const;
    void applyCurvedSceneJson(const QJsonObject &json);
    // Il blocco "r3" di una scena 3D col reticolo, e il suo inverso.
    QJsonObject flatSceneJson() const;
    void applyFlatSceneJson(const QJsonObject &flat);
    // Il blocco "r4" di una scena 4D col reticolo, e il suo inverso.
    QJsonObject hyperSceneJson() const;
    void applyHyperSceneJson(const QJsonObject &json);
    // LO STATO DI UNO SPAZIO CURVO MESSO DA PARTE uscendo col cambio di
    // spazio (switchSceneSpace, writeCurvedSpaceState; il reticolo no, e'
    // della scena e passa con lei). Rientrando torna; vuoto = il default. Dura
    // quanto la scena: lo svuota setSceneSpace(None).
    QJsonObject m_h3SceneMemory;
    QJsonObject m_s3SceneMemory;
    static double h3CurvatureRadiusFromSlider(int v);
    static int h3CurvatureSliderFromRadius(double radius);
    // Lo spessore dei tubi costanti: livelli interi, 1 -> 0.005 (il default,
    // il piu' sottile), 100 -> 0.5 unita' della scena, a passi di 0.005.
    static double latticeThicknessFromSlider(int v);
    static int latticeSliderFromThickness(double thickness);
    // Il lato del {4,3,4}: logaritmico, 0 -> 0.25, 100 -> 2.5, 200 -> 25 unita' della scena.
    static double latticeSideFromSlider(int v);
    static int latticeSliderFromSide(double side);
    // In H3 nessun oggetto supera il limite di zoom (vedi objectScaleChangedByUser).
    void clampHyperbolicObjectScales();
    bool m_applyingObjectPath = false;
    // Come i path dell'ambiente, ma il path FERMO aspetta il suo Departure:
    // l'Invio su un campo applica la modifica solo a path in corsa. Svuotati
    // tutti i campi, l'Invio toglie il path, in corsa o fermo. Departure
    // applica i campi e lo avvia, a meta' corsa lo ferma.
    void applyObjectPathFromDock(int kind);
    void onObjectPathGoClicked(int kind);
    // I campi scritti nel dock al selezionato: false = formula rifiutata
    // (popup), resta il path di prima.
    bool commitObjectPathFields(int kind);
    // Il master START parte da cio' che c'e' nei campi del selezionato, come
    // per i path della camera: i due path (3D e 4D) scritti e non confermati
    // si applicano, svuotati si tolgono. false = una formula rifiutata (popup):
    // lo START non parte, e il testo resta da correggere.
    bool commitSelectedObjectPathDrafts();
    // I tasti Departure dicono il moto di cio' che e' selezionato; con un oggetto
    // anche la loro accensione, R e il dock 4D (scena 4D, o un path da togliere).
    void refreshPathControls();
    // Spazio della scena e cursore T aggiornati ogni 200 ms (il timer parte
    // in setupStatusBar, col cursore).
    QTimer *m_sceneTimeTimer = nullptr;
    void refreshSceneTime();
    // Il nastro scorrevole della barra di stato (StatusBarScroller::install).
    QScrollArea *m_statusArea = nullptr;
    QPushButton *m_btnObjectAdd = nullptr;
    QPushButton *m_btnObjectDuplicate = nullptr;
    QPushButton *m_btnObjectRemove = nullptr;
    // IL SELETTORE COMPATTO nella barra di stato ("2/3 Sphere"): visibile a
    // scena avviata, il clic apre l'elenco. Serve a cambiare oggetto mentre e'
    // aperto un altro dock (su iPhone uno solo alla volta).
    QPushButton *m_btnObjectSelector = nullptr;
    // LA SCENA AVVIATA: la scelta 3D/4D del tasto Scene, o quella del file di
    // scena ("space"; i file di prima la deducono dall'ambiente). None =
    // modalita' Superficie, come se il tasto non ci fosse. La azzera
    // resetToSingleObject, cioe' tutto cio' che riscrive la scena da capo (NEW,
    // un load); il clic su una Shape o su un record a scena avviata e' rifiutato
    // (refuseLoadInScene).
    // SpaceH3: lo spazio iperbolico, visto da dentro. L'ambiente e' lo
    // spazio stesso; la camera e' di GLWidget (setHyperbolicSpace). Per il
    // resto vale come una scena 3D.
    // SpaceS3: lo spazio sferico, allo stesso modo (setSphericalSpace,
    // richiesta dell'utente, 2026-11-30). H3 e S3 sono le scene CURVE
    // (sceneSpaceCurved): le loro regole sono le stesse, salvo dove e' scritto.
    enum class SceneSpace { None, Space3D, Space4D, SpaceH3, SpaceS3 };
    SceneSpace m_sceneSpace = SceneSpace::None;
    bool sceneSpaceCurved() const { return m_sceneSpace == SceneSpace::SpaceH3 || m_sceneSpace == SceneSpace::SpaceS3; }
    // LE SCENE R3 E H3 NON HANNO LA STEREOGRAPHIC (decisione dell'utente,
    // 2026-12-06): era identica a Perspective (in R3 proietta la quarta
    // coordinata, che i loro oggetti non hanno; in H3 le due viste da dentro
    // usano la stessa carta). Il terzo posto e' diventato un'altra vista
    // (decisione del 2026-12-09): nelle scene R3 il PANORAMA 360
    // (GLWidget::panoramaContext), nelle scene H3 il SEMISPAZIO di Poincare'
    // (GLWidget::hyperbolicHalfSpaceView), tutti e due col tasto dal
    // 2026-12-10 (updateProjectionButtonText).
    // Il nome dello spazio nelle frasi degli avvisi: "hyperbolic", "spherical".
    QString curvedSceneAdjective() const;
    QPushButton *m_btnScene = nullptr;
    // Lo spazio della scena avviata nella barra (3D, 4D, H³), al posto del
    // tasto Scene: il clic apre il menu del cambio di spazio.
    QPushButton *m_btnSceneSpace = nullptr;
    // Con piu' oggetti la scena c'e' anche senza scelta: gli scenari li
    // aggiungono direttamente, e l'ambiente decide come prima.
    bool sceneStarted() const;
    void setSceneSpace(SceneSpace space);
    // Il menu 3D/4D del tasto Scene: nessuna scelta = annullato.
    void showSceneSpaceMenu();
    // La scena parte vuota (dopo NEW), con l'ambiente parametrico vuoto; con
    // una superficie a schermo un avviso e tutto resta com'e'.
    void startScene(SceneSpace space);
    // IL CAMBIO DI SPAZIO DI UNA SCENA AVVIATA, fra 3D, H³ e S³, con gli
    // oggetti dentro: il menu del tasto dello spazio e il cambio. Il 4D resta
    // com'e'. Un oggetto che in H3 o in S3 non puo' stare (Cross Section,
    // Shape di una geometria che non e' R3, P; in S3 il ray marching) o un
    // ambiente con una superficie: un avviso, e la scena resta.
    void showSceneSpaceSwitchMenu();
    void switchSceneSpace(SceneSpace space);
    // Lo spazio che la barra mostra: la scelta, o per una scena senza scelta
    // (piu' oggetti aggiunti direttamente) 4D o 3D secondo l'ambiente.
    SceneSpace shownSceneSpace() const;
    // Perche' la scena a schermo non puo' diventare H3 (vuoto = puo'): il
    // primo oggetto che lo impedisce, col suo nome. sceneRefusesCurved lo
    // stesso per H3 o S3 (in S3 in piu' niente ray marching).
    QString sceneRefusesH3() const { return sceneRefusesCurved(SceneSpace::SpaceH3); }
    QString sceneRefusesCurved(SceneSpace space) const;
    // LE REGOLE DI ADD TO SCENE, dal file della Shape (o del record da cui
    // viene un oggetto). In 3D e in H3 solo superfici di R3 (decisione
    // dell'utente, 2026-11-30): niente P e niente geometrie che non sono R3.
    // La P che la Shape mostra: il campo P (dei tubi, o la mappa di
    // visualizzazione di uno script metrico, come al load), o quella che da'
    // il suo script parametrico (SurfaceEngine::scriptHasFourthCoordinate).
    static bool itemHasP(const LibraryItem &d);
    // La geometria in cui la Shape e' definita, se non e' R3 (vuota = R3): la
    // chiave "space" del file ("H3"), altrimenti la cartella della Library che
    // la nomina (Equations/NIL, Geodesic Flows/SOL, ...; path = il file).
    // Kerr e Kruskal (Black Holes) stanno in R3, come le cartelle R3,
    // Non-orientables, Multi Meshes, Tubes e Solid Curves.
    static QString itemGeometry(const LibraryItem &d, const QString &path);
    // Una Cross Section scritta per il taglio della sfera di S3 (geometria S3):
    // entra solo nelle scene S3.
    static bool itemIsSphericalSection(const LibraryItem &d, const QString &path);
    // UNA SUPERFICIE DI S3 (richiesta dell'utente, 2026-12-15; tolta il 16 e
    // ripresa il 2026-12-20 per le gabbie di tubi, che si guardano da dentro): una
    // parametrica della geometria S3 col vec4 sulla 3-sfera (la P), non un
    // flusso geodetico. Nelle scene S3 il suo punto e' gia' di S3
    // (GLWidget::sphericalNativeObject). Chi lo e' lo dice la sessione
    // dell'oggetto, dalla chiave "space" che Add to Scene scrive nel suo record.
    static bool itemIsSphericalNative(const LibraryItem &d, const QString &path);
    void refreshSphericalNativeObjects();
    // UN RUN NON DA' LA P a un oggetto di una scena 3D o H3 (decisione
    // dell'utente, 2026-11-30): entrato senza (Add to Scene), il campo P o lo
    // script modificati non gliela danno dopo. givesP = lo scritto che il Run
    // applicherebbe ha la P; fromScript = la da' lo script (l'avviso lo dice).
    // true = rifiutato, con un avviso: resta l'applicato. Un oggetto entrato
    // con la P (ObjectSession::enteredWithP) la tiene.
    bool refuseSceneObjectP(bool givesP, bool fromScript);
    // Entrando in H3 i moti 4D dell'ambiente si fermano: path 4D, velocita' 4D
    // del GO (in H3 il 4D non c'e', selectedRotates4D).
    void stopEnvironment4DMotions();
    // Il tasto Scene o 3D/4D e selettore, secondo sceneStarted.
    void refreshSceneSlot();
    // Il clic su una Shape o su un record a scena avviata: avvisa e ritorna
    // true, e la scena non cambia (la Shape entra con Add to Scene).
    bool refuseLoadInScene(QTreeWidgetItem *item);
    // Il selezionato e' l'ambiente di una scena avviata, che non ha superficie.
    bool sceneEnvironmentSelected() const;
    // I dock sull'ambiente di una scena: equazioni spente, texture solo sullo
    // sfondo. Da setSceneSpace e a ogni selezione (refreshObjectsUi).
    void applySceneEnvironmentGating();
    // Il selezionato e' un oggetto FISSO (SurfaceObject::fixed) di una scena.
    bool selectedObjectFixed() const;
    // La casella Fixed del dock Objects, sul selezionato.
    void setSelectedObjectFixed(bool on);
    // Il gate della scena vuota (applyEmptySceneGating) e' chiuso per un
    // oggetto fisso selezionato: quando la selezione entra o esce da un fisso,
    // applySceneEnvironmentGating rifa' le regole con updateRenderState.
    bool m_fixedSelectionGated = false;
    bool m_refreshingObjects = false;   // refreshObjectsUi scrive i widget
    void setupObjectsDock();
    // Allinea elenco, posizione, tasti e selettore agli oggetti della scena.
    void refreshObjectsUi();
    // Il tooltip di Camera path around com'e' ORA (scritto alla sua comparsa:
    // dipende dai campi del path 3D dell'ambiente, che cambiano per molte vie).
    QString pathFrameToolTip() const;
    // Selezione dall'interfaccia (elenco, selettore): l'oggetto e il suo
    // messaggio; l'ambiente mostra il messaggio composto della scena.
    void selectSceneObjectFromUi(int index);
    void showObjectSelectorMenu();
    // Una copia dell'oggetto: la sua Shape com'e' ora, aperta come dal ramo
    // Shapes (addShapeObject), nell'orientamento d'apertura della sorgente.
    void duplicateSceneObject(int index);
    // ADD DEL DOCK OBJECTS (richiesta dell'utente, 2026-11-30): un oggetto
    // VUOTO del tipo scelto, da scrivere con le equazioni o con uno script.
    // Prima un oggetto entrava solo da una Shape (Add to Scene, Duplicate).
    // Il tipo non cambia dopo: le linguette dei modi escono dalla scena.
    enum class EmptyObjectKind { Surface, Tube, RayMarching, CrossSection };
    // Il menu del tasto: i quattro tipi, spenti quelli che la scena non
    // accetta (emptyObjectRefusal, nel tooltip).
    void showAddObjectMenu();
    // Perche' la scena a schermo non accetta un oggetto di quel tipo (vuoto =
    // lo accetta): in 4D niente ray marching, in H3 niente Cross Section.
    QString emptyObjectRefusal(EmptyObjectKind kind) const;
    // L'oggetto nell'origine, selezionato, coi campi vuoti e niente a schermo
    // come dopo NEW nel suo modo: un record senza superficie (recordHasNoSurface)
    // coi valori di partenza di NEW (defaultScene), caricato come un oggetto.
    // Ritorna il suo indice, -1 se il tipo e' rifiutato.
    int addEmptyObject(EmptyObjectKind kind);
    // IL MOTO DI UN OGGETTO (2.0, tappa 4): le sei velocita' e il GO
    // dell'oggetto selezionato. La Shape non li porta (sono del record), quindi
    // la scena li scrive accanto alla posizione ("motion").
    QJsonObject objectMotionJson() const;
    // La scena e' 4D per la scelta del tasto Scene o del file; senza scelta
    // (modalita' Superficie), se la superficie parametrica ha la P 4D.
    bool sceneIs4D() const;
    bool environmentHasP() const;
    // Le rotazioni 4D del selezionato hanno effetto: in ray marching nel solo
    // Cross Section; in parametrico sempre, tranne un oggetto di una scena 3D,
    // che e' rigido (GLWidget::rigidObject). Sull'ambiente di una scena,
    // environment4DUsable.
    bool selectedRotates4D() const;
    // P+/P- spostano la quota delle Cross Section di una scena S3, tagliate
    // dalla sfera: selezionata una Cross Section, o l'ambiente con una in scena.
    bool sphericalSectionQuota() const;
    // Il contenuto del dock 4D: spento nelle scene curve, tranne in S3 con la
    // quota delle Cross Section (restano P+/P- e lo slider del passo).
    void refreshDock4DGate();
    // I MOTI 4D DELL'AMBIENTE (path 4D, rotazioni 4D, quota P del taglio): in
    // una scena 4D sempre, in una 3D se c'e' un oggetto Cross Section, che ne
    // riceve rotazione e taglio, in H3 mai. Fuori dalle scene se la superficie
    // ha un 4D suo (parametrica o Cross Section).
    bool environment4DUsable() const;
    // Campi del path 4D, Departure e View secondo environment4DUsable: da
    // updateRenderState e alla selezione di un oggetto.
    void updatePath4DControls();
    // Velocita' omega/phi/psi e scatti 4D accesi solo dove agiscono
    // (selectedRotates4D); gli scatti anche spenti coi path in corsa
    // (setNavControlsEnabled). Alla selezione di un oggetto e da updateRenderState.
    void updateRotation4DControls();
    // Lo stato dell'AMBIENTE (oggetto 0): m_scene se e' selezionato, altrimenti
    // la sua sessione. Serve a cio' che e' suo anche con un altro oggetto
    // selezionato: i path, il tipo di scena.
    const ObjectState &environmentState() const;
    // Nomi nell'elenco degli oggetti: l'ambiente prende quello del preset
    // caricato, e due oggetti con lo stesso nome si distinguono con un numero.
    void setEnvironmentName(const QString &name);
    // Scena nuova (load normale, reset, NEW): l'orologio della timeline da 0 e
    // in corsa, anche se un master STOP l'aveva fermato.
    void restartSceneTimeline();
    // UN PASSO DELLA SCENA di dt secondi: path della camera (e con lui T),
    // rotazioni, flussi geodetici e orologi, coi predicati del tick dal vivo:
    // il loop di registrazione, col dt del fotogramma virtuale.
    // selectedGeoFlow: il flusso del selezionato avanza (il recorder ne ferma
    // il timer all'avvio).
    void advanceSceneBy(double dt, bool selectedGeoFlow);
    // LO SCORRIMENTO: il path dell'ambiente (e T) al tempo target, in corsa o
    // fermo. Solo l'ambiente: gli oggetti non si toccano.
    void seekSceneTime(float target);
    void seekPathTo(CameraPaths::Path path, float target);
    // Il T piu' lontano raggiunto: con le finestre fa la scala del cursore.
    float m_sceneTimeReached = 0.0f;
    // Il cursore ha riportato T indietro mentre la camera l'avevano le rotazioni: il
    // tempo del path e' rimasto dov'era. Il prossimo seek o la prossima partenza lo
    // ricalcolano da 0, cosi' a ogni T corrisponde la stessa posa.
    bool m_pathOutOfStep = false;
    float sceneTimeSpan() const;
    void refreshSceneTimeSlider();
    // T PUO' CORRERE: l'ambiente ha un moto della camera, un path scritto o
    // delle velocita' di rotazione. Accende le finestre In/Out.
    bool sceneTimeCanRun() const;
    QString uniqueObjectName(const QString &base) const;
    void applyObjectMotion(const QJsonObject &motion);
    // Il messaggio della scena: quello dell'ambiente e, sotto, quello di ogni
    // oggetto col suo nome.
    QString composedObjectsHint() const;
    void showComposedObjectsHint();
    // LA SCENA DAL FILE: cio' che il load deve lasciare in m_scene (punto 5,
    // tappa 5.3b). Non tocca la scena; legge solo il preset e, per texture e
    // suono, il disco (immagini mancanti, brani da ritrovare nella libreria).
    // Il test di andata e ritorno la confronta, preset per preset, con la
    // scena che il load produce davvero (PresetRoundTrip::sceneDiff).
    SceneState sceneFromItem(const LibraryItem &d, bool isRecord);
    // Due parti di sceneFromItem che il load usa anche da sole. Le SCELTE:
    // modalita', sotto-tab (Cross Section solo con l'equazione 4D e senza
    // script: la SDF di uno script e' un campo 3D), Shell/Solid e resa (dal
    // renderMode composito: >= 10 = Shell, solo nei preset impliciti). I MOTI
    // di un record: viste e velocita' dei path (0 = chiave assente: il
    // default), ultimo moto camera ("none" = fermo: nessuno).
    static void choicesFromItem(const LibraryItem &d, SceneState *s);
    // La luce di partenza di un tipo di superficie, quella di sempre: Side il ray
    // marching (le due luci laterali), Front le parametriche. Un preset senza la
    // chiave "lighting" si apre con lei, e Save la scrive solo se diversa.
    static int defaultLightStyle(bool rayMarching) { return rayMarching ? 1 : 0; }
    void refreshLightStyleUi();   // il selettore Lighting: la luce del selezionato, spento in H3/S3
    static void motionFromItem(const LibraryItem &d, SceneState *s);
    // La superficie -- o la fascia selezionata, in ambito Mesh -- e' in
    // wireframe: la texture non si disegna. Vedi l'implementazione.
    bool textureTargetInWireframe() const;
    // Alpha globale del preset: slider E motore, anche a valore invariato.
    void applyPresetAlpha(float alpha);
    // defU/V/W e explicitU/V/W dal preset, per entrambi i rami di applyCommonData.
    // Limiti X/Y/Z (condivisi fra i due sotto-tab impliciti) riportati al default
    // "nessun taglio". Chiamata dal cambio di sotto-tab.
    void resetImplicitSharedFields();
    // Cambio di sotto-tab implicito (3D <-> Cross Section). Chiamata sia dal
    // cambio vero (currentChanged) sia dal riclic sulla linguetta gia' attiva,
    // che currentChanged non emette: stesso ruolo di applyModeTabReset.
    void applyImplicitSubTabReset(int subIndex);
    // Cambio di sotto-tab parametrico (Surface <-> Tubes), e riclic sulla
    // linguetta attiva: reset della scena, che disegna la superficie di
    // default della linguetta (il toro, o il trifoglio di defaultTubeTexts).
    void applyParametricSubTabReset();
    // Il tubo di default: un nodo trifoglio, spessore 0.12.
    static TubeTexts defaultTubeTexts();

    // --- Parsing, Strings & Scripts ---
    float parseMath(const QString &text, bool *ok = nullptr);
    float parseUIConstant(const QString &exprStr, float A, float B, float C, float D, float E, float F, float S, bool* ok = nullptr);
    struct CascadeConstants { float a, b, c, d, e, f, s; };
    // PASSI DI runScene (le guardie e il prologo Stop/Start restano a lei).
    // Validazioni comuni: campi X/Y/Z/P e costanti; false = Run fermato.
    bool validateRunInputs(RunOrigin origin);
    // Ramo TUBES del Run: curva asse, limiti u, direzione di riferimento,
    // motore (GLWidget::setTubeCurve) e spessore.
    void runSceneTube(RunOrigin origin, bool runDockOnly, const CascadeConstants &kc);
    // Il tubo di m_scene.tube nel motore (curva, riferimento, spessore,
    // dominio), senza popup: la validazione la fa chi chiama. false = la curva
    // non compila (errore in getShaderError). Usata dal Run e dal reset.
    bool applyTubeToEngine(float uMin, float uMax, const CascadeConstants &kc);
    // Almeno un campo della curva (i vuoti valgono 0), curva che cita u,
    // limiti u compilati e coerenti, spessore scritto: gate del tasto Run su
    // Tubes.
    bool hasCompleteTubeInput();
    // La curva di m_scene.tube cita u: senza, non c'e' curva (i limiti u si
    // spengono, come in Surface).
    bool tubeCurveUsesU() const;
    // Campiona la curva delle equazioni sulla CPU e ne ricava la copia del
    // tubo (tubeCopyFromCurve). false = la curva non si valuta (copia di
    // default: asse z, aperta).
    static bool sampleTubeCurve(const TubeTexts &tube, float uMin, float uMax,
                                const CascadeConstants &kc, int mesh, int meshes,
                                SurfaceEngine::TubeCopy *copy);
    // La copia di UN tubo dai punti della sua curva: direzione lontana da
    // tutte le tangenti (orienta la sezione) e chiusura in u. `curves` = un
    // vettore di punti (x, y, z, p) per istante di t, il primo a t = 0. Unica
    // sede della scelta: punti dalla CPU (equazioni) o dalla GPU (script).
    static SurfaceEngine::TubeCopy tubeCopyFromCurve(const std::vector<std::vector<QVector4D>> &curves);
    // SCRIPT DEL TUBO (dock Script sul sotto-tab Tubes): il corpo restituisce
    // vec4(x, y, z, p) in funzione di u e di `mesh`, le sezioni //MESH_BEGIN
    // dichiarano i tubi (u: e thickness:). Nel motore, senza popup: curva
    // campionata sulla GPU (TubeCurveSampler) per la copia di ogni tubo, parti,
    // dominio, spessore. false = non compila (errore in getShaderError).
    bool applyTubeScript(const QString &fullText, const CascadeConstants &kc);
    // Run del dock Script sul sotto-tab Tubes (onRunScriptClicked).
    void runTubeScriptFromDock(const QString &fullText);
    // Ripresa dello script del tubo da runScene (master Start, Invio su una
    // costante), come runSceneScript per le superfici.
    void runSceneTubeScript(RunOrigin origin, bool runDockOnly, const CascadeConstants &kc);
    // Coda comune dei Run del tubo: orologio, mesh e collasso.
    void finishTubeRun(RunOrigin origin, bool runDockOnly, const QString &curveText);
    // Sotto-tab Tubes con i campi della curva vuoti e uno script: la curva la
    // da' lo script (come una superficie da script, dove lo script prende il
    // posto delle equazioni). `applied` = lo script eseguito, non l'editor.
    bool tubeSceneFromScript(bool applied = true) const;
    bool tubeCurveFieldsEmpty() const;
    void runSceneScript(RunOrigin origin, bool runDockOnly);
    void runSceneImplicit(RunOrigin origin, bool runDockOnly);
    struct RunLimits { float uMin = 0, uMax = 0, vMin = 0, vMax = 0, wMin = 0, wMax = 0; };
    void runSceneParametric(RunOrigin origin, bool runDockOnly,
                            const CascadeConstants &kc, RunOutcomeGuard &outcome);
    // Variabili, composizione e limiti del ramo parametrico; *geodesic = la
    // scena e' un flusso geodetico (ha il suo ramo, runSceneGeodesic).
    bool checkParametricRunInputs(RunLimits *lim, bool *geodesic);
    void runSceneGeodesic(bool runDockOnly);
    // La sonda dei poli: false se l'equazione esplode sul dominio u/v.
    static bool equationStaysRenderable(const QString &eq, const CascadeConstants &kc,
                                        const RunLimits &lim);
    // Cio' che la cascata ha trovato di sbagliato nei campi. Lo mostra solo chi
    // parte da un gesto dell'utente (evaluateCascade): i percorsi programmatici
    // non aprono popup.
    struct CascadeIssues {
        QLineEdit *invalidEdit = nullptr;   // primo campo che non si valuta
        QString invalidName;
        QString negativeName;               // prima costante A..F negativa
    };
    // UNICO PARSER DELLA CASCATA: i campi lineA..lineS, ognuno valutato con le
    // costanti che lo precedono. A..F negative tornano all'ultimo valore valido
    // (S i negativi li accetta).
    CascadeConstants resolveCascadeConstants(bool restoreTextOnNegative,
                                             CascadeIssues *issues = nullptr);
    // Il gesto dell'utente su una costante (slider o campo): cascata, popup
    // degli errori, slider, motore e ricalcolo della mesh.
    void evaluateCascade();
    // COSTANTI NEL MOTORE: i valori dei campi (cascata risolta) diventano quelli
    // dell'UBO. E' la derivazione a senso unico campi -> motore.
    // Gli SLIDER sui valori risolti (passo 0.01, estremi che si allargano se
    // serve). Unica implementazione: la usano i gesti dell'utente
    // (evaluateCascade) e i percorsi programmatici.
    void syncConstantSliders(const CascadeConstants &k);
    // UNICO PUNTO che scrive le costanti nel motore. onlyIfChanged: non tocca
    // nulla a valori invariati (setEquationConstants segna la mesh da rifare).
    void setEngineConstants(const CascadeConstants &k, bool onlyIfChanged);
    // Campi -> slider + motore. always: scrive nel motore anche a valori
    // invariati (i Run, che la mesh la rifanno comunque).
    CascadeConstants pushConstantsToEngine(bool restoreTextOnNegative = true,
                                           bool always = false);
    // Ricalcola quali costanti sono in uso (updateConstantsUIState, che riporta
    // al valore neutro quelle cadute in disuso scrivendo a segnali BLOCCATI) e
    // porta i valori nel motore. Da chiamare dopo ogni cambio di codice che non
    // passa da un textChanged: era ripetuto a mano, e dove mancava lo slider
    // restava spento (sfondo dalla Library) o acceso a vuoto (texture spenta).
    void refreshConstants(bool restoreTextOnNegative = true);
    // Il testo delle equazioni dell'ULTIMO Run (m_eqApplied): cio' che
    // e' a schermo per equazioni e flusso geodetico, a differenza dei campi.
    QString activeEquationsText() const;
    // true da quando l'utente modifica un campo fino al prossimo load, reset,
    // scelta in Library o Run riuscito: in quell'intervallo cio' che e' scritto
    // non e' cio' che e' a schermo, e updateConstantsUIState conta anche
    // l'applicato prima di dichiarare una costante in disuso.
    bool m_constantsEditPending = false;
    // Limiti U/V/W: come parseMath ma con A..F/S registrate, cosi' "2*A" o
    // "pi/B" sono limiti validi. Risolve la cascata delle costanti a ogni
    // chiamata (i limiti stanno a valle: B puo' dipendere da A, e uMax da
    // entrambe). Usare SEMPRE questa e mai parseMath sui sei campi limite.
    float parseLimitField(const QString &text, bool *ok = nullptr);
    QString composeEquation(const QString &eq, const QString &uDef, const QString &vDef, const QString &wDef);
    void parseAndApplyScriptParams(const QString &scriptCode, bool restartAudio = true,
                                   bool onlyFillEmptyLimits = false);
    struct ScriptDirectives {
        QList<QPair<QString, QString>> values;   // ("u_min", "-3.0"), ("a", "1.2")... in ordine
        QHash<QString, DiscreteRange> discrete;  // "A := int(1,6);"
        QHash<QString, float> mins;              // "F := min(0.3);"
        QString meshVisible;                     // "MESH_VISIBLE := E;"
    };
    static ScriptDirectives parseScriptDirectives(const QString &scriptCode);
    // const: e' pura analisi del testo, non tocca stato. Serve tale ai lettori
    // const che devono sapere se un codice e' animato (anyMeshTextureCodeAnimated).
    bool hasTimeVariable(const QString& code) const;
    QString extractAudioDirectives(const QString& fullText);
    // Il codice GRAFICO di uno slot: toglie cio' che extractAudioDirectives
    // estrae (//MUSIC:, blocchi //SOUND_BEGIN..//SOUND_END, anche coi
    // marcatori spaziati "// SOUND_BEGIN") e i marcatori rimasti orfani. Le
    // due regole devono combaciare: un blocco estratto ma non tolto finiva
    // compilato come texture.
    static QString stripAudioDirectives(QString code);

    // Immagini citate da un record e non piu' trovabili su disco. La scansione
    // gira PRIMA che applyMotionExample tocchi qualunque cosa, cosi' il popup
    // si apre sulla scena del record PRECEDENTE ancora intatta invece che su
    // una mezza scena nuova (vedi il commento in cima ad applyMotionExample).
    struct MissingImageScan {
        QStringList paths;              // percorsi mancanti, senza duplicati
        bool surfaceKeptScript = false; // la texture superficie perde la sola foto: lo script resta
        bool bgKeptScript = false;      // idem per lo sfondo
        bool surfaceMissing = false;
        bool bgMissing = false;
        bool meshKeptScript = false;    // una fascia perde la sola foto: il suo script resta
    };
    // Sola lettura di data e del suo JSON: non modifica nulla, quindi puo'
    // girare prima del caricamento vero.
    MissingImageScan scanRecordForMissingImages(const LibraryItem &data);
    // SCRIPT, TEXTURE, SFONDO E SUONO dal preset (parte di sceneFromItem): lo
    // script della superficie (slot e applicato) se la scena viene dallo
    // script; per un record i codici di texture e sfondo senza il suono (che va
    // nel suo slot), senza il tag //IMG: di un'immagine mancante (scan), lo
    // sfondo vuoto se spento, l'accensione e le ancore della Library. Una
    // superficie riparte senza texture, sfondo e suono.
    void textureTextsFromItem(const LibraryItem &d, bool isRecord,
                              const MissingImageScan &scan, SceneState *s);
    // sceneFromItem con la scansione delle immagini gia' fatta (il load di un
    // record la fa una volta sola, prima del popup).
    SceneState sceneFromItem(const LibraryItem &d, bool isRecord, const MissingImageScan &scan);
    // PASSI DEL LOAD DI UN RECORD, nell'ordine in cui applyMotionExample li
    // chiama (le guardie RAII del load restano a lei: valgono per tutti).
    void warnMissingRecordImages(const MissingImageScan &scan);
    void stopMotionForRecordLoad();
    void applyRecordMode(const LibraryItem &data, const SceneState &file, bool asObject = false);
    void applyRecordColors(const LibraryItem &data);
    void applyRecordCamera(const LibraryItem &data, const SceneState &file, bool asObject = false);
    void applyRecordSurfaceTexture(const LibraryItem &data, const MissingImageScan &scan);
    void applyRecordBackgroundTexture(const LibraryItem &data);
    void syncTextureControlsAfterRecordLoad(const LibraryItem &data);
    void applyRecordSpeedsAndAngles(const LibraryItem &data, bool asObject = false);
    void startRecordCameraMotion(const LibraryItem &data);
    bool runRecordGeometry(const LibraryItem &data);   // true: scena da script
    // Il record non ha una superficie: salvato da una scena vuota (NEW), come
    // l'ambiente di una scena col solo sfondo. Niente script e vuoti i campi
    // della superficie della sua modalita'.
    static bool recordHasNoSurface(const LibraryItem &data);
    void restartRecordClocks(const LibraryItem &data, bool asObject = false);
    void startRecordSound();
    // PASSI DEL CLIC SU UNA VOCE DELLA LIBRARY (onExampleItemClicked).
    // false = l'utente ha annullato nel popup del lavoro non salvato.
    // Confermato: una texture su scena vuota ritrova la superficie di default,
    // un preset che sostituisce la scena diventa m_lastLoadedLibraryItem.
    bool confirmLibraryClick(QTreeWidget *src, QTreeWidgetItem *item);
    void clearOtherLibraryTrees(QTreeWidget *src);
    // La texture cliccata e' gia' quella in vigore sul bersaglio (codice,
    // rilievo, file del preset, editor non svuotato).
    bool libraryTextureIsActive(const LibraryItem &data);
    // Riclic su una texture gia' attiva: orologio, colori e inquadratura del preset.
    void restartActiveLibraryTexture(const LibraryItem &data);
    // LA SCENA DEL RESET (punto 5, tappa 5.4): cio' che resetScene(index,
    // loadDefaultSurface) lascia in m_scene, a partire dalla scena attuale --
    // al cambio di linguetta alcune parti sopravvivono (X/Y/Z/P verso il Ray
    // Marching, i campi RM verso il parametrico, lo slot della texture verso
    // il parametrico se non e' un riclic) -- e dalle memorie per modalita'
    // (steps, S). Non tocca nulla.
    SceneState defaultScene(int index, bool loadDefaultSurface, bool sameTabRestart) const;
    // PASSI DI resetScene, nell'ordine in cui li chiama.
    void stopSceneForReset();
    void resetScriptEngineForNewScene();
    void resetTextureAndSoundForNewScene();
    void resetAppearanceForNewScene();
    void resetRotationsForNewScene();
    void resetEngineToImplicit(bool loadDefaultSurface);
    void resetEngineToParametric(bool loadDefaultSurface);
    // LA SUPERFICIE VUOTA nel motore, nella modalita' e nel sotto-tab attuali:
    // la scena del tasto NEW e di un record senza superficie.
    void applyEmptySurfaceToEngine();
    void finishSceneReset();
    void clearLibrarySelectionAfterReset();
    // ASSEGNA una scena intera a m_scene, con la vista dei campi: equazioni,
    // campi RM, costanti e domini, Shell/Solid e resa, slot di script,
    // texture, sfondo e suono, codice e colori dello sfondo, accensione e
    // ancore; per ultimi limiti e path (showLineFields, che fa il giudizio sulle costanti
    // a scena completa). NON tocca: modalita' e sotto-tab (li cambia chi
    // gestisce la linguetta), steps (setSteps, col motore), moti, applicato
    // della texture (commitSurfaceTextureCode). La usano la testa del load e
    // il reset: e' la sola strada per cui una scena intera entra in m_scene.
    void assignSceneTexts(const SceneState &s);
    // PASSI DI applyCommonData, nell'ordine in cui li chiama.
    void resetEngineBeforePresetLoad(const LibraryItem &d, bool asObject = false);
    void applyPresetRenderAndLimits(const LibraryItem &d, bool isShell);
    void preparePresetScriptEngine(const LibraryItem &d, bool isScript);
    void applyPresetScript(const LibraryItem &d, bool isShell);
    void applyPresetEquations(const LibraryItem &d, bool isShell);
    void finishPresetLoad(const LibraryItem &d, bool isScript, bool asObject = false);

    // (Scansione dell'albero texture e selezione della voce corrispondente:
    // LibraryTreeFocus::selectTexture.)

public:
    // "Sync Focused Texture" (menu contestuale dei record): riporta nella scena
    // il codice aggiornato delle texture di libreria da cui il record proviene --
    // superficie e/o sfondo, quelle rimaste indietro -- lasciando intatti colori,
    // costanti, zoom e pan: cio' che ricaricare la texture dal dock
    // sovrascriverebbe. Non salva: il record va risalvato.
    bool syncFocusedTextureFromLibrary();
    bool syncSurfaceTextureFrom(const LibraryItem *lib);
    bool syncBackgroundTextureFrom(const LibraryItem *lib);
    // SFONDO SENZA TEXTURE, in un colpo solo: codice, testo dello script,
    // percorso dell'immagine, ancora di libreria, messaggio e immagine nella
    // GPU (torna background.png). Regola unica: sfondo spento = niente texture.
    // Prima ogni punto di spegnimento azzerava un pezzo diverso, e cio' che
    // restava generava lo "sfondo-immagine perso nei record": percorso rimasto
    // -> Save con enabled false e l'//IMG: di un'immagine tolta; immagine
    // rimasta in GPU -> riaccendendo si vedeva quella ma il Save, senza
    // percorso, scriveva enabled true e codice VUOTO (al reload: default).
    // Non tocca l'accensione (setBackgroundTextureEnabled): e' del chiamante.
    void forgetBackgroundTexture();
    // Una fascia da sincronizzare: indice della parte e voce da cui viene.
    struct MeshTextureSync { int part; const LibraryItem *lib; };
    bool syncMeshTexturesFrom(const QVector<MeshTextureSync> &items);
    // Voce di libreria da sincronizzare, o nullptr se non c'e' nulla da fare
    // (texture non da libreria, voce sparita, codice gia' uguale): una per la
    // superficie, una per lo sfondo, e una lista per le fasce (ognuna con la
    // SUA ancora, MeshPart::textureLibName). Il menu si accende se almeno una
    // risponde, e il suo tooltip dice quali.
    const LibraryItem *focusedTextureLibraryItem() const;
    const LibraryItem *focusedBgTextureLibraryItem() const;
    QVector<MeshTextureSync> focusedMeshTextureLibraryItems() const;
    // File del record in scena: il menu confronta con quello cliccato.
    QString currentRecordPath() const { return m_currentRecordPath; }

    // SONDA DELLO STATO TEXTURE (vedi SE_TEX_PROBE in mainwindow.cpp). Stampa in
    // UNA riga i tre canali del codice, i due slot di testo, l'ambito, F e i
    // flag: e' pensata per essere chiamata negli stessi punti di una sequenza e
    // letta in colonna, dove il guasto si vede come DIVERGENZA fra due campi.
    // Inerte quando la macro e' a 0.
    void dumpTextureState(const char *tag) const;
private:

    // --- UI State & Graphics ---
    // Mostra il messaggio della SCENA (con quelli di texture e sfondo) per
    // 'seconds' secondi; testo vuoto e niente altro da mostrare = nasconde.
    void showSceneHint(const QString &text, float seconds);
    void hideSceneHint();
    // Porta le costanti dichiarate discrete ("A := int(min,max);") all'intero
    // piu' vicino nel loro range. Chiamata al RILASCIO dello slider e all'Enter
    // nel campo, mai durante il trascinamento (renderebbe lo slider a scatti
    // mentre lo si muove). Ritorna true se ha modificato qualcosa.
    bool applyDiscreteConstants();
    void updateLayoutForMode(int mode);
    void setupSpeedControl(QPushButton* btnPlus, QPushButton* btnMinus,
                           std::function<float()> getter, std::function<void(float)> setter);
    // Le sei etichette delle velocita' di rotazione, scritte dal MOTORE (unica
    // copia delle velocita'): nessuno le scrive a mano e i tasti +/- non le
    // rileggono piu'.
    void refreshRotationSpeedLabels();
    void updateProjectionButtonText();
    void updateScriptButtonText();
    void updateTextureUIState(bool isTextureOn, bool resetColorTargetToFirst = false);
    bool activeTextureUsesColors() const;
    // COLORI u_col1/u_col2 (slot 1 o 2) della texture di superficie che i
    // picker mostrano e gli slider editano. Non sono stato ma una VISTA del
    // motore, l'unica fonte: i colori propri della fascia selezionata se ne ha,
    // altrimenti i due slot globali -- quelli che la fascia eredita, e quelli
    // della superficie in ambito All. Prima erano due membri (m_texColor1/2)
    // riallineati a mano a ogni cambio di fascia: su una fascia senza colori
    // propri restavano quelli della fascia guardata prima.
    QColor surfaceTexColor(int slot) const;
    // SCRIPT della texture di superficie / di sfondo (parametrico): cio' che
    // l'utente ha scritto, eseguito o no -- l'INTENZIONE, quella che il Save
    // scrive. E' il suo slot (vedi "DOCK SCRIPT: STATO E VISTA").
    // Solo lettura: la copia APPLICATA (m_scene.surfaceTextureCode / m_scene.bgTextureCode)
    // la scrive solo chi la manda al motore. Prima il Save ci travasava
    // l'editor, e dopo un salvataggio uno script mai eseguito risultava
    // applicato mentre il motore disegnava ancora il vecchio.
    // SCRIPT DI SUPERFICIE: via lo scritto (m_scene.surfaceScriptText) e l'applicato
    // (m_scene.surfaceScriptApplied), insieme. Svuotando solo il primo, caricando una
    // scena a equazioni dopo una da script il Save aveva ancora in mano lo
    // script della scena di prima.
    void clearSurfaceScript();
    QString surfaceTextureScript() const { return m_scene.surfaceTextureScriptText; }
    QString backgroundTextureScript() const { return m_scene.bgTextureScriptText; }
    // IMMAGINE della texture di superficie: il file caricato nel motore
    // (GLWidget::surfaceImagePath), vuoto se non c'e'. E' l'unica copia: prima
    // c'erano anche m_isImageMode e m_currentTexturePath, riallineati a mano in
    // una trentina di punti, e dove uno dei due restava indietro il Save
    // perdeva l'immagine (riclic su una texture di sfondo) o la GPU se la
    // teneva (tasto NEW). Chi carica o toglie l'immagine passa dal motore
    // (loadTextureFromFile, clearTexture, generateTexture).
    QString surfaceImagePath() const;
    bool surfaceHasImage() const { return !surfaceImagePath().isEmpty(); }
    // Gemello per lo SFONDO: l'immagine dell'utente caricata nel motore, vuoto
    // con la default (background.png). Dice QUALE immagine campiona iChannel0
    // sotto uno script, ed e' da qui che il Save ricostruisce il tag //IMG:.
    // Prima era una copia in MainWindow (m_currentBgTexturePath), azzerata in
    // punti che lasciavano l'immagine in GPU.
    QString backgroundImagePath() const;
    // La texture parametrica di superficie APPLICATA e' codice custom (e non la
    // scacchiera di default o la sola immagine)? Si deriva dal codice applicato:
    // era un flag (m_isCustomMode) scritto in una quindicina di punti, e il Run
    // dello script di una FASCIA lo scriveva col codice della fascia -- tornando
    // ad All i picker Colore della scacchiera di default restavano spenti.
    bool surfaceTextureIsCustom() const { return TextureCode::hasLogic(m_scene.surfaceTextureCode); }
    // PROVA E APPLICA il codice della texture PARAMETRICA di superficie: il
    // motore lo compila (un codice senza logica -- vuoto, o il solo tag //IMG:
    // -- lascia lo shader standard) e, solo se regge, diventa la copia applicata
    // m_scene.surfaceTextureCode. "" toglie la texture. Sede unica della coppia
    // "motore, poi copia applicata" per i GESTI (Run, Sync, Library, checkbox,
    // reset): era ripetuta a mano in ciascuno. I due load (applySurfaceExample,
    // applyMotionExample) restano a parte: li' la copia serve PRIMA che il
    // motore possa compilare (giudizio delle costanti, equazioni non ancora
    // applicate) e si riallinea in coda al load.
    bool commitSurfaceTextureCode(const QString &code);
    // LA SCELTA DI UNA TEXTURE DALLA LIBRARY (handleTextureSelection), a passi:
    // una texture incompatibile si rifiuta subito (refuseIncompatibleTexture);
    // sullo sfondo o sul bordo e basta; altrimenti la texture parametrica o Ray
    // Marching (false = finito li': messa su una fascia, o non compila), gli
    // orologi della texture e la coda (tasti, colori, ancora, messaggio,
    // costanti).
    void applyLibraryTextureToBackground(const LibraryItem &data);
    void applyLibraryTextureToBorder(const LibraryItem &data);
    bool applyLibraryTextureParametric(const LibraryItem &data, const QString &imgSrc,
                                       bool texGoesToMesh);
    bool applyLibraryTextureRM(const LibraryItem &data, const QString &imgSrc);
    void restartLibraryTextureClocks();
    void finishLibraryTexturePick(const LibraryItem &data);
    // SUONO della scena nella forma che il player e il Save capiscono: una riga
    // //MUSIC: o un blocco //SOUND_BEGIN..//SOUND_END. Il dock Sound accetta
    // anche GLSL nudo (un mainSound scritto senza marcatori): wrapSoundCode lo
    // avvolge. Prima lo avvolgeva solo il Run Sound, componendolo DENTRO il
    // codice della texture (m_scene.surfaceTextureCode / m_scene.bgTextureCode): l'audio
    // viveva in due posti, il Run Sound "applicava" in memoria uno script
    // texture mai eseguito, e il Save -- che legge m_scene.soundScriptText -- scriveva
    // il GLSL nudo in mezzo alla texture. L'audio vive solo in m_scene.soundScriptText.
    static QString wrapSoundCode(const QString &sound);
    QString soundCode() const { return wrapSoundCode(m_scene.soundScriptText); }
    // Tutto il codice in cui cercare l'audio da suonare (player, avvio
    // automatico, video): il suono per primo, poi gli script che possono
    // ancora portarne uno (uno script di superficie scritto a mano, una
    // texture utente salvata col suono dentro). Vuoto -> il testo dell'editor.
    // UNICO PUNTO: erano cinque concatenazioni, in ordini diversi.
    QString sceneAudioSource() const;
    // Il testo audio dell'oggetto k (0 = ambiente), selezionato o no.
    QString audioSourceOf(int k) const;
    // Un suono per oggetto, tutti in parallelo (una voce di AudioController
    // per oggetto). Suona la voce di k, se il suo testo ha un audio; gli errori
    // (file mancante, shader) si mostrano con showSoundError.
    bool playObjectSound(int k, bool reportErrors = true);
    // Fa partire i suoni degli oggetti da `first` in poi che non suonano e che
    // l'utente non ha fermato.
    void startObjectSounds(int first);
    bool objectSoundStopped(int k) const;
    void showSoundError(const QString &err);
    // Granulari: la texture attiva referenzia u_col1 / u_col2 (token = "u_col1"/"u_col2").
    // Servono per abilitare i due picker INDIPENDENTEMENTE: una texture che usa solo
    // u_col1 (es. "Xor") non deve lasciare attivo il picker di col2, che non avrebbe
    // effetto. activeTextureUsesColors() resta la OR delle due (true se almeno una).
    bool activeTextureUsesColorToken(const QString &token) const;
    // true se lo script campiona iChannel0 (Animated Images) MA nessuna immagine
    // e' caricata: in quel caso mostra la scacchiera procedurale di fallback,
    // che usa u_col1/u_col2, quindi i picker colore vanno accesi.
    bool samplesImageWithoutOne(const QString &code) const;
    // true se la texture attiva (superficie/sfondo, parametrico o ray marching)
    // ha del codice salvabile: rispecchia la selezione dei campi di
    // PresetSerializer::saveTexture(). Pilota l'abilitazione del tasto Save.
    bool hasSavableTexture() const;
    void updateFlatPreviewButton();
    // Il testo del modulo equazioni in cui cercare 't': equazioni (o
    // l'equazione implicita del sotto-tab), script di superficie applicato e,
    // col pannello geodetico, i campi del flusso.
    QString equationModuleCode() const;
    // MODULI DEL MASTER, uno per uno: il master START avrebbe qualcosa da
    // accendere (available) e lo e' gia' (running)? Le condizioni sono quelle
    // con cui START accende ciascuno. Una sede sola per il testo del tasto --
    // STOP solo quando TUTTI i moduli accendibili sono accesi: accende tutto,
    // spegne tutto, i singoli moduli si comandano coi loro tasti -- e per chi
    // deve sapere se qualcosa si muove (isAnythingMoving).
    struct MasterActivity {
        bool eqAvailable = false, eqRunning = false;          // geometria con 't', flusso geodetico
        // Texture di superficie e delle fasce. texRunning = girano TUTTI i loro
        // orologi (il master dice STOP solo cosi'); texAnyRunning = ne gira
        // almeno uno (qualcosa si muove).
        bool texAvailable = false, texRunning = false, texAnyRunning = false;
        bool bgAvailable = false, bgRunning = false;          // texture di sfondo
        bool volAvailable = false, volRunning = false;        // volume della scena (mainwindow_volume.cpp)
        // Texture del BORDO: un modulo a se', col suo orologio. Sommata alla
        // texture di superficie la faceva risultare "in moto" anche ferma, e
        // il master diceva STOP con un modulo spento.
        bool borderAvailable = false, borderRunning = false;
        bool cameraAvailable = false, cameraRunning = false;  // rotazioni e path (uno alla volta)
        bool audioAvailable = false, audioRunning = false;
        // In una SCENA le rotazioni dell'oggetto selezionato sono un modulo a
        // se': la camera sono i soli path (l'ambiente non ruota, gli oggetti
        // ruotano insieme ai path). Con un oggetto solo restano dentro la camera.
        bool rotationAvailable = false, rotationRunning = false;
        // Il path dell'oggetto selezionato (dock Objects), col suo orologio.
        bool objectPathAvailable = false, objectPathRunning = false;
        bool anyRunning() const {
            return eqRunning || texAnyRunning || bgRunning || volRunning || borderRunning || cameraRunning
                || audioRunning || rotationRunning || objectPathRunning;
        }
        bool allRunning() const {
            return (!eqAvailable || eqRunning) && (!texAvailable || texRunning)
                && (!bgAvailable || bgRunning) && (!volAvailable || volRunning)
                && (!borderAvailable || borderRunning)
                && (!cameraAvailable || cameraRunning) && (!audioAvailable || audioRunning)
                && (!rotationAvailable || rotationRunning) && (!objectPathAvailable || objectPathRunning);
        }
    };
    MasterActivity masterActivity() const;
    // IL MASTER SU TUTTA LA SCENA (2.0, richiesta dell'utente 2026-10-21):
    // l'oggetto selezionato e la scena dal vivo (masterActivity), gli altri
    // oggetti dal riepilogo della loro sessione. any = qualcosa si muove, all =
    // tutto cio' che puo' muoversi si muove (il master dice STOP solo cosi').
    // Con un oggetto solo e' masterActivity.
    struct SceneMasterState { bool any = false, all = true; };
    SceneMasterState sceneMasterState() const;
    // CIO' CHE ERA FERMO nel file di una scena (chiave "stopped" della scena, per
    // l'ambiente, e di ogni oggetto): i moduli dell'oggetto selezionato che
    // potevano muoversi e al Save erano fermi. Il load li rimette fermi: prima
    // ripartiva tutto, e una scena salvata col master su START si riapriva su
    // STOP (segnalato dall'utente, 2026-12-12). Senza la chiave (i file di
    // prima, i record) tutto parte, come sempre. Le rotazioni e il path di un
    // oggetto li portano gia' "motion" e "pathRunning". `cameraMoves`: il moto
    // della camera dal Save, che durante i suoi dialoghi lo tiene fermo.
    QJsonArray stoppedModulesJson(bool cameraMoves) const;
    void applyStoppedModules(const QJsonArray &modules);
    // Le due meta' "oggetto" del master, sull'oggetto selezionato: STOP ferma
    // orologi, texture, flusso geodetico e rotazioni; START li riaccende senza
    // ricompilare (le equazioni restano quelle applicate). Per gli altri oggetti
    // le chiama forEachOtherObject, selezionandoli uno alla volta.
    void stopObjectForMaster();
    void startObjectForMaster();
    void forEachOtherObject(const std::function<void()> &fn);
    // Qualcosa si muove o suona. Era il significato del "STOP" del master prima
    // che il tasto seguisse la regola di tutti i moduli: chi lo leggeva per
    // sapere se fermare e poi ripristinare le animazioni chiede a questa.
    bool isAnythingMoving() const { return sceneMasterState().any; }
    void updateMasterButtonState();
    void applyAnimationState(bool animated, bool dockOnly = false);
    bool hasAnyRotationSpeed() const;
    void generateTexture();
    void applyDefaultCheckerShader();
    // Codice texture di superficie GLOBALE + quello delle mesh con texture
    // propria accesa: e' cio' su cui va deciso se il clock texture deve girare.
    QString allSurfaceTextureCode() const;
    // Codici delle texture delle FASCE, per decidere quali costanti sono in uso:
    // tutte le parti con texture propria (accese o no, in qualunque ambito) piu'
    // quelle del record ancora in m_pendingMeshParts. Vedi la definizione.
    QStringList meshTextureCodesForConstants() const;
    // Il codice GLSL usa la costante 'letter'? Maiuscola e non dichiarata come
    // variabile locale. Unica sede della regola.
    static bool glslUsesConstant(const QString &glsl, const QString &letter);
    // FOV UNICO (slider nel dock renderer, sotto Light). Unico punto che imposta
    // il campo visivo: allinea slider + etichetta e applica SEMPRE il valore
    // alla proiezione, senza dipendere da quale moto stia guidando la camera.
    // Sostituisce applyPathFov3D/applyPathFov4D, che agivano solo con la
    // rispettiva path in corsa (da fermo il FOV era inerte e non correggibile,
    // e i due slider si contendevano lo stesso m_cameraFov).
    void applyCameraFov(float deg);

    // ASPETTO PER-MESH (spinbox nel dock renderer). updateMeshSelectorRange va
    // chiamata dopo ogni rigenerazione della mesh: con una superficie a mesh
    // singola il massimo resta 0 e lo spinbox mostra solo "All", quindi la
    // funzionalita' resta invisibile dove non serve.
    void updateMeshSelectorRange();
    void syncAppearanceControlsToActiveMesh();
    // BASE / PHONG / WIREFRAME. Lo stato e' m_scene.renderMode (globale: quello
    // che le mesh senza modalita' propria ereditano e che il preset salva) e,
    // per una fascia, la sua MeshPart. I radio ne sono la VISTA: chi vuole
    // sapere la modalita' chiede a shownRenderMode(), non ai radio.
    // La modalita' che i radio mostrano: quella efficace della fascia
    // selezionata (parametrico, multi-mesh), altrimenti la globale.
    int shownRenderMode() const;
    // L'unica scrittura dei radio: su shownRenderMode(), a segnali bloccati
    // (il loro toggled e' il clic dell'utente).
    void refreshRenderRadios();
    // Forma dello sfondo (GLWidget::BgSkyMode): porta radio E motore sullo stato
    // indicato, a segnali bloccati. Unica via per load e reset -- il clic
    // dell'utente passa dal toggled dei radio.
    void applyBackgroundSkyMode(int mode);
    // I radio della forma, nell'ordine di GLWidget::BgSkyMode.
    QList<QRadioButton*> bgSkyRadios() const;
    // Gruppo Background Controls acceso solo col bersaglio Background, e tooltip
    // che dicono perche' quando e' spento. Chiamata da updateRenderState e da
    // onColorTargetChanged (vedi la definizione per il perche' di entrambe).
    void updateBackgroundControlsGate();
    // Il contrario: comandi della SUPERFICIE spenti col bersaglio Background.
    // Ultima chiamata di updateRenderState (vedi la definizione).
    void updateSurfaceControlsGate();
    void refreshFovControls();
    // Il bordo e' dei lati del dominio parametrico: in Ray Marching il radio
    // Border si spegne, e col bersaglio Border si torna su Surface.
    void updateBorderControlsGate();
    // COMANDO: l'utente ha cliccato un radio Base/Phong/Wireframe. E' l'unico
    // punto che puo' scrivere una modalita' PROPRIA sulla mesh selezionata; con
    // "All" agisce sul globale come da sempre. Tenuto separato dal DISPLAY (i
    // radio mossi da syncAppearanceControlsToActiveMesh) perche' e' proprio la
    // confusione fra i due ruoli che rendeva instabile il wireframe per-mesh.
    void onUserRenderModeChosen();
    // Vera mentre syncAppearanceControlsToActiveMesh sta muovendo i controlli:
    // impedisce che i segnali di quei widget la facciano rientrare.
    bool m_syncingMeshControls = false;
    // Aspetto per-mesh letto da un preset: al momento di applyCommonData le parti
    // non esistono ancora, quindi resta in sospeso qui e viene riversato dopo la
    // rigenerazione della griglia.
    std::vector<MeshPart> m_pendingMeshParts;
    // Ambito All/Mesh letto dal preset, applicato quando le parti esistono.
    // m_meshScopePending lo rende un'azione UNA-TANTUM: il punto di applicazione
    // e' agganciato a meshPartsChanged, che scatta a ogni rigenerazione della
    // griglia, e senza il consumo l'ambito veniva riportato allo stato del
    // preset a ogni cambio di costante.
    bool m_pendingMeshScopeAll = false;
    bool m_meshScopePending = false;
    // Alzato da applyPendingMeshScope quando ha appena impostato la parte attiva
    // del preset, consumato da updateMeshSelectorRange nello stesso giro.
    // Serve perche' quei due girano in sequenza sullo stesso meshPartsChanged:
    // il primo porta la parte attiva a 0, e il secondo trova percio' "moved"
    // FALSO (spinbox 1 -> indice 0, gia' uguale) e salta il sync degli slider,
    // che restano sul colore GLOBALE mentre la mesh 1 ne ha uno proprio.
    bool m_meshScopeJustApplied = false;
    void applyPendingMeshAppearance();
    // Ripristina l'ambito All/Mesh salvato col preset. Chiamata da
    // applyPendingMeshAppearance PRIMA dell'early-return, cosi' vale anche per i
    // preset che non portano aspetto per-mesh.
    void applyPendingMeshScope();
    // Il selettore All/Mesh e' utilizzabile solo con piu' fasce e fuori dal
    // Background; updateMeshScopeEnabled applica il gating e, se non lo e',
    // riporta l'ambito su "All".
    bool meshScopeUsable() const;
    // CAMPO MESHES (riga del pannello Multi Mesh): quante copie della
    // superficie o della curva. Il testo sta in m_scene.meshCount (un numero o
    // un'espressione con le costanti, come i limiti); lo slider va da 1 a
    // kMeshCountSliderMax e si allarga coi valori scritti, fino a
    // kMeshCountMax. Le equazioni e gli script distinguono le copie con `mesh`
    // e ne leggono il numero con `meshes`.
    static constexpr int kMeshCountMax = 64;
    static constexpr int kMeshCountSliderMax = 24;
    void setMeshCountText(const QString &text);
    // Il numero valutato, 1..kMeshCountMax (testo vuoto = 1).
    int meshCountValue(bool *ok = nullptr);
    bool meshCountUsesConstants() const;
    // LA REGOLA DELLE PARTI, unica sede: senza sezioni //MESH_BEGIN, N copie
    // sul dominio corrente (followsGlobalDomain); con UNA sezione, N copie di
    // quella; con piu' sezioni comandano le sezioni e il campo e' spento.
    // `source` e' il testo appena applicato (equazioni, script o curva del
    // tubo): se non usa `mesh` le copie sarebbero identiche e sovrapposte,
    // quindi resta una mesh sola e il campo si spegne.
    std::vector<MeshPart> countMeshParts(const std::vector<MeshPart> &sections,
                                         const QString &source);
    bool meshCountUsable() const;
    // Il numero di mesh che il campo e lo slider MOSTRANO: le sezioni se sono
    // piu' d'una, 1 se la sorgente non usa `mesh`, altrimenti il campo.
    int shownMeshCount();
    void pushMeshCountSlider();
    void commitMeshCountOnEnter();
    // Il numero nuovo a schermo: riapplica la scena com'e' (commit di servizio).
    void applyMeshCount();
    // Un'espressione con le costanti cambia valore con loro (evaluateCascade).
    void refreshMeshCountFromConstants();
    void updateMeshCountControls();
    int m_lastAppliedMeshCount = 1;   // copie dell'ultima applicazione
    int m_lastSectionCount = 0;       // sezioni //MESH_BEGIN della scena
    bool m_lastSourceUsesMesh = false; // la sorgente applicata usa `mesh`
    // true se almeno una fascia ha una texture propria accesa: il modulo
    // "texture di superficie" e' attivo anche senza texture globale.
    bool anyMeshTextureActive() const;
    // Almeno una fascia con texture accesa il cui codice usa il tempo: e' cio'
    // che il master button deve considerare "in movimento" per le per-mesh.
    bool anyMeshTextureCodeAnimated() const;
    // Riaccende l'orologio di ogni fascia con texture propria ANIMATA (e spegne
    // le altre): gesto simmetrico dello Stop in ambito "All", senza il quale le
    // texture per-mesh non ripartono piu'.
    void restartAnimatedMeshTextures();
    void updateMeshScopeEnabled();
    void toggleProjection();
    bool applyBackgroundTextureIfNeeded();

    // --- Geometry & Geodesic Flow ---
    // L'applicato = lo scritto di adesso (m_eqApplied = m_scene.eq).
    void snapshotActiveEquations();
    void commitUiFieldsDuringMotion();
    // Ritornano true se la modifica e' stata APPLICATA, false se rifiutata
    // (limite non valido, min>=max, snapshot assente, singolarita').
    // L'aggiornamento avviene SOLO all'Invio o al Run: cambiare campo senza
    // Invio non applica nulla, per nessun tipo di campo. Vedi il commento in
    // mainwindow.cpp sopra commitLimitFieldOnEnter.
    bool commitFieldsOnEnter();
    // Quante volte commitFieldsOnEnter ha girato. I filtri tastiera lo leggono
    // PRIMA di w->clearFocus() e dopo: se e' cambiato, il clearFocus() ha gia'
    // fatto scattare editingFinished -- il cui handler (costanti) chiama gia'
    // commitFieldsOnEnter -- e il filtro NON deve chiamarlo una seconda volta.
    // Senza questo onStartClicked girava due volte per un solo Invio, e OGNI
    // validatore al suo interno (sintassi, parentesi, identificatori, uso di W,
    // campi incompleti...) mostrava il suo popup DUE volte di fila.
    // Un contatore e non un flag a tempo: i popup sono exec() con un loop di
    // eventi annidato, che consumerebbe un QTimer::singleShot(0) mentre il box
    // e' ancora aperto: al ritorno la guardia sarebbe gia' scaduta.
    quint64 m_commitOnEnterCount = 0;
public:
    quint64 commitOnEnterCount() const { return m_commitOnEnterCount; }
private:
    // Invio su un campo path (chiamata dai filtri tastiera desktop/mobile,
    // che CONSUMANO il Return: returnPressed non arriva mai ai QLineEdit):
    // a moto attivo ricompila le equazioni del path del campo al volo.
    void commitPathFieldOnEnter(const QString& fieldName);
    // IL TESTO SCRITTO E NON APPLICATO SI VEDE (richiesta dell'utente,
    // 2026-11-25: un campo svuotato o cambiato senza Invio sembrava applicato,
    // e alla prima azione ricompariva cio' che c'era prima).
    // Esc su un campo path (filtro tastiera desktop): i campi di quel path
    // tornano al path applicato.
    void revertPathFieldsOnEscape(const QString &fieldName);
    // Il testo dei campi del path del selezionato e' diverso da quello
    // applicato: resta suo (ObjectSession::pathDraft) quando si seleziona un
    // altro oggetto. Dopo ogni modifica dei campi, un commit, un Esc.
    void noteObjectPathDraft();
    // Il bordo "non applicato" sui campi dei path: dell'oggetto selezionato
    // (testo diverso dal suo path), della camera (testo diverso dal path
    // compilato, quando la camera e' su quel path).
    void refreshPathFieldMarks();
    // Lo stesso bordo sui campi del dock Equations (superficie, composizione,
    // vincoli, flusso geodetico) il cui testo e' diverso da quello applicato
    // (m_eqApplied): prima il solo segno era il tasto Run acceso.
    void refreshEquationFieldMarks();
public:
    // Il segno su un campo, con il suo tooltip (al ritorno, quello di prima).
    // Proprieta' dinamica "notApplied", bordo nel foglio di stile.
    static void markNotApplied(QWidget *field, bool on, const QString &tip);
    static bool isMarkedNotApplied(const QWidget *field) { return field && field->property("notApplied").toBool(); }
private:
    // Stessa provenienza (filtri tastiera): l'Invio su un limite U/V/W applica
    // subito il nuovo dominio, senza toccare le equazioni in sospeso.
    bool commitLimitFieldOnEnter(const QString& fieldName);
    // GEMELLO PER-MESH del precedente: i quattro campi u/v del pannello Multi
    // Mesh scrivono il dominio della SOLA parte selezionata.
    // Due differenze deliberate rispetto ai limiti globali:
    //  - si applica SEMPRE subito (niente attesa del Run). I limiti globali
    //    aspettano perche' fanno parte della definizione della superficie
    //    INSIEME a equazioni e vincoli, e applicarli da soli mostrerebbe la
    //    superficie vecchia tagliata dai limiti nuovi. Qui non c'e' quella
    //    coppia: le equazioni sono gia' applicate e si cambia il dominio di una
    //    sola parte, esattamente come il colore o la densita' wireframe.
    //  - non tocca m_parametricApplied: il Run dello script RISCRIVE questi
    //    domini (lo script e' l'autorita'), quindi accendere il Run come
    //    "modifica da applicare" indicherebbe il contrario di cio' che accade.
    bool commitMeshLimitFieldOnEnter(const QString& fieldName);
    // Display dei quattro campi u/v per-mesh sul dominio della parte attiva.
    void syncMeshLimitFields();
    // useAppliedLimits: legge il dominio GIA' APPLICATO dall'engine invece dei
    // campi UI. Serve al tick del moto (advanceGeodesicFlowBy), che gira di
    // continuo su un record animato: rileggendo il testo dei campi raccoglieva
    // le cifre a meta' digitazione e il limite si applicava senza attendere
    // l'Invio. I percorsi interattivi (Run, Invio sui limiti) leggono i campi.
    // useAppliedEquations: usa le equazioni GIA' APPLICATE (snapshot m_eqApplied)
    // invece del testo dei campi, anche a moto FERMO. Serve all'Invio sui
    // limiti: quello deve applicare SOLO il dominio, mai equazioni modificate e
    // non ancora confermate col Run. A moto attivo il disaccoppiamento c'e'
    // gia'; questo flag lo estende al caso fermo.
    bool updateGeodesicMesh(bool useAppliedLimits = false, bool useAppliedEquations = false);
    // useAppliedEquations: nel ramo geodetico usa le equazioni X/Y/Z/P
    // dell'ultimo Run (snapshot m_eqApplied) invece del testo dei campi. Lo
    // passano i chiamanti che NON sono un Run -- debounce di Steps e costanti,
    // navigazione, ripristino path -- perche' un ricalcolo innescato da loro
    // non deve applicare equazioni ancora in corso di scrittura. I Run veri
    // (runMetricScript, load preset) lo lasciano a false.
    void checkAndTriggerMeshUpdate(bool useAppliedEquations = false);
    void stopGeodesicAnimation();
    bool isGeodesicMotionActive() const;
    bool hasGeodesicText() const;
    bool geodesicFieldsAreFinite(const QStringList& exprs, float uMin, float uMax, float vMin, float vMax, float A, float B, float C, float D, float E, float F, float S);



protected:
    // Chiusura della finestra: ultimo percorso distruttivo che non chiedeva
    // niente. Passa dalla stessa confirmDiscardUnsaved(ScopeScene) di tutti
    // gli altri -- se l'utente annulla, l'evento viene ignorato e l'app resta
    // aperta. Non duplicare qui la logica dei flag: la decisione sta tutta in
    // hasUnsavedWork().
    void closeEvent(QCloseEvent* event) override;
    void changeEvent(QEvent* event) override;
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    bool event(QEvent* event) override;
    // Il pulsante coi tre puntini, nell'angolo dell'area libera (iOS).
    void placeMobileMenuButton();
#endif
    void hideEvent(QHideEvent* event) override;
    void showEvent(QShowEvent* event) override;
};

#endif // MAINWINDOW_H
