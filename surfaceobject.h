#ifndef SURFACEOBJECT_H
#define SURFACEOBJECT_H

// UN OGGETTO DELLA SCENA (2.0): una superficie col suo motore, il suo aspetto,
// le sue risorse GPU, la sua posa coi suoi moti e i suoi orologi. Sono i dati
// che fino alla 1.4 stavano in GLWidget accanto a quelli della VISTA
// (camera, proiezione e osservatore 4D, sfondo, luce comune, timer, recorder),
// che restano li'. La modalita' Superficie e' una scena con un oggetto solo.
//
// Tappa 1a: solo i DATI, spostati cosi' come erano (i commenti sono quelli
// originali, coi nomi senza il prefisso m_). Le funzioni che li usano sono
// ancora in GLWidget, che li raggiunge da m_obj.

#include "surfaceengine.h"
#include "geometrybuilder.h"   // WireframeRange

#include <rhi/qrhi.h>
#include <QByteArray>
#include <QColor>
#include <QElapsedTimer>
#include <QHash>
#include <QImage>
#include <QMap>
#include <QMatrix4x4>
#include <QQuaternion>
#include <QString>
#include <QVector2D>
#include <QVector3D>
#include <QVector4D>
#include <memory>
#include <vector>

class QTimer;
struct DriveProbe;

struct SurfaceObject
{
    // Parametrico o Ray Marching: ogni oggetto ha il suo.
    enum EngineMode {
        ModeParametric = 0,
        ModeImplicit   = 1
    };
    // Il bordo, acceso, si vedrebbe? Vedi GLWidget::borderAvailability.
    enum class BorderAvailability { Unknown, Visible, None };
    // Densita' di default del wireframe del bordo (GLWidget::BorderStyle).
    static constexpr int kBorderWireAlongDefault = 8;
    static constexpr int kBorderWireAroundDefault = 2;

    // ==========================================================
    // MOTORE E MODALITA'
    // ==========================================================
    std::unique_ptr<SurfaceEngine> engine;
    EngineMode engineMode = ModeParametric;
    // Campo implicito "mal condizionato": equazioni a PRODOTTO di piu' fattori
    // (es. preset "Chain" = -(f1*f2*...*f6)) hanno un range dinamico enorme
    // (~1e9) e cambiano segno per PARITA' del prodotto anche lontano da ogni
    // superficie reale. Il ramo trasparente (marchNextLayer) rileva le facce col
    // cambio di segno GREZZO del campo, quindi aggancia questi crossing FANTASMA
    // e il compositing esce con alpha~0 -> la superficie SPARISCE con alpha<1.
    // Il ramo OPACO usa d=val/gradLen e non ne soffre. Quando questo flag e' true
    // forziamo alpha=1.0 (fallback a opaco) e la UI disabilita lo slider alpha.
    // Rilevato empiricamente campionando il campo su CPU in setImplicitEquation:
    // NON e' un'euristica sulla stringa (un legittimo (x)*(y) non lo attiva).
    bool implicitIllConditioned = false;
    // SOLO ANDROID: avviso (non blocco) per la trasparenza che potrebbe degradare.
    // Sempre false su desktop/iOS. Vedi implicitTransparencyMayDegrade().
    bool implicitTransparencyWarn = false;

    // ==========================================================
    // GEOMETRIA (equazioni applicate, griglia, dominio delle texCoord)
    // ==========================================================
    QString eqX, eqY, eqZ, eqW;
    bool meshNeedsUpdate = true;
    int indexCount = 0;
    int wfStepU = 4;
    int wfStepV = 4;
    int raySteps = 100;
    float surfaceScale = 2.0f;
    bool isCustomMesh = false;
    // UNA SUPERFICIE DI S3 IN UNA SCENA S3 (cartella S3 della Library, il vec4
    // sulla 3-sfera): il punto e' gia' di S3, e la scena non lo porta dentro con
    // la mappa esponenziale (GLWidget::sphericalNativeObject, surface.vert
    // S3_NATIVE). Lo decide MainWindow::refreshSphericalNativeObjects.
    bool sphericalNative = false;

    // DOMINIO DI RIFERIMENTO delle coordinate texture della mesh geodetica.
    // Le texCoord sono la frazione di QUESTO dominio, non dell'intervallo
    // corrente: e' cio' che tiene la texture ancorata alla geometria quando si
    // restringe l'intervallo (la si vede TAGLIATA, non compressa). Fissato al
    // primo calcolo dopo un load/reset (uvRefValid=false) e tenuto fermo
    // finche' non se ne carica un altro, cosi' il preset conserva l'aspetto con
    // cui e' stato salvato.
    bool  uvRefValid = false;
    float uvRefUMin = 0.0f, uvRefUSpan = 1.0f;
    float uvRefVMin = 0.0f, uvRefVSpan = 1.0f;

    // ==========================================================
    // EQUAZIONI IMPLICITE (Ray Marching)
    // ==========================================================
    QString eqImplicitF = "x*x + y*y + z*z - 1.0";
    // Equazione a 4 variabili (x,y,z,p) del sotto-tab Cross Section. Stato
    // separato da eqImplicitF: i due sotto-tab (3D / Cross Section) non si
    // sovrascrivono a vicenda. p e' la quarta coordinata del punto nel
    // riferimento della superficie, ricavata applicando la rotazione 4D INVERSA
    // al punto (x,y,z,0) della camera — vedi createImplicitFragmentShader().
    // Default: 3-toro T^3 (toro-di-tori, S=x^2+y^2+z^2+A^2, M=S+p^2+B^2-C^2),
    // A=raggio esterno, B=raggio intermedio, C=raggio tubo. A p=0 NON si
    // riduce al toro 2D standard: e' proprio l'oggetto 4D nel suo riferimento.
    // DEVE combaciare con kT3Equation in MainWindow::loadCrossSectionDefaultSurface
    // (fattore di scala compreso): sono due copie della stessa equazione, e una
    // che resta indietro e' un default incoerente con cio' che l'utente vede.
    QString eqCrossSectionF =
        "0.5*(((x*x+y*y+z*z+p*p+A*A+B*B-C*C)^2 + 4*(A*A-B*B)*(x*x+y*y) - 4*B*B*(z*z+A*A))^2 "
        "- 16*A*A*(x*x+y*y)*(x*x+y*y+z*z+p*p+A*A-B*B-C*C)^2)";
    // Quale delle due equazioni sopra e' quella attiva nello shader compilato.
    bool implicitUsesCrossSection = false;

    // ==========================================================
    // COSTANTI DEL FLUSSO GEODETICO
    // ==========================================================
    // Il flusso geodetico si calcola in geodesiccalculator + compute shader:
    // qui resta solo la mappa delle costanti (GLWidget::setConstants).
    QMap<QString, float> constants;

    // ==========================================================
    // UNIFORM PROPRI CHE NON CAMBIANO A OGNI FRAME
    // ==========================================================
    // Li scrivono i setter (costanti A..F e S, dominio u/v, taglio x/y/z del
    // Ray Marching) e prepareObjectUniforms li copia nel blocco a ogni frame.
    // Fino alla tappa 1c stavano solo in GLWidget::m_uboData, la copia di
    // lavoro degli uniform, che pero' e' una per tutti gli oggetti: le costanti
    // di uno avrebbero sovrascritto quelle dell'altro.
    QVector4D mathParams;    // A, B, C, S
    QVector4D mathParams2;   // D, E, F
    float uMin = 0.0f, uMax = 0.0f, vMin = 0.0f, vMax = 0.0f;
    float xMin = -10.0f, xMax = 10.0f, yMin = -10.0f, yMax = 10.0f, zMin = -10.0f, zMax = 10.0f;

    // ==========================================================
    // ASPETTO (resa, colore, luce propria, guscio, bordo)
    // ==========================================================
    int renderMode = 0;
    // Indice della mesh su cui agiscono i controlli di aspetto; -1 = "All"
    // (stato globale). Vedi setActiveMeshPart.
    int activeMeshPart = -1;
    bool meshAppearanceBypass = false;
    // Vero in ambito "All": l'aspetto per-parte e' SOSPESO (ignorato dal render,
    // non cancellato), cosi' la superficie si disegna come una sola e i valori
    // per-mesh restano disponibili per quando si torna su "Mesh".
    bool meshAppearanceUniform = false;
    // True quando lo script ray marching definisce la direttiva Inner:=
    // (seconda superficie opaca interna, es. orizzonte di Kerr). Settato in
    // createImplicitFragmentShader() e inviato alla GPU via u_dummyZero.y.
    bool raymarchHasInner = false;
    bool textureEnabled = false;
    bool isSpecularEnabled = false;
    int lightStyle = 0;   // 0 = Front, 1 = Side (ObjectState::lightStyle)
    static constexpr int kLightUnset = 2;   // sull'ambiente di una scena: la luce non e' ancora decisa
    float alpha = 0.5f;
    float red = 1, green = 1, blue = 1;
    float lightIntensity = 1.0f;
    // 0.005 = il guscio storico della sfera unitaria (dove |grad| = 2).
    float shellThickness = 0.005f;
    // MARCHER: false = sphere tracing storico. Default conservativo, cosi' ogni
    // superficie che non chiede esplicitamente l'ibrido si disegna come sempre
    // (i record 3D esistenti, che con l'ibrido mostravano difetti sui bordi).
    // Il T^3 del Cross Section lo accende da loadCrossSectionDefaultSurface, e i
    // preset lo portano nella chiave "hybridMarcher".
    bool hybridMarcher = false;
    float tubeRadius = 0.1f;
    float borderRadius = 0.0f;
    QColor borderColor = QColor::fromRgbF(1.0f, 1.0f, 1.0f);
    int borderRenderMode = 0;
    int borderWireAlong = kBorderWireAlongDefault;
    int borderWireAround = kBorderWireAroundDefault;
    QString borderTexCode;
    bool borderTexEnabled = false;
    QColor borderTexCol1 = QColor::fromRgbF(0.20f, 0.80f, 0.20f);
    QColor borderTexCol2 = QColor(Qt::black);
    float borderTexZoom = 1.0f;
    QVector2D borderTexPan = QVector2D(0.0f, 0.0f);
    float borderTexRotation = 0.0f;
    QString borderTexLibName;
    QString borderTexHint;
    float borderTexHintSeconds = 6.0f;
    bool borderTexAnimating = false;
    float borderTimeTex = 0.0f;
    float texRed1 = 1.0f, texGreen1 = 1.0f, texBlue1 = 1.0f;
    float texRed2 = 0.0f, texGreen2 = 0.0f, texBlue2 = 0.0f;

    // ==========================================================
    // TEXTURE DI SUPERFICIE E IMMAGINI DELLE FASCE
    // ==========================================================
    QRhiTexture *surfaceTexture = nullptr;
    // Percorso dell'immagine dell'utente in surfaceTexture (loadTextureFromFile);
    // vuoto se non ce n'e'. NON basta guardare surfaceTexture != nullptr:
    // MainWindow::generateTexture() ci mette anche la scacchiera di default,
    // disegnata su CPU, che e' un fallback e non un'immagine. Non vuoto governa
    // u_noImage, cioe' se gli script che campionano iChannel0 cadono sulla
    // scacchiera procedurale (colori vivi da u_col1/u_col2) o leggono la
    // texture. Era un bool: il percorso dice anche QUALE immagine e' a schermo
    // (vedi surfaceImagePath).
    QString surfaceImagePath;
    // IMMAGINI PROPRIE DELLE FASCE (multi-mesh, ambito Mesh). L'immagine di una
    // fascia e' quella nominata dal tag //IMG: nel suo script (textureCode),
    // come per la texture di superficie. Ogni fascia e' gia' una draw call col
    // suo blocco UBO: per darle un'immagine sua basta legarle, allo slot 1, la
    // sua texture al posto di quella della superficie -- stesso layout, nessun
    // campo nuovo nel blocco uniforme, nessuna pipeline in piu'.
    // Una texture per PERCORSO: la stessa immagine su piu' fasce si carica una
    // volta sola. Si creano e si distruggono nel frame (syncPartImages).
    struct PartImage {
        QRhiTexture *tex = nullptr;
        QRhiShaderResourceBindings *srb = nullptr;
        bool failed = false;   // file illeggibile: non si riprova a ogni frame
    };
    QHash<QString, PartImage> partImages;
    QImage pendingSurfaceImage;
    bool surfaceTextureNeedsUpload = false;
    // Richiesta di scarico della texture di superficie dalla GPU: la distruzione
    // dell'oggetto RHI va fatta DENTRO il render loop (non sul thread GUI), come
    // per l'upload. Senza questo, una texture caricata resta residente e ricompare
    // stantia cambiando superficie o riaccendendo il checkbox.
    bool surfaceTextureNeedsClear = false;
    QString customFragmentCode;
    QString textureCode;
    QString displacementCode;

    // ==========================================================
    // TRASFORMAZIONE 2D DELLA TEXTURE
    // ==========================================================
    // TRASFORMAZIONE 2D GLOBALE della texture di superficie (ambito "All", e
    // valore ereditato dalle parti che non ne hanno una propria).
    // Vive separata dai tre membri qui sopra perche' quelli fanno DUE lavori:
    // sono il buffer che il mouse muove in vista 2D, e finivano anche in
    // uboData come stato globale. Manipolando la texture di UNA mesh li si
    // sovrascriveva, e la trasformazione globale -- insieme a quella di ogni
    // fascia che la eredita -- veniva trascinata dietro.
    float globalTexZoom = 1.0f;
    float globalTexRotation = 0.0f;
    QVector2D globalTexPan;

    // ==========================================================
    // POSA E ROTAZIONI (i moti dell'oggetto)
    // ==========================================================
    QMatrix4x4 model;
    // POSIZIONE nella scena: il modello e' traslazione * rotazione, quindi
    // l'oggetto ruota attorno al proprio centro. Zero = come fino alla 1.4.
    QVector3D position;
    // FINESTRA DI COMPARSA (2.0, timeline, primo passo): l'oggetto e' in scena
    // fra windowIn e windowOut secondi dell'orologio di scena (GLWidget::
    // sceneTime). 0 = dall'inizio / fino alla fine. Fuori non si disegna e i
    // suoi moti restano fermi. L'ambiente e' sempre in scena.
    float windowIn = 0.0f;
    float windowOut = 0.0f;
    // OGGETTO FISSO (2.0): parte dell'ambiente a tutti gli effetti pratici. Non
    // si modifica (equazioni, aspetto, posizione, scala, finestra: i dock lo
    // mostrano spento come l'ambiente, applySceneEnvironmentGating; la texture
    // invece resta sua e modificabile, decisione dell'utente), non si toglie, e' sempre in scena e non ha moti propri (al blocco path e GO si
    // fermano e le velocita' si azzerano): si muove solo col mondo, con le
    // rotazioni e i path dell'ambiente. Ai gesti risponde come l'ambiente
    // (GLWidget::gestureTarget, objectZoomActive, dragOrbitsHyperbolicCamera).
    // E' cosi' che una superficie fa da scenario (il toro nella palla di
    // Poincare' dentro cui si costruisce la scena) senza ridare all'ambiente
    // una superficie sua: il disegno e i moti sono quelli di ogni oggetto,
    // cambia solo cosa l'interfaccia lascia toccare. Reversibile dal dock
    // Objects (casella Fixed); nel file della scena la chiave "fixed".
    bool fixed = false;
    // IL RIFERIMENTO DELL'OGGETTO (2.0): 0 = il centro della scena; altrimenti
    // l'indice di un altro oggetto, fisso o MOBILE, e posizione e path di questo
    // oggetto si leggono dal centro di quello, girati come lui, com'e' ORA (path
    // e GO compresi: GLWidget::placementPrefix), con la stessa isometria del suo
    // disegno: la stessa ragione del riferimento del path della camera
    // (GLWidget::cameraPathFrame). Catene ammesse, cicli rifiutati
    // (GLWidget::objectFrameAllowed). Lo tiene a posto GLWidget (removeObject);
    // nel file della scena la chiave "frame" (nome dell'oggetto).
    int frame = 0;
    // I SUOI PATH (SurfaceEngine::compileObjectPath): il 3D e il 4D, alternativi
    // come quelli della camera; pathKind e' quello in uso, l'ultimo avviato.
    // Ognuno ha il suo TEMPO, un orologio dell'oggetto, che avanza mentre
    // l'oggetto e' in scena, il path in uso c'e' e pathRunning (il master lo
    // spegne e lo riaccende); si azzera col RESET (suo o della scena).
    // E la sua VELOCITA', nelle unita' dello slider dei path della camera (un
    // millesimo per tick di 30 ms): a parita' di slider stesso t della camera.
    // Il default da' un t in secondi, come nelle scene che non la scrivono.
    static constexpr int kPathSpeedDefault = 30;
    float pathTime[2] = { 0.0f, 0.0f };
    int pathSpeed[2] = { kPathSpeedDefault, kPathSpeedDefault };
    int pathKind = 0;
    bool pathRunning = true;
    // Il path fermato uscendo da S3 (GLWidget::leaveSphericalObjects), che
    // riparte quando la scena torna in S3 (resumeSphericalObjectPaths). Lo
    // cancella ogni comando sul path (setObjectPathRunning: Departure, master).
    bool pathStoppedLeavingS3 = false;
    // SCALA uniforme dell'oggetto (2.0): modello = traslazione * rotazione *
    // scala. 1 = come fino alla 1.4. La cambiano rotella, pinch, Back/Forward
    // con l'oggetto selezionato (GLWidget::zoomCamera) e il dock Objects.
    float scale = 1.0f;
    // LA QUOTA PROPRIA di una Cross Section della scena: quella con cui la Shape
    // e' salvata (T3 Lemniscate: 0.152, dove i due anelli si toccano; a 0 sono
    // due tori separati). Si somma a quella della scena (P+/P-,
    // GLWidget::m_crossSectionP), che parte da 0 e le muove tutte insieme. Non in
    // S3: li' la quota sposta la forma sulla sfera, e quella della fetta piana
    // non c'entra. 0 sulla superficie sola e sull'ambiente.
    float sectionP = 0.0f;
    QQuaternion rotationQuat;
    // true se l'utente ha ruotato la superficie a mano (mouse/touch) dopo l'ultima
    // rotazione "di default" (setRotationQuat). Governa neutralizeDefaultRotationForPath.
    bool userRotatedManually = false;
    float nutation = 0, precession = 0, spin = 0;
    float omega = 0, phi = 0, psi = 0;
    float nutationSpeed = 0, precessionSpeed = 0, spinSpeed = 0;
    float omegaSpeed = 0, phiSpeed = 0, psiSpeed = 0;
    // Il GO dell'oggetto: le sue rotazioni avanzano (alle velocita' qui sopra)
    // a ogni tick di rotationTimer, che gira finche' almeno un oggetto ruota.
    bool rotating = false;

    // ==========================================================
    // OROLOGI (geometria e texture; lo sfondo e' della vista)
    // ==========================================================
    // Ciascuno E' il tempo che il suo modulo mostra (piu' kClockOrigin), e lo
    // avanza solo GLWidget::advanceClocksBy (vedi il commento a m_timeBg).
    bool surfaceAnimating = false;
    bool surfaceClockHeld = false;   // fermo solo per la durata di un menu (GLWidget::holdObjectMotion)
    float timeGeom = 0.0f;
    float timeTex = 0.0f;
    bool texAnimating = false;

    // ==========================================================
    // RISORSE QRHI DELLA SUPERFICIE
    // ==========================================================
    QRhiBuffer *vbo = nullptr;
    QRhiBuffer *ibo = nullptr;
    QRhiBuffer *ubo = nullptr;
    QRhiShaderResourceBindings *bindings = nullptr;
    QRhiBuffer *wireframeIbo = nullptr;
    // Bordo: buffer a parte, riempiti insieme alla mesh (vedi
    // SurfaceEngine::generateBorder).
    QRhiBuffer *borderVbo = nullptr;
    QRhiBuffer *borderIbo = nullptr;
    QRhiBuffer *borderWireIbo = nullptr;
    bool borderUploaded = false;
    QRhiGraphicsPipeline *wireframePipeline = nullptr;
    // WIREFRAME A STRISCE DI TRIANGOLI, solo per le catture di immagini (vedi
    // GLWidget::prepareWireQuads): un'istanza per segmento (i due estremi, 32
    // byte) e la pipeline che le espande in strisce di spessore e bordo sfumato
    // a piacere. wireQuadSerial = la cattura per cui sono pronti.
    QRhiBuffer *wireQuadVbo = nullptr;
    QRhiGraphicsPipeline *wireQuadPipeline = nullptr;
    QRhiGraphicsPipeline *wireQuadDepthPipeline = nullptr;   // la passata di profondita'
    int wireQuadSerial = -1;
    // I segmenti, e quante copie: una per immagine di S3 (le due immagini da
    // dentro, le due palle nella carta ortogonale), una sola altrove.
    int wireQuadSegments = 0;
    int wireQuadImages = 1;
    std::vector<unsigned int> wireframeIndices;
    bool wireframeNeedsUpdate = true;
    int wireframeIndexCount = 0;
    // Un intervallo per parte di mesh: il wireframe condivide il VBO della
    // superficie (indici assoluti) ma gli uniform del dominio sono per-parte.
    std::vector<WireframeRange> wireframeRanges;
    QRhiGraphicsPipeline *pipelineOpaque = nullptr;
    QRhiGraphicsPipeline *pipelineTranspBack = nullptr;
    QRhiGraphicsPipeline *pipelineTranspFront = nullptr;
    // DEPTH PEELING (vedi GLWidget::renderPeelLayers): variante del fragment con
    // PEEL, costruita al primo uso (peelFsSource e' il sorgente da compilare,
    // peelPipelineGen dice per quale generazione di shader e' stata fatta).
    QRhiGraphicsPipeline *pipelinePeel = nullptr;
    QString peelFsSource;
    QShader peelVs;
    QString volumeVsSource;        // il vertex, per gli attraversamenti del volume (glwidget_volume.cpp)
    int peelSourceGen = 0;
    int peelBuiltGen = -1;
    // BORDO: pipeline proprie, opaca e a linee, con lo stato di pipelineOpaque
    // e wireframePipeline ma col fragment del bordo (HAS_BORDER): solo lui
    // contiene il discard dei tratti coperti. Nel fragment della superficie un
    // discard, anche mai eseguito, spegne lo scarto anticipato dei frammenti
    // nascosti sulle GPU a tessere (HSR di Apple, FPK di Mali, LRZ di Adreno):
    // gli strati opachi coperti si colorano lo stesso. Nulle col bordo spento;
    // se il loro fragment non compila, il bordo si disegna con le pipeline della
    // superficie, senza il taglio dei tratti coperti.
    QRhiGraphicsPipeline *borderPipelineOpaque = nullptr;
    QRhiGraphicsPipeline *borderPipelineWire = nullptr;

    // ==========================================================
    // MULTI-MESH: UBO AD ARRAY + DYNAMIC OFFSET (vedi GLWidget)
    // ==========================================================
    // uboBlockStride e' allineato con QRhi::ubufAlignment(): NON e'
    // sizeof(UboData) (su Metal/Vulkan l'allineamento minimo puo' essere 256).
    quint32 uboBlockStride = 0;
    int uboBlockCapacity = 0;   // quante parti entrano nel buffer attuale
    // Binding con dynamic offset per la superficie multi-parte. Restano separati
    // da bindings: quello serve ai percorsi che disegnano a offset 0 (sfondo
    // flat, ray marching) e non deve cambiare comportamento.
    QRhiShaderResourceBindings *bindingsDyn = nullptr;
    QRhiTexture *bindingsDynTexture = nullptr;  // texture con cui e' stato creato

    // ==========================================================
    // TUBI: SEZIONE TRASPORTATA (vedi GLWidget::createTubeFrameResources)
    // ==========================================================
    QRhiTexture *tubeFrameTex = nullptr;
    QRhiSampler *tubeFrameSampler = nullptr;
    // Lavoro del compute e stato fra un frame e l'altro: per ogni anello
    // tangente, direzione locale e sezione mostrata al frame prima; per ogni
    // tubo partenza e angolo di chiusura; in coda i campioni fitti di ogni
    // tubo (tangente e svolta cumulata). Lo stato si azzera quando
    // la pipeline viene rifatta (curva nuova) o cambiano tubi e anelli
    // (tubeFrameLayout): tubeFrameStateReset, consumato al frame dopo.
    QRhiBuffer *tubeFrameWork = nullptr;
    bool tubeFrameStateReset = true;
    quint64 tubeFrameLayout = 0;
    // Passo dell'ultimo frame, da advanceClocksBy (live o REC): da qui lo
    // smorzamento degli scatti della sezione (u_tubeFrameBlend).
    float tubeFrameDt = 0.0f;
    QRhiShaderResourceBindings *tubeFrameSrb = nullptr;
    QRhiComputePipeline *tubeFramePipeline = nullptr;

    // ==========================================================
    // BORDO: LATI DELLA MESH CUSTOM (vedi GLWidget::setBorderEdges)
    // ==========================================================
    QRhiTexture *borderEdgeTex = nullptr;
    QRhiSampler *borderEdgeSampler = nullptr;
    std::vector<float> borderEdgeData;   // larghezza borderEdgeWidth, kBorderEdgeRows righe
    int borderEdgeWidth = 0;
    bool borderEdgeDirty = false;

    // ==========================================================
    // BORDO: LATI COPERTI (vedi GLWidget::buildSharedEdgePipeline)
    // ==========================================================
    QRhiTexture *sharedEdgeTex = nullptr;
    QRhiSampler *sharedEdgeSampler = nullptr;
    QRhiBuffer *sharedEdgeParts = nullptr;
    QRhiBuffer *sharedEdgeSamples = nullptr;
    QRhiBuffer *sharedEdgeTiles = nullptr;
    // I flag grezzi della terza passata, uno per campione dei lati: la quarta
    // li ripulisce (tratti corti) e scrive sharedEdgeTex.
    QRhiBuffer *sharedEdgeRaw = nullptr;
    std::vector<QVector4D> sharedEdgeTable;   // l'ultima tabella caricata
    QByteArray sharedEdgeKey;                 // la geometria dell'ultima passata
    QRhiShaderResourceBindings *sharedEdgeSrb = nullptr;
    QRhiComputePipeline *sharedEdgePipeline = nullptr;
    // Il vertex da cui costruire il compute (vuoto se non si puo': tubo, mesh
    // custom, bordo spento) e se va ancora costruito.
    QString sharedEdgeSource;
    bool sharedEdgeSourceDirty = false;
    // Solo per gli scenari: spegne la passata, per confrontare col test del vertex.
    bool sharedEdgesOff = false;
    // Solo per gli scenari (border-audit): nel prossimo frame con la passata
    // attiva si rileggono dalla GPU i flag dei lati coperti (RGBA8,
    // kSharedEdgeSamples + 1 colonne, riga = mesh * 4 + lato) e i campioni
    // delle parti (kSharedEdgePartVec4 vec4 per parte). Ogni lettura finita
    // incrementa sharedEdgeReadbacks.
    bool sharedEdgeReadbackRequested = false;
    QRhiReadbackResult sharedEdgeFlagsResult;
    QRhiReadbackResult sharedEdgeSamplesResult;
    int sharedEdgeReadbacks = 0;

    // La sonda degli urti della guida libera (drivecollision.h), e il
    // vertex da cui nasce: quello della superficie senza il bordo (anche per i
    // tubi e le mesh custom, a differenza di sharedEdgeSource).
    std::shared_ptr<DriveProbe> driveProbe;
    QString driveVertexSource;

    // IL VOLUME DENTRO L'OGGETTO (glwidget_volume.cpp; scelta dell'utente,
    // 2026-12-11): gas fissato all'oggetto, solo dove l'oggetto ha un dentro.
    // Lo stato (codice, colori, Scale, Density, il suo orologio) e le risorse
    // dei suoi programmi; l'ambiente usa il volume della scena (GLWidget::m_vol).
    struct Volume {
        bool enabled = false;
        bool failed = false;           // il codice o il campo non compilano: spento finche' non cambiano
        bool animating = false;
        float time = 0.0f;             // il suo orologio (advanceObjectClocksBy)
        float density = 1.0f;
        float scale = 1.0f;
        QString code;
        QString error;
        QVector3D col1 { 1.0f, 0.62f, 0.35f };
        QVector3D col2 { 0.35f, 0.23f, 0.6f };
        QRhiComputePipeline *range = nullptr;       // cerca la profondita' dell'interno
        QRhiComputePipeline *medium = nullptr;      // la griglia del gas
        QRhiGraphicsPipeline *compose = nullptr;    // il gas (e le stelle) per pixel
        // Cio' che e' di un'IMMAGINE dell'oggetto. Una sola, e due in S3 da dentro:
        // quella diretta e quella della luce che fa l'altro arco del cerchio massimo
        // (GLWidget::volumeImageCount). Ciascuna ha il suo tratto di raggio, la sua
        // griglia stretta e il suo posto nella lista degli interni.
        struct Image {
            QRhiBuffer *ubo = nullptr;
            QRhiBuffer *rangeBuf = nullptr;   // la profondita' dell'interno, prima e ultima
            QRhiShaderResourceBindings *rangeSrb = nullptr;
            QRhiShaderResourceBindings *mediumSrb = nullptr;
            QRhiShaderResourceBindings *composeSrb = nullptr;
            QRhiShaderResourceBindings *holesSrb = nullptr;
            int holeSlot = -1;   // il posto nella lista in questo fotogramma (-1 = nessuno)
            int holeBase = 0;
            int holeLayers = 0;
        };
        Image images[2];
        int imageCount = 1;            // quante ne hanno le risorse
        QString builtFor;              // il codice e il campo da cui sono nati i programmi
        bool ready = false;
        // L'interno tolto al gas della scena (GLWidget::ensureObjectHoles): il
        // programma.
        QRhiComputePipeline *holes = nullptr;
        bool holesFailed = false;
        // Una superficie parametrica: la passata che scrive gli attraversamenti.
        QRhiGraphicsPipeline *crossings = nullptr;
        QRhiShaderResourceBindings *crossingsSrb = nullptr;
        QRhiComputePipeline *clear = nullptr;
        QRhiShaderResourceBindings *clearSrb = nullptr;
        // In S3 anche la mappa dell'interno (kMeshMap): la stessa passata nelle
        // coordinate dell'oggetto, in un buffer suo.
        QRhiGraphicsPipeline *map = nullptr;
        QRhiShaderResourceBindings *mapSrb = nullptr;
        QRhiShaderResourceBindings *mapClearSrb = nullptr;
    };
    Volume volume;

    // IL DENTRO DI UN'IMPLICITA E' CHIUSO? (GLWidget::runVolumeInsideProbe). In
    // un puntatore condiviso: la lettura asincrona lo tiene vivo anche se
    // l'oggetto sparisce prima che arrivi.
    struct VolumeInside {
        // ClosedInverted: l'interno e' la parte POSITIVA del campo (un meno
        // davanti all'equazione: Chain, Filament Cube).
        enum State { Unknown, Closed, ClosedInverted, Open };
        State state = Unknown;         // l'ultima risposta: vale finche' non arriva la prossima
        bool wasClosed = false;        // con questa equazione si e' gia' vista chiusa
        bool closed() const { return state == Closed || state == ClosedInverted; }
        int gen = -1;                  // la pipeline del marcher da cui nasce (implicitPipelineGen)
        bool failed = false;           // non compila: il dentro si prende per chiuso
        bool reading = false;
        bool usesTime = false;         // cosa legge il campo (GLWidget::implicitCodeReads*)
        bool usesTexture = false;
        QByteArray key;                // gli ingressi dell'ultima risposta chiesta
        QRhiBuffer *buffer = nullptr;
        QRhiShaderResourceBindings *srb = nullptr;
        QRhiComputePipeline *pipeline = nullptr;
        QRhiReadbackResult result;
    };
    std::shared_ptr<VolumeInside> volumeInside;
    // UNA SUPERFICIE PARAMETRICA CHE SI COPRE DUE VOLTE (GLWidget::readMeshPairs): quanto e'
    // profonda nella vista, e se le sue pareti sono doppie. In un puntatore condiviso,
    // come sopra.
    struct VolumePairs {
        float extent = 0.0f;
        bool doubled = false;
        float share = 0.0f;      // in quanti pixel le pareti sono a coppie (0..1)
        bool reading = false;
        QRhiReadbackResult result;
    };
    std::shared_ptr<VolumePairs> volumePairs;
    // Di una superficie parametrica: l'ultimo detto al dock (GLWidget::volumeInsideState).
    VolumeInside::State volumeMeshState = VolumeInside::Unknown;

    // ==========================================================
    // BORDO: SONDA (vedi GLWidget::borderAvailability)
    // ==========================================================
    // SONDA (vedi borderAvailability), a bordo spento e acceso: la geometria
    // (tabella delle parti, costanti, vincoli; il tempo no) dell'ultima sonda,
    // quella in attesa che si fermi (borderProbeTimer: caricamento, slider
    // trascinato) e, a timer scaduto, il via per il prossimo frame. La lettura
    // dei flag e' asincrona: finishBorderProbe la scarta se nel frattempo il
    // vertex e' cambiato (borderProbeSerial).
    QByteArray borderProbeKey;
    QByteArray borderProbePending;
    QTimer *borderProbeTimer = nullptr;
    bool borderProbeArmed = false;
    bool borderProbeReading = false;
    int borderProbeSerial = 0;
    int borderProbeReadSerial = 0;
    std::vector<int> borderProbeMeshes;   // indice di mesh di ogni parte, alla lettura
    // Su una superficie animata la sonda guarda piu' istanti di t in un colpo
    // solo (vedi render): letture e arrivi.
    static constexpr int kBorderProbeInstants = 8;
    static constexpr float kBorderProbeStep = 0.83f;   // passo in t, non una frazione tonda di pi
    QRhiReadbackResult borderProbeResults[kBorderProbeInstants];
    int borderProbeInstantsRead = 1;
    int borderProbeArrived = 0;
    // Superficie animata che si apre in qualche istante ma ora e' chiusa: si
    // guarda l'istante corrente ogni kBorderProbeWatchMs finche' non si apre,
    // poi Border resta acceso (scelta dell'utente, 10-17).
    static constexpr int kBorderProbeWatchMs = 250;
    bool borderProbeWatch = false;
    QElapsedTimer borderProbeWatchClock;
    BorderAvailability borderAvailability = BorderAvailability::Unknown;

    // ==========================================================
    // RAY MARCHING
    // ==========================================================
    QRhiGraphicsPipeline *pipelineImplicit = nullptr;
    // La stessa pipeline SENZA scrittura della profondita', per il ray marching
    // trasparente (vedi implicitPipelineFor): costruita al primo uso dagli
    // shader di pipelineImplicit, e rifatta quando questa cambia
    // (implicitPipelineGen e' la generazione da cui viene).
    QRhiGraphicsPipeline *pipelineImplicitSeeThrough = nullptr;
    QShader implicitVs, implicitFs;
    // Ingombro approssimato del ray marching a equazione (sfera: centro e raggio
    // nello spazio dell'oggetto), misurato sul campo al commit dell'equazione
    // (detectImplicitConditioning). Serve all'ordine dei trasparenti; vale solo
    // se boundKnown (uno script GLSL non si valuta sulla CPU).
    QVector3D boundCenter;
    float boundRadius = 0.0f;
    bool boundKnown = false;
    int implicitPipelineGen = 0;
    int seeThroughGen = -1;
    // Le due parti del disegno diviso (GLWidget::implicitSplitPipelines).
    QRhiGraphicsPipeline *pipelineSplitFront = nullptr;
    QRhiGraphicsPipeline *pipelineSplitRest = nullptr;
    int splitGen = -1;
    QRhiShaderResourceBindings *bindingsImplicit = nullptr;

};

#endif // SURFACEOBJECT_H
