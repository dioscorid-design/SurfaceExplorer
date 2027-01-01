#ifndef GLWIDGET_H
#define GLWIDGET_H

#include "surfaceengine.h"
#include "geometrybuilder.h"   // WireframeRange (intervalli per parte di mesh)
#include "surfaceobject.h"     // i dati di un oggetto della scena
#include "curvedspace.h"      // la camera delle scene in H3 e in S3

#include <QWidget>
#include <QRhiWidget>
#include <private/qrhi_p.h>
#include <rhi/qshader.h>
#include <rhi/qshaderbaker.h>
#include <QTimer>
#include <algorithm>
#include <memory>
#include <limits>
#include <functional>
#include <optional>
#include <QMatrix4x4>
#include <QMouseEvent>
#include <QElapsedTimer>
#include <QQuaternion>
#include <QHash>
#include <QPointer>

class InputHandler;
struct DriveControls;
struct DriveProbe;
struct DrivePlacedCollider;
struct DriveCollider;
class Gamepad;
class SurfaceEngine;

struct UboData {
    float mvpMatrix[16];
    float mvMatrix[16];
    float mMatrix[16];
    QVector4D dummyZero;
    QVector4D observerPos;
    QVector4D cameraPos4D;
    QVector4D mathParams;
    QVector4D mathParams2;
    QVector3D color;
    float alpha;
    QVector3D col1;
    float lightIntensity;
    QVector3D col2;
    float zoom;
    QVector2D center;
    float rotation;
    float omega;
    float phi;
    float psi;
    float time;
    int projMode;
    int lightingMode;
    int renderMode;
    int isFlat;
    int useTexture;
    int useSpecular;
    float u_min;
    float u_max;
    float v_min;
    float v_max;
    int hasExplicitW;
    int u_raySteps;
    float x_min;
    float x_max;
    float y_min;
    float y_max;
    float z_min;
    float z_max;
    // MULTI-MESH: indice della parte in corso di disegno, esposto allo script
    // come u_meshIndex per distinguere il ramo (es. quale toro di Clifford).
    // E' float e non int per essere usabile direttamente nelle espressioni dello
    // script senza conversioni. Vale 0 per le superfici a mesh singola.
    float u_meshIndex;
    // 1 = nessuna immagine caricata nello slot sampler (c'e' solo la texture
    // "tappabuchi"). Gli script che campionano iChannel0 -- gli "Animated
    // Images" -- usano questo flag per cadere su una SCACCHIERA PROCEDURALE
    // mix(u_col1,u_col2) invece dei pixel del fallback: cosi' i picker Color1/2
    // agiscono davvero. Con un'immagine caricata vale 0 e non cambia nulla.
    // Occupa il primo slot dell'ex _pad0 (la coda di riserva), quindi il blocco
    // non cresce e gli offset precedenti restano tutti invariati.
    int u_noImage;
    // LUCE DI RIEMPIMENTO dall'osservatore (headlight), 0 = spenta.
    // Le due luci principali sono quasi opposte fra loro (dot = -0.79) e lasciano
    // scoperto un anello di direzioni perpendicolari a entrambe: misurato, il
    // 17.4% delle facce viste DI FRONTE non riceve luce diffusa e resta col solo
    // ambiente. Si nota lungo i path, dove la camera entra in tubi e cavita' e
    // quelle pareti restano nere -- e lo slider Light non le salva, perche'
    // MOLTIPLICA la luce totale (tre volte quasi-zero resta quasi-zero).
    // Regolabile dall'utente invece che fissa: ogni riempimento SEMPRE attivo
    // che abbiamo provato (two-sided, headlight fissa, luci ancorate al mondo)
    // migliorava i path peggiorando le superfici ferme. A 0 lo shader somma un
    // termine nullo, quindi il default e' identico al comportamento storico e
    // paga solo chi decide di accenderla.
    // Occupa il secondo slot dell'ex _pad0: il blocco non cresce e nessun offset
    // si sposta.
    float u_fillLight;
    // SPESSORE DEL GUSCIO (modalita' Shell), in unita' di scena. 0.005 = il
    // valore storico della sfera unitaria. Era una costante nello shader: da
    // quando il campo e' normalizzato col gradiente lo spessore e' una LUNGHEZZA
    // VERA e non dipende piu' da come e' scritta l'equazione -- corretto, ma
    // prima valeva 0.01/|grad| e le superfici con un fattore di scala davanti
    // (es. A*(...) con A=0.1) avevano gusci 20-50 volte piu' spessi (misurato:
    // Ding Dong 0.23, Steiner 0.47). Con una costante unica quelle superfici si
    // presentano assottigliate. E' quindi un parametro della SCENA, regolabile e
    // salvato nei preset. Occupa l'ultimo slot di riserva di _pad0.
    float u_shellThickness;
    // La coda di riserva (_pad0) e' ESAURITA: i suoi due slot sono diventati
    // u_fillLight e u_shellThickness. Un campo nuovo fara' quindi CRESCERE il
    // blocco -- va aggiunto in coda (std140 non consente di saltare campi, e un
    // inserimento intermedio sposta tutti gli offset successivi) e dichiarato in
    // ENTRAMBI gli shader parametrici, vedi CLAUDE.md.
    // Gli offset di questa struct combaciano con il blocco SceneUBO degli shader:
    // verificato che u_min=372, z_max=416, u_meshIndex=420.
    // Lo spazio fra i blocchi NON e' sizeof(UboData): il passo e' uboBlockStride,
    // ricavato da QRhi::ubufAlignment() (256 su Metal/Vulkan), quindi ogni blocco
    // e' comunque allineato come richiede l'API.

    // MARCHER DEL RAY MARCHING: 0 = sphere tracing storico, 1 = ibrido (avvicina
    // con lo sphere tracing, poi localizza la superficie col cambio di segno).
    // L'ibrido elimina le "saldature" (falsi hit nel vuoto dal clamp del
    // gradiente) sulle equazioni di grado alto -- indispensabile sul T^3 del
    // Cross Section, dove il 22% degli hit era falso -- ma introduce difetti sui
    // bordi di alcune superfici 3D, quindi la scelta resta dell'utente (radio
    // nel dock Ray Marching) e si salva nel preset.
    //
    // PRIMO CAMPO OLTRE LA FINE DEL BLOCCO STORICO: la riserva _pad0 era
    // esaurita, quindi il blocco CRESCE. Va in coda (std140 non consente di
    // saltare campi) e dichiarato in ENTRAMBI gli shader parametrici -- Adreno
    // rifiuta il link se un solo stage lo dichiara e su Android si vede schermo
    // vuoto senza alcun errore. Vedi CLAUDE.md.
    float u_marcherMode;
    // RAGGIO DEL TUBO (sotto-tab Tubes del parametrico): lo spessore scelto
    // con campo e slider. Uniforme e non costante nello shader, cosi' lo slider
    // agisce senza ricompilare. Occupa il primo slot della riserva _pad1: il
    // blocco non cresce. Dichiarato in ENTRAMBI gli shader parametrici (regola
    // Adreno, vedi CLAUDE.md); lo usa solo il vertex.
    float u_tubeRadius;
    // RAGGIO DEL BORDO (Border Thickness nel dock Renderer), in unita' di
    // scena; 0 = nessun bordo. Uniforme, cosi' lo slider agisce senza
    // ricompilare (si ricompila solo passando da 0 a un valore e viceversa:
    // il codice del bordo esiste solo con HAS_BORDER). Secondo slot della
    // riserva _pad1: il blocco non cresce. Dichiarato in ENTRAMBI gli shader
    // parametrici (regola Adreno, vedi CLAUDE.md); lo usa solo il vertex.
    float u_borderRadius;
    // 1 nei blocchi del BORDO, 0 altrove: il fragment ci sceglie la texture del
    // bordo (getCustomColor_border) e salta il cutout. Non si puo' usare
    // u_meshIndex: nel bordo vale l'indice della parte, che il vertex passa
    // agli script per costruire la geometria. Ultimo slot di _pad1; da qui il
    // blocco cresce di una riga (464 byte). Dichiarato in ENTRAMBI gli shader
    // parametrici (regola Adreno, vedi CLAUDE.md).
    int u_isBorder;
    // DIREZIONE DI RIFERIMENTO DELLA SEZIONE DEL TUBO (sotto-tab Tubes), per
    // parte: ogni tubo di uno script multi-mesh ha la sua, scelta al Run
    // campionando la sua curva. Nel blocco della parte e non come costante
    // nello shader, cosi' cambiare i tubi non ricompila. Occupano i tre posti
    // della riserva _pad2: il blocco non cresce (464 byte). Dichiarati in
    // ENTRAMBI gli shader parametrici (regola Adreno, vedi CLAUDE.md); li usa
    // solo il vertex.
    float u_tubeRefX;
    float u_tubeRefY;
    float u_tubeRefZ;
    // NUMERO DI COPIE della superficie o della curva (campo Meshes del
    // pannello Multi Mesh, o sezioni //MESH_BEGIN): le equazioni e gli script
    // lo leggono come `meshes`, accanto all'indice `mesh`. Uniforme, cosi'
    // non serve ricompilare quando cambia. In coda: il blocco cresce di una
    // riga (480 byte). Dichiarato in ENTRAMBI gli shader parametrici (regola
    // Adreno, vedi CLAUDE.md); lo usa solo il vertex.
    float u_meshCount;
    // SEZIONE TRASPORTATA DEI TUBI (vedi buildTubeFramePipeline): anelli della
    // parte (numU + 1) e 1 se la passata compute ha scritto per lei anelli e
    // sezione in tubeFrameTex. Occupano due posti della
    // riserva _pad3: il blocco non cresce (480 byte). Dichiarati in ENTRAMBI
    // gli shader parametrici (regola Adreno, vedi CLAUDE.md); li usano il
    // vertex e il compute.
    float u_tubeRings;
    float u_tubeFramesOn;
    // Quanto ogni anello si avvicina, in questo frame, alla sezione calcolata
    // (smorzamento degli scatti, vedi buildTubeFramePipeline): dal passo del
    // frame, quindi uguale a schermo e nel video. Ultimo posto della riserva:
    // il blocco resta di 480 byte.
    float u_tubeFrameBlend;
    // 1 nei blocchi del BORDO quando la passata dei LATI IN COMUNE (vedi
    // buildSharedEdgePipeline) ha scritto in questo frame quali lati di ogni
    // parte combaciano con un lato di un'altra: il vertex non li disegna.
    // In coda: il blocco cresce di una riga (496 byte, _pad4). Dichiarato in
    // ENTRAMBI gli shader parametrici (regola Adreno, vedi CLAUDE.md); lo usa
    // solo il vertex.
    float u_sharedEdgesOn;
    // TEXTURE GLOBALE: 1 nei blocchi delle parti di una multimesh in ambito
    // All (la texture e' una sola su tutta la figura, triplanare: vedi
    // surfaceTextureColor in surface.frag). Primo posto di _pad4: il blocco
    // resta di 496 byte. Dichiarato in ENTRAMBI gli shader parametrici (regola
    // Adreno, vedi CLAUDE.md); lo usa solo il fragment.
    float u_globalTexture;
    // WIREFRAME A STRISCE DI TRIANGOLI (HAS_WIRE_QUAD, solo nelle catture di
    // immagini): meta' spessore della linea e dimensione dell'immagine, in pixel.
    // Il blocco cresce di una riga (512 byte). Dichiarati in ENTRAMBI gli shader
    // parametrici (regola Adreno, vedi CLAUDE.md); li usa solo il vertex.
    float u_wireHalfWidth;
    float u_wireViewW;
    float u_wireViewH;
    // LA FASCIA DI UNA CATTURA PIU' LARGA DELLA VISTA (m_captureVerticalScale,
    // 1 a schermo): la parte dell'altezza della vista che l'immagine mostra. La
    // legge il ray marching in stereografica, che costruisce i raggi da se' e
    // non dalla proiezione (raymarch_template.txt). Primo posto di _pad4: il
    // blocco resta di 512 byte. Dichiarato in ENTRAMBI gli shader parametrici
    // (regola Adreno, vedi CLAUDE.md), che non lo usano.
    float u_captureVerticalScale;
    // DOVE COMINCIA LA MARCIA DEL RAY MARCHING, in unita' del modello lungo il
    // raggio: piu' vicino alla camera la superficie non si cerca e non si
    // disegna. Fuori dalla guida libera e' il valore storico 0.3
    // (GLWidget::kRayMarchNear); la guida libera, che porta la camera
    // vicino alle superfici, e il Panorama lo accorciano. Uniform, cosi' il cambio non
    // ricompila. Secondo posto di _pad4: il blocco resta di 512 byte.
    // Dichiarato in ENTRAMBI gli shader parametrici (regola Adreno, vedi
    // CLAUDE.md), che non lo usano.
    float u_rayNear;
    // LA LUCE DELL'OGGETTO (selettore Lighting del Renderer): 0 = Front, quella
    // delle parametriche (frontale, 0.3 + 0.7 |cos|); 1 = Side, quella storica
    // del ray marching (due luci laterali e ambiente). In H3 e in S3 sempre 0.
    // Ultimo posto di _pad4: il blocco resta di 528 byte, nessun offset si
    // sposta. Dichiarato in ENTRAMBI gli shader parametrici (regola Adreno,
    // vedi CLAUDE.md) e nel ray marching; lo usano i due fragment.
    float u_lightStyle;
    // LA NEBBIA DELLA SCENA S3 (surface.frag, sphericalFog): rgb = il colore,
    // quello di fondo della scena (m_bgColor); a = la densita' per raggio di
    // curvatura lungo il raggio di luce (0 = niente nebbia). Fuori da S3 vale
    // zero. In coda: il blocco cresce di una riga (528 byte; std140 allinea il
    // vec4 a 512, oltre _pad4). Dichiarato in ENTRAMBI gli shader parametrici
    // (regola Adreno, vedi CLAUDE.md); lo usa solo il fragment.
    QVector4D u_fog;
};

class GLWidget : public QRhiWidget
{
    Q_OBJECT
    friend class ClockTest;   // legge il tempo arrivato allo shader (m_uboData)
    friend class ScenarioTest;   // confronta i sorgenti degli shader (ordine dei load)

public:
    explicit GLWidget(QWidget *parent = nullptr);
    ~GLWidget();

    // Dove comincia la marcia del ray marching fuori dalla guida libera, in
    // unita' del modello (UboData::u_rayNear): il valore storico.
    static constexpr float kRayMarchNear = 0.3f;

    QRhi* getRhi() { return rhi(); }
    // La mesh e' gia' fatta di posizioni (flusso geodetico), non da parti.
    bool isCustomMesh() const { return m_obj->isCustomMesh; }

    // ==========================================================
    // ENUMS & CONSTANTS
    // ==========================================================
    static const int Ortho4D = 0;
    static const int Perspective4D = 1;
    static const int PerspectiveWide4D = 2;
    // PANORAMA 360 (panoramaShaderCode): non e' un valore di projectionMode -- il terzo
    // posto del tasto resta 2, e cosi' si salva -- ma quello che gli shader
    // ricevono in u_projMode quando il terzo posto e' il Panorama (panoramaView).
    static const int PanoramaShaderMode = 3;

    enum MoveDir {
        MoveForward, MoveBack, MoveLeft, MoveRight,
        MoveUp, MoveDown,
        RollLeft, RollRight,
        ObsMoveXPos, ObsMoveXNeg,
        ObsMoveYPos, ObsMoveYNeg,
        ObsMoveZPos, ObsMoveZNeg,
        ObsMovePPos, ObsMovePNeg,
        RotOmegaPos, RotOmegaNeg,
        RotPhiPos,   RotPhiNeg,
        RotPsiPos,   RotPsiNeg
    };


    // ==========================================================
    // OGGETTI DELLA SCENA (2.0)
    // ==========================================================
    // L'oggetto 0 e' l'ambiente; i comandi agiscono sul selezionato.
    int objectCount() const { return int(m_objects.size()); }
    int selectedObject() const;
    // Aggiunge un oggetto coi valori di partenza (le risorse GPU al suo primo
    // frame) e ne ritorna l'indice; non lo seleziona.
    int addObject();
    void selectObject(int index);
    // Toglie un oggetto, mai l'ultimo rimasto; se era il selezionato si torna
    // all'ambiente. Le risorse GPU si liberano qualche frame dopo.
    void removeObject(int index);
    // Posizione dell'oggetto selezionato nella scena.
    void setObjectPosition(const QVector3D &p);
    QVector3D objectPosition() const { return m_obj->position; }
    // ZOOM SUL SINGOLO OGGETTO (decisione dell'utente, 2026-10-21): in una scena,
    // con un oggetto selezionato (non l'ambiente), rotella, pinch e tasti
    // Back/Forward ne cambiano la scala invece di muovere la camera; con
    // l'ambiente selezionato muovono la camera come sempre. Il FOV resta della
    // camera. Anche con un path in corsa: la scala non e' la camera.
    // Alla stessa condizione gli altri tasti del dock 3D (Up, Down, Left, Right,
    // Roll) spostano e girano l'oggetto (virtualMove).
    // Un oggetto FISSO (SurfaceObject::fixed) no: come sull'ambiente.
    bool objectZoomActive() const {
        return m_objects.size() > 1 && m_obj != m_objects.front().get() && !m_obj->fixed;
    }
    // LO SPOSTAMENTO COL MOUSE (tasto destro, InputHandler) E COL TOCCO (due
    // dita, il loro punto medio; richieste dell'utente, 2026-11-20): accanto
    // ai tasti del dock 3D e ai campi X Y Z
    // del dock Objects, alle stesse condizioni dei tasti (anche a path in
    // corsa). Non durante il REC, come la traiettoria del path: il loop legge
    // gli eventi ogni 5 fotogrammi e il gesto entrerebbe nel video a scatti.
    bool objectDragActive() const { return objectZoomActive() && !m_isRecording; }
    // Il centro dell'oggetto selezionato va dove va il puntatore, (dx, dy)
    // pixel della vista, alla stessa profondita'. Falso se non si sposta
    // (dietro la camera, oltre l'infinito di H3).
    bool dragObjectOnScreen(float dx, float dy);
    // LO SCORRIMENTO DELLA SCENA COL MOUSE (tasto destro; richiesta dell'utente,
    // 2026-11-22), dove il destro non ha altro da fare: superficie sola,
    // ambiente o oggetto fisso selezionati, path fermo con MOUSE: SCENE. La
    // traiettoria del path (pathReshapeActive) e l'oggetto selezionato
    // (objectDragActive) vengono prima, vedi InputHandler. Non a path in corsa
    // (la camera e' del path) ne' durante il REC (come l'oggetto).
    bool sceneDragActive() const {
        return !m_isFlatView && !objectZoomActive() && !m_pathAnimating && !m_isRecording;
    }
    // La camera scorre di lato e il centro della scena va dove va il puntatore,
    // (dx, dy) pixel della vista. Falso se non si muove (limite della camera di
    // H3, palla di Poincare' finita).
    bool dragSceneOnScreen(float dx, float dy);
    // Il centro della scena (l'origine del mondo) a schermo, in pixel della
    // vista dall'alto a sinistra, come objectScreenPoint. Falso dietro la camera.
    bool sceneCentreScreenPoint(QPointF *pixel) const;
    // Il limite dei campi X Y Z del dock Objects: tasti e mouse non lo passano.
    static constexpr float kObjectPositionLimit = 100.0f;
    void setObjectScale(float s);
    float objectScale() const { return m_obj->scale; }
    // La quota propria della Cross Section selezionata (SurfaceObject::sectionP).
    float objectSectionP() const { return m_obj->sectionP; }
    void setObjectSectionP(float p) { m_obj->sectionP = p; update(); }
    // Di un oggetto qualunque, senza selezionarlo (il limite di zoom in H3).
    float objectScaleAt(int index) const { return m_objects[index]->scale; }
    void setObjectScaleAt(int index, float s) {
        m_objects[index]->scale = std::clamp(s, 0.01f, 100.0f);
        update();
    }

    // IL TEMPO T DELLA SCENA, in secondi: e' il tempo del MOTO DELLA CAMERA
    // DELL'AMBIENTE (decisioni dell'utente, 2026-10-21 e 10-24): il suo path
    // (CameraPaths::advance: tick dal vivo, REC, scorrimento) o le sue
    // rotazioni, esclusive col path (advanceRotationsBy, tick dal vivo e REC).
    // Le rotazioni e i moti degli oggetti no. I reset dei tempi dei path e il
    // RESET dei moti lo riportano a 0. Un oggetto e' in scena dentro la sua
    // finestra (SurfaceObject::windowIn/windowOut): fuori non si disegna e i
    // suoi moti non avanzano.
    float sceneTime() const { return m_sceneTime; }
    void setSceneTime(float t) { m_sceneTime = std::max(0.0f, t); update(); }
    void advanceSceneTime(float dt) { m_sceneTime = std::max(0.0f, m_sceneTime + dt); }
    void setObjectWindow(int index, float in, float out);
    float objectWindowIn(int index) const;
    float objectWindowOut(int index) const;
    bool isObjectOnStage(int index) const;
    // OGGETTO FISSO (SurfaceObject::fixed): al blocco finestra via, GO e path
    // fermi, velocita' a zero; da fisso finestra, GO e path non si accendono.
    // L'ambiente non si blocca (e' gia' l'ambiente).
    bool objectFixed(int index) const;
    void setObjectFixed(int index, bool on);
    bool selectedObjectFixed() const { return m_obj->fixed; }
    // IL RIFERIMENTO DEL PATH 3D DELLA CAMERA (2.0): 0 = il centro della scena,
    // come sempre; altrimenti un oggetto, fisso o MOBILE, e X(t), Y(t), Z(t) si
    // leggono dal suo centro, girati com'e' girato lui (applyCameraPathPose,
    // framePathPose), con la stessa isometria con cui l'oggetto e' disegnato
    // (objectPlacement, hyperbolicObjectPlacement): in H3 la carta esponenziale
    // non e' invariante per traslazione, e un cerchio "c + cerchio" letto dal
    // centro della scena non e' un cerchio attorno a c. Cosi' un cerchio attorno
    // a un toro resta nel suo tubo ovunque il toro sia, anche mentre si muove: il
    // render riporta la camera nel riferimento a ogni fotogramma
    // (refreshFramedCamera). In unita' della scena (la scala dell'oggetto non
    // c'entra). Torna 0 quando l'oggetto se ne va.
    int cameraPathFrame() const { return m_cameraPathFrame; }
    void setCameraPathFrame(int index);
    bool cameraPathFramed() const;
    // La posa di un oggetto come e' disegnato, senza la scala: rotazione della
    // scena, posizione (path compreso), rotazione propria. Euclidea e in H3.
    QMatrix4x4 objectPlacement(int index);
    Space4::Matrix curvedObjectPlacement(int index);
    // USCENDO DA S3: il path di ogni oggetto torna a t = 0 e si ferma, poi
    // l'oggetto va alla posizione equivalente piu' vicina al centro (entro pi
    // raggi). In S3 la posizione si legge lungo la geodetica dal centro, che si
    // richiude dopo 2 pi raggi: numeri grandi (da un file) sono un punto vicino
    // in S3, e uno lontanissimo in 3D e in H3; e un path che in S3 gira su un
    // cerchio massimo, in 3D e in H3 porta lontano.
    void leaveSphericalObjects();
    // TORNANDO IN S3: ripartono i path fermati uscendo, se nessun comando li
    // ha toccati nel frattempo (SurfaceObject::pathStoppedLeavingS3).
    void resumeSphericalObjectPaths();
    H3::Matrix hyperbolicObjectPlacement(int index) { return curvedObjectPlacement(index); }   // il nome di H3
    // IL RIFERIMENTO DI UN OGGETTO (SurfaceObject::frame): un altro oggetto,
    // fisso o mobile, anche con un riferimento suo (catene: la luna attorno alla
    // terra attorno al sole), purche' non si chiuda un ciclo.
    // objectFrameAllowed dice se `frame` puo' esserlo per `index` (0 sempre);
    // setObjectFrame rifiuta il resto e torna false.
    int objectFrame(int index) const;
    bool objectFrameAllowed(int index, int frame) const;
    bool setObjectFrame(int index, int frame);
    // Almeno un oggetto ha una finestra: T conta (master, RESET, barra di stato).
    bool hasTimeline() const;
    // IL PATH DI UN OGGETTO: X(t), Y(t), Z(t) che si sommano alla sua
    // posizione, t = SurfaceObject::pathTime, un orologio SUO (non T): corre
    // col flag pathRunning (Departure e il master lo fermano e lo riavviano), si
    // azzera col RESET. Mai l'ambiente. false = sintassi sbagliata (resta quello
    // di prima). P(t) sposta l'oggetto lungo la quarta coordinata, prima della
    // proiezione 4D -> 3D (prepareObjectUniforms).
    // I path sono due, 3D e 4D (SurfaceEngine::ObjectPathKind), alternativi:
    // chi non dice il tipo parla di quello in uso (objectPathKind).
    bool setObjectPath(int index, int kind, const QString &x, const QString &y, const QString &z,
                       const QString &p);
    QStringList objectPath(int index, int kind) const;
    bool objectHasPath(int index) const;
    bool objectHasPath(int index, int kind) const;
    // Il path che Departure e il master possono avviare: scritto, e l'oggetto
    // non e' fisso (il blocco lo ferma e ne lascia le formule, inerti).
    bool objectPathCanRun(int index) const;
    int objectPathKind(int index) const;
    void setObjectPathKind(int index, int kind);
    int objectPathSpeed(int index, int kind) const;
    void setObjectPathSpeed(int index, int kind, int speed);
    // L'oggetto ha una P(t) applicata: il suo vertex la contiene (HAS_OBJECT_P).
    bool objectHasP(const SurfaceObject &o) const {
        return !isEnvironment(o) && o.engine
               && !o.engine->objectPath(SurfaceEngine::ObjectPath4D).value(3).isEmpty();
    }
    float objectPathTime(int index) const;
    void setObjectPathRunning(int index, bool on);
    bool isObjectPathRunning(int index) const;
    bool isObjectPathRunning(int index, int kind) const;
    bool anyObjectPathRunning() const;
    // Dove l'oggetto si disegna adesso: posizione + path.
    QVector3D objectEffectivePosition(int index) const;

    // ==========================================================
    // ENGINE MODES
    // ==========================================================
    // Il tipo vive nell'oggetto (surfaceobject.h): qui i nomi di sempre.
    using EngineMode = SurfaceObject::EngineMode;
    static constexpr EngineMode ModeParametric = SurfaceObject::ModeParametric;
    static constexpr EngineMode ModeImplicit = SurfaceObject::ModeImplicit;

    void setEngineMode(EngineMode mode);
    EngineMode getEngineMode() const { return m_obj->engineMode; }

    // true se il campo implicito corrente e' a prodotto/mal condizionato (es. "Chain"):
    // con alpha<1 sparisce. Su TUTTE le piattaforme la UI disabilita lo slider e il
    // render forza opaco. Vedi implicitIllConditioned.
    bool isImplicitIllConditioned() const { return m_obj->implicitIllConditioned; }
    // Azzera il flag per gli script impliciti (GLSL grezzo non valutabile su CPU):
    // il ramo di load che applica lo script via setScriptCodeGLSL non passa da
    // validateAndApplyImplicitScript, che lo azzererebbe. Vedi il chiamante.
    void clearImplicitIllConditioned() { m_obj->implicitIllConditioned = false; }

    // SOLO ANDROID: true se la trasparenza di questa superficie implicita potrebbe
    // degradare (superficie triplamente periodica come Gyroid, o QUALSIASI script RM
    // non valutabile su CPU) per via del budget facce ridotto su Android. A differenza
    // di isImplicitIllConditioned NON blocca e NON forza opaco: lo slider resta usabile,
    // la UI mostra solo un popup di avviso al primo tocco. Sempre false su desktop/iOS.
    bool implicitTransparencyMayDegrade() const { return m_obj->implicitTransparencyWarn; }
    void setImplicitTransparencyWarn(bool w) { m_obj->implicitTransparencyWarn = w; }


    // ==========================================================
    // EQUATIONS & MATHEMATICS
    // ==========================================================
    bool setParametricEquations(const QString &xEq, const QString &yEq, const QString &zEq, const QString &wEq);
    // TUBO attorno a una curva (sotto-tab Tubes): dalle equazioni (P vuoto =
    // curva 3D) o dal corpo GLSL di uno script del dock Script, gia' tradotto,
    // che restituisce vec4(x, y, z, p) e puo' leggere `mesh`. Con la curva, una
    // copia per tubo (direzione della sezione, chiusura in u). Provano il vertex
    // PRIMA di toccare lo stato, come setParametricEquations; false = non
    // compila (errore in getShaderError) e tutto resta com'era. Escludono la
    // modalita' script della superficie; equazioni e script della superficie,
    // applicati, escludono il tubo.
    bool setTubeCurve(const QString &xEq, const QString &yEq, const QString &zEq, const QString &wEq,
                      const std::vector<SurfaceEngine::TubeCopy> &copies);
    bool setTubeScript(const QString &glslBody, const std::vector<SurfaceEngine::TubeCopy> &copies);
    // Solo le copie (cambio di dominio o di costanti): niente ricompilazione.
    void setTubeCopies(const std::vector<SurfaceEngine::TubeCopy> &copies);
    // La curva come funzione GLSL vec4 tubeCurve(float u, float v, float w):
    // dalle equazioni, o dal corpo di uno script se non e' vuoto. Unica sede
    // del testo: la usano il vertex (attorno ci costruisce il tubo) e il
    // campionatore sulla GPU (TubeCurveSampler), che al Run sceglie la
    // direzione della sezione -- due copie della curva divergerebbero.
    QString tubeCurveFunction(const QString &xEq, const QString &yEq, const QString &zEq,
                              const QString &wEq, const QString &scriptBody);
    void setImplicitEquation(const QString &eqF);
    void setEquationConstants(float a, float b, float c, float d, float e, float f, float s);
    void setRangeU(float min, float max);
    void setRangeV(float min, float max);
    void setRangeW(float min, float max);
    void setRangeX(float min, float max);
    void setRangeY(float min, float max);
    void setRangeZ(float min, float max);
    void setResolution(int n);
    // Massimo dei Ray Steps: tetto del ciclo del ray marching (%MAX_RAY_STEPS%)
    // e del campo Steps in Ray Marching. Il costo e' per pixel: piu' basso sui
    // dispositivi mobili, dove un frame troppo lungo fa chiudere l'app.
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    static constexpr int kRayStepsMax = 2000;
#else
    static constexpr int kRayStepsMax = 5000;
#endif
    void setRaySteps(int steps);
    int raySteps() const { return m_obj->raySteps; }
    // uMin/uMax/vMin/vMax: il DOMINIO su cui la griglia e' stata integrata. Serve
    // ad ancorare le coordinate texture al dominio invece che agli indici di
    // griglia: senza, restringere l'intervallo ri-stira la texture sulla
    // superficie accorciata invece di tagliarla. Default NaN = "non passato":
    // si ricade sulle UV normalizzate di sempre.
    bool setCustomMesh(const QVector<QVector<QVector4D>>& grid, bool tolerateTruncated = false,
                       float uMin = std::numeric_limits<float>::quiet_NaN(),
                       float uMax = std::numeric_limits<float>::quiet_NaN(),
                       float vMin = std::numeric_limits<float>::quiet_NaN(),
                       float vMax = std::numeric_limits<float>::quiet_NaN());
    // Di un oggetto qualunque della scena (2.0): il flusso geodetico degli
    // oggetti non selezionati avanza fuori dai dock (MainWindow::advanceGeodesicObjectsBy).
    bool setObjectCustomMesh(int index, const QVector<QVector<QVector4D>>& grid, bool tolerateTruncated,
                             float uMin, float uMax, float vMin, float vMax);
    SurfaceEngine *objectEngine(int index) const {
        return index >= 0 && index < int(m_objects.size()) ? m_objects[index]->engine.get() : nullptr;
    }
    const QMap<QString, float> &objectConstants(int index) const { return m_objects[index]->constants; }
    const QMap<QString, float>& getConstantsMap() const { return m_obj->constants; }

    SurfaceEngine* getEngine() const { return m_obj->engine.get(); }
    // L'AMBIENTE (oggetto 0): i path della camera sono suoi (equazioni nel suo
    // motore) e il path 4D ne orienta la rotazione 4D come in 1.x, la camera
    // compresa (CameraPaths::applyCamera4DAt). Mai il selezionato: con un altro
    // oggetto selezionato il path resta sull'ambiente.
    SurfaceEngine *environmentEngine() const { return m_objects.front()->engine.get(); }
    bool isEnvironment(const SurfaceObject &o) const { return &o == m_objects.front().get(); }
    // OGGETTI RIGIDI (utente, 2026-10-24 e 2026-11-08): in una scena 3D gli
    // oggetti parametrici abitano il suo 3D -- quello in cui le Cross Section
    // sono TAGLI dello spazio 4D -- e non ruotano in 4D: ne' loro rotazioni,
    // ne' path e GO dell'ambiente, e niente P(t) (prepareObjectUniforms).
    // Ruotati, se ne vedrebbe la PROIEZIONE, un'altra operazione nello stesso
    // fotogramma. In una scena 4D ruotano in 4D; in H3, uno spazio 3D, sono
    // rigidi come in 3D. Le Cross Section oggetto restano tagli: seguono le
    // rotazioni. Prima decideva la modalita' dell'ambiente (rigidi con
    // l'ambiente in ray marching); ora l'ambiente di una scena non ha
    // superficie e decide la scelta dello spazio (setScene3D).
    bool rigidObject(const SurfaceObject &o) const {
        return !isEnvironment(o) && o.engineMode == ModeParametric && m_scene3D && !sphericalNativeObject(o);
    }
    bool selectedObjectRigid() const { return rigidObject(*m_obj); }
    // La scena e' 3D, H3 o S3 (MainWindow::setSceneSpace); false fuori dalle scene e nel 4D.
    void setScene3D(bool on) { if (m_scene3D != on) { m_scene3D = on; update(); } }
    // Una scena 4D (MainWindow::setSceneSpace): la guarda il reticolo.
    void setScene4D(bool on) { if (m_scene4D != on) { m_scene4D = on; update(); } }
    // P+/P- muovono la quota del taglio: col selezionato in ray marching, o
    // sull'ambiente di una scena 3D (il 4D di una scena 3D sono le Cross Section).
    bool cutsSection() const {
        return m_obj->engineMode == ModeImplicit || (m_scene3D && isEnvironment(*m_obj));
    }
    // Un oggetto della scena (non l'ambiente) e' una Cross Section: le
    // rotazioni e il path 4D dell'ambiente ne cambiano il taglio.
    bool anyCrossSectionObject() const {
        for (int k = 1; k < int(m_objects.size()); ++k)
            if (objectUsesCrossSection(k)) return true;
        return false;
    }
    // L'oggetto e' in ray marching (Cross Section comprese): in S3 non c'e'.
    bool objectRayMarching(int index) const {
        return index >= 0 && index < int(m_objects.size()) && m_objects[index]->engineMode == ModeImplicit;
    }
    bool objectUsesCrossSection(int index) const {
        return index >= 0 && index < int(m_objects.size()) && m_objects[index]->engineMode == ModeImplicit
               && m_objects[index]->implicitUsesCrossSection;
    }
    void setEnvironmentRotation4D(float o, float p, float ps) {
        SurfaceObject &env = *m_objects.front();
        env.omega = o; env.phi = p; env.psi = ps;
        update();
    }
    float environmentOmega() const { return m_objects.front()->omega; }
    float environmentPhi() const { return m_objects.front()->phi; }
    float environmentPsi() const { return m_objects.front()->psi; }
    // LA ROTAZIONE 4D DEL PATH PER GLI OGGETTI (2.0, tappa 2). Gli oggetti della
    // scena hanno angoli 4D propri (preset, rotazioni, tasti del dock 4D) e il
    // path, che gira la camera nello spazio 4D comune, li deve girare come
    // l'ambiente: ricevono la stessa rotazione del path in questi tre angoli,
    // che si SOMMANO ai loro (shownAngles4D). L'ambiente no: il path scrive gia'
    // i suoi angoli, e sommarla due volte lo farebbe girare al doppio. La
    // scrive solo CameraPaths, dal tick come dal recorder.
    void setViewRotation4D(float o, float p, float ps) {
        m_viewOmega = o; m_viewPhi = p; m_viewPsi = ps;
        update();
    }
    QVector3D viewRotation4D() const { return QVector3D(m_viewOmega, m_viewPhi, m_viewPsi); }
    // Gli angoli 4D che l'oggetto MOSTRA: i suoi, piu' quelli del path se non
    // e' l'ambiente. Li leggono l'UBO, i Save e i dock (getOmega...); i setter
    // assoluti (setRotation4D, resetOrientation) li scrivono togliendo la parte
    // del path. Per l'ambiente sono i suoi, bit per bit: la modalita'
    // Superficie e' quella di prima.
    QVector3D shownAngles4D(const SurfaceObject &o) const;
    void setShownAngles4D(SurfaceObject &o, float omega, float phi, float psi);
    // LA SCENA GIRA CON L'AMBIENTE (decisione dell'utente, 2026-10-23): a path
    // fermo le rotazioni dell'ambiente selezionato (trascinamento, GO, tasti
    // 3D e 4D) girano tutta la scena. L'ambiente ruota coi suoi angoli come in
    // 1.x; gli oggetti ricevono la stessa rotazione qui: in 3D attorno al
    // centro della scena, posizioni comprese (prima della loro posa nel
    // modello), in 4D sommata ai loro angoli come quella del path. La
    // accumulano solo le funzioni che ruotano l'ambiente (addObjectRotation,
    // advanceRotationsBy, gli scatti 4D), quindi il recorder la segue da se'.
    // Non tocca gli angoli propri degli oggetti: i loro Save restano quelli; la
    // scena la salva a parte (PresetSerializer::buildSceneJson).
    struct SceneRotation {
        QQuaternion rotation;
        QVector3D angles4D;
    };
    SceneRotation sceneRotation() const { return m_sceneRotation; }
    void setSceneRotation(const SceneRotation &r) { m_sceneRotation = r; update(); }

    // Equazioni parametriche attualmente COMPILATE (x, y, z, w gia' composte e
    // tradotte): le lettere delle costanti restano identificatori, quindi dicono
    // quali costanti usa la superficie a schermo.
    QString parametricEquationsApplied() const
    {
        return m_obj->eqX + QLatin1Char(' ') + m_obj->eqY + QLatin1Char(' ') + m_obj->eqZ + QLatin1Char(' ') + m_obj->eqW;
    }

    // Campo implicito attualmente compilato nel ray marcher.
    QString implicitEquation() const { return m_obj->eqImplicitF; }

    // Equazione APPLICATA del ramo davvero attivo nel marcher: nel Cross Section
    // il campo compilato e' eqCrossSectionF, e implicitEquation() (che torna
    // sempre quella del sotto-tab 3D) descriverebbe una superficie che a schermo
    // non c'e'. Serve a chi deve giudicare lo STATO della scena e non puo'
    // leggere i campi UI, che possono contenere testo non ancora confermato
    // (vedi MainWindow::isSceneEmpty).
    QString activeImplicitEquation() const {
        return m_obj->implicitUsesCrossSection ? m_obj->eqCrossSectionF : m_obj->eqImplicitF;
    }
    // Limiti spaziali x/y/z del Ray Marching come li usa lo shader (-1000/1000
    // = nessun taglio).
    QVector3D spaceRangeMin() const { return QVector3D(m_obj->xMin, m_obj->yMin, m_obj->zMin); }
    QVector3D spaceRangeMax() const { return QVector3D(m_obj->xMax, m_obj->yMax, m_obj->zMax); }
    // Ramo attivo nel marcher: Cross Section (sezione 4D) o 3D.
    bool implicitUsesCrossSection() const { return m_obj->implicitUsesCrossSection; }
    // Riporta il marcher sul ramo 3D senza toccare le equazioni. setImplicitEquation
    // lo fa per le superfici a equazione; quelle DA SCRIPT non passano di li', e
    // dopo un Cross Section il ramo restava il suo.
    void useImplicit3DBranch();


    // ==========================================================
    // RENDERING & VISUALS
    // ==========================================================
    void updateSurfaceData();
    // SCENA VUOTA: svuota la geometria e la sua ombra wireframe, senza
    // ricalcolare nulla. updateSurfaceData() non va bene qui -- chiama
    // computeMesh(), che rigenererebbe la griglia parametrica dalle equazioni.
    // Il wireframe va azzerato INSIEME alla mesh e non prima: e' costruito da
    // engine (buildWireframe), quindi un buildWireframeGeometry() chiamato
    // mentre la mesh vecchia e' ancora in pancia -- come fa
    // resetWireframeDensity() piu' a monte nel reset -- lo ripopola con le
    // linee della superficie che stiamo buttando via, e a schermo restano.
    void clearSceneGeometry() {
        if (m_obj->engine) m_obj->engine->clear();
        m_obj->wireframeIndices.clear();
        m_obj->wireframeRanges.clear();
        m_obj->wireframeIndexCount = 0;
        m_obj->meshNeedsUpdate = true;
        m_obj->wireframeNeedsUpdate = true;
        update();
    }
    void resetVisuals();
    // Inquadratura 2D (zoom, pan, rotazione) della texture di superficie e dello
    // sfondo al default. E' della scena: la usano il load di una superficie
    // (resetVisuals) e il reset di scena, cosi' la scena nuova non la eredita.
    void resetTextureFraming();
    void setProjectionMode(int mode);
    // ASPETTO PER-MESH: se una parte e' selezionata con lo spinbox del dock
    // renderer, setColor/setAlpha scrivono su QUELLA parte invece che sullo
    // stato globale (vedi applyToActiveMeshPart). setLightIntensity no: la luce
    // e' della scena, globale anche in ambito "Mesh" (vedi glwidget.cpp).
    //
    // I SETTER DI GLWIDGET SONO DI DUE FAMIGLIE, con contratti OPPOSTI. Sbagliare
    // famiglia e' la radice di un'intera serie di bug (il colore del preset che
    // finiva dentro una fascia, il wireframe di una fascia che spegneva la
    // texture di tutta la superficie, i colori di una texture per-mesh addosso a
    // quella globale). Il prefisso nel nome dice a quale appartengono:
    //
    //   setColor / setAlpha
    //       DIROTTANO sulla parte attiva. Per scrivere davvero il globale (stato
    //       del preset, reset automatici del motore) serve il BYPASS.
    //   setGlobal* (setGlobalRenderMode / setGlobalTextureEnabled /
    //   setGlobalTextureColors)
    //       scrivono SEMPRE lo stato globale, qualunque mesh sia selezionata.
    //       Chi sta agendo su una fascia NON deve chiamarli: esistono i
    //       setActiveMesh* corrispondenti.
    //   setActiveMesh* (setActiveMeshRenderMode / setActiveMeshTexture /
    //   setActiveMeshTexColors / setActiveMeshWireframeDensity)
    //       scrivono SOLO sulla parte; tornano false in "All", dove il chiamante
    //       deve ricadere sul setGlobal* corrispondente.
    void setActiveMeshPart(int index);
    // Sospende temporaneamente il dirottamento sulla mesh attiva: i reset
    // AUTOMATICI del motore (es. il ripristino di alpha/luce quando si entra in
    // wireframe) devono agire sullo stato GLOBALE, non essere scambiati per una
    // scelta dell'utente su quella parte. Vedi MeshAppearanceBypass.
    void setMeshAppearanceBypass(bool on) { m_obj->meshAppearanceBypass = on; }
    bool meshAppearanceBypass() const { return m_obj->meshAppearanceBypass; }
    // AMBITO "ALL": la superficie si comporta come UNA SOLA. L'aspetto proprio
    // delle parti viene IGNORATO dal render (non cancellato), quindi colore,
    // trasparenza, luce e wireframe globali valgono per tutte. Tornando su
    // "Mesh" le differenze ricompaiono: i valori sono rimasti in MeshPart.
    // NB: ricostruisce la geometria delle linee, perche' anche le DENSITA'
    // per-parte vengono sospese (sono indici, non uniform).
    // NB2: ricompila anche lo SHADER, perche' in "All" le texture per-mesh sono
    // sospese e il dispatcher su u_meshIndex non va nemmeno generato (vedi
    // createFragmentShaderSource). Definita nel .cpp: rebuildShader non e'
    // visibile a questo punto dell'header.
    void setMeshAppearanceUniform(bool on);
    bool meshAppearanceUniform() const { return m_obj->meshAppearanceUniform; }
    // TEXTURE GLOBALE: su una multimesh in ambito All la texture e' una sola
    // su tutta la figura (triplanare, u_globalTexture), non una copia sulle
    // coordinate di ogni parte. Sulle superfici a mesh singola mai.
    bool globalTextureActive(const SurfaceObject &o) const;
    // Sull'oggetto selezionato: per chi sta fuori da GLWidget (MainWindow,
    // test). Dentro GLWidget si passa sempre l'oggetto in modo esplicito.
    bool globalTextureActive() const { return globalTextureActive(*m_obj); }
    int activeMeshPart() const { return m_obj->activeMeshPart; }
    int meshPartCount() const { return m_obj->engine ? m_obj->engine->getMeshPartCount() : 0; }

    void setGlobalRenderMode(int mode);
    // Modalita' di rendering GLOBALE (0=Base, 1=Phong, 2=Wireframe). E' la fonte
    // di verita' per cio' che una parte "eredita": i radio dell'interfaccia NON
    // lo sono, perche' mostrano la modalita' della mesh selezionata.
    int globalRenderMode() const { return m_obj->renderMode; }
    // Colore GLOBALE della superficie, come globalRenderMode: e' quello che una
    // parte SENZA colore proprio sta mostrando, e quindi quello che i controlli
    // devono visualizzare quando si seleziona una mesh che eredita.
    void globalColor(float &r, float &g, float &b) const { r = m_obj->red; g = m_obj->green; b = m_obj->blue; }
    // Trasparenza e luce GLOBALI, stessa logica: sono i valori in vigore in
    // ambito "All" e quelli che una parte senza valore proprio eredita.
    float globalAlpha() const { return m_obj->alpha; }
    float globalLightIntensity() const { return m_obj->lightIntensity; }
    // COLORI u_col1/u_col2 della texture di SUPERFICIE. Sono i due slot globali,
    // che il ramo per-mesh non tocca mai: sono l'unica memoria di questi colori
    // (MainWindow::surfaceTexColor li legge da qui per i picker, il Save del
    // record li scrive) e quelli che eredita una fascia senza colori propri.
    QColor globalTexColor1() const { return QColor::fromRgbF(m_obj->texRed1, m_obj->texGreen1, m_obj->texBlue1); }
    QColor globalTexColor2() const { return QColor::fromRgbF(m_obj->texRed2, m_obj->texGreen2, m_obj->texBlue2); }
    // COMANDO esplicito dell'utente sulla mesh selezionata: e' l'UNICA via che
    // scrive una modalita' PROPRIA su una parte. setGlobalRenderMode() (chiamata da
    // updateRenderState a ogni cambio tab/proiezione/load) resta invece sempre
    // GLOBALE: e' la separazione fra display e comando che rende stabile il
    // wireframe per-mesh. Con "All" selezionato ricade sul globale.
    void setActiveMeshRenderMode(int mode);

    // TEXTURE PROCEDURALE PER-MESH. Ritornano true se hanno scritto su una
    // parte; false in "All", dove il chiamante deve applicare al globale.
    bool setActiveMeshTexture(const QString &code, bool enabled);
    // Spegne/riaccende la texture della parte CONSERVANDO lo script: lo spegnimento
    // NON deve passare da setActiveMeshTexture, che e' la via di COMANDO e
    // riscriverebbe textureCode forzando hasCustomTexture=true (rimetterebbe "in
    // vita" la texture che si sta togliendo). Usato dal wireframe, che la texture
    // non la disegna, e dal checkbox. True se ha cambiato qualcosa.
    bool setActiveMeshTextureEnabled(bool on);
    // COLORI u_col1/u_col2 della parte selezionata. Stesso contratto degli altri
    // setActiveMesh*: true se ha scritto su una parte, false in "All", dove il
    // chiamante deve usare setGlobalTextureColors (che e' SEMPRE globale).
    // Senza questa via, muovere gli slider colore su una fascia texturizzata
    // passava da setGlobalTextureColors e riscriveva i due slot GLOBALI: cambiava i
    // colori della texture di superficie e di ogni altra fascia che li eredita.
    bool setActiveMeshTexColors(const QColor &c1, const QColor &c2);
    // Zoom/pan/rotazione 2D della parte attiva, da FUORI la vista 2D: la usa chi
    // APPLICA una texture per darle l'inquadratura del suo preset, come il ramo
    // globale fa con setFlatZoom/setFlatPan/setFlatRotation. True se ha scritto
    // su una parte, false in "All".
    bool setActiveMeshTexTransform(float zoom, const QVector2D &pan, float rotation);
    // Nome della voce di libreria da cui viene la texture della parte attiva
    // (MeshPart::textureLibName). Lo scrive chi APPLICA una texture dalla
    // Library; true se ha scritto su una parte, false in "All".
    bool setActiveMeshTextureLibName(const QString &name);
    // Codice della texture della fascia di indice dato (non la parte attiva),
    // per il Sync di tutte le fasce. Non ricompila: rebuildShader lo fa il
    // chiamante una volta sola. False se la parte non ha una texture propria.
    bool setMeshPartTextureCode(int index, const QString &code, bool animating);
    // OROLOGIO TEXTURE PER-MESH (Stop/Run della sola parte selezionata).
    // Contratto degli altri setActiveMesh*: true se ha scritto su una parte,
    // false in "All", dove decide il chiamante.
    bool setActiveMeshTextureAnimating(bool animating);
    // Azzera l'orologio della SOLA parte attiva (riclic sulla texture della
    // fascia dalla Library). Contratto degli altri setActiveMesh*: true se ha
    // scritto su una parte, false in "All".
    bool resetActiveMeshTextureTime();
    // Riavvia, se fermo, il timer che produce i tick di animazione (m_animTimer).
    // I tre setter globali (setSurface/SurfaceTexture/BackgroundTextureAnimating)
    // lo fanno da se' quando ACCENDONO; gli orologi PER-MESH vivono nelle
    // MeshPart e vengono scritti anche da fuori (restartAnimatedMeshTextures),
    // quindi hanno bisogno di questa via esplicita: un flag alzato con
    // m_animTimer fermo dice "in moto" senza che nulla si muova.
    void ensureTextureClockRunning();
    // Scrive l'orologio su TUTTE le parti (ambito "All" e master Start/Stop).
    // ADOZIONE ESPLICITA: nessuna parte eredita il clock globale, o ne
    // erediterebbe anche il freeze. Vedi la nota su timeTex in MeshPart.
    void setAllMeshTexturesAnimating(bool animating);
    // Stato dell'orologio della parte attiva: e' cio' che i tasti Run/Stop
    // mostrano in ambito "Mesh".
    bool isActiveMeshTextureAnimating() const;
    // C'e' almeno una parte con texture propria, accesa e in movimento?
    // Il master button la considera attivita' da fermare/riavviare.
    bool anyMeshTextureAnimating() const;
    // La parte (dell'oggetto selezionato) DISEGNA la sua texture? Propria,
    // accesa, con un codice, e la parte non e' in wireframe (li' il fragment
    // esce prima, a colore piatto). In wireframe la texture e' SOSPESA, come
    // quella della superficie intera: resta accesa e salvata, torna uscendo
    // dal wireframe, e intanto non conta come animazione in corso per il master.
    bool partTextureShown(const MeshPart &mp) const {
        const int mode = effectivePartRenderMode(*m_obj, mp);
        return mp.hasCustomTexture && mp.textureEnabled && !mp.textureCode.isEmpty()
               && mode != 2 && mode != 5;
    }
    QString activeMeshTextureCode() const;
    // Come sopra, ma vuoto se la texture della parte e' SPENTA (lo script resta
    // conservato). E' cio' che l'editor deve mostrare: vedi la nota nel .cpp.
    QString activeMeshEffectiveTextureCode() const;
    // Il percorso nominato dal tag //IMG: di uno script di texture ("" se non
    // c'e'). E' la regola unica con cui il renderer decide l'immagine di una
    // fascia.
    static QString imagePathInTextureCode(const QString &code);
    // La fascia attiva ha un'immagine da campionare (la sua o, in mancanza,
    // quella della superficie)? Vedi il .cpp.
    bool activeMeshSamplesImage() const;
    // Percorso dell'immagine PROPRIA caricata in GPU per la fascia `index`
    // ("" se disegna con quella della superficie o senza immagine).
    QString meshPartLoadedImagePath(int index) const;
    // Texture EFFICACE della parte attiva (propria E accesa): e' cio' che il
    // render disegna, quindi decide se gli slider colore editano u_col1/u_col2
    // o la tinta della superficie, e se il tasto 2D ha qualcosa da mostrare.
    bool activeMeshTextureActive() const;
    // Torna a ereditare dal globale (voce "Inherit" del selettore).
    void clearActiveMeshRenderMode();
    // Modalita' EFFICACE della parte selezionata (globale se "All"/eredita):
    // e' cio' che i radio devono MOSTRARE.
    int  activeMeshEffectiveRenderMode() const;
    // Congela nelle parti che EREDITANO la modalita' globale attuale, rendendola
    // loro (hasCustomRenderMode = true) senza cambiare cio' che si vede adesso.
    // Serve prima di cambiare il globale dall'ambito "All": senza questo passo le
    // parti che ereditano seguirebbero il nuovo globale e l'aspetto misto
    // impostato per-mesh andrebbe perso. Chi ha gia' una modalita' propria non
    // viene toccato. Vedi la nota in MainWindow::onUserRenderModeChosen.
    void pinInheritedRenderModes();
    // Gemelle per TRASPARENZA e COLORE: stesso difetto, stessa cura. Le parti
    // senza alpha/colore proprio (valore negativo) seguono il globale, che e'
    // proprio cio' che "All" modifica. Le chiamano setAlpha/setColor quando il
    // globale cambia davvero fuori dal bypass (load e reset automatici).
    void pinInheritedAlphas();
    void pinInheritedColors();
    // Densita' wireframe della parte selezionata (0,0 = eredita dal globale).
    void setActiveMeshWireframeDensity(int uStep, int vStep);
    void activeMeshWireframeDensity(int &uStep, int &vStep) const;

    // DOMINIO PARAMETRICO DELLA PARTE SELEZIONATA (u_min/u_max/v_min/v_max).
    // A differenza di colore, texture e densita' wireframe, il dominio NON e'
    // "aspetto": e' cio' da cui i vertici vengono generati, quindi cambiarlo
    // impone di rifare la griglia (updateSurfaceData), non solo di riscrivere
    // l'UBO. Per questo non passa da applyToActiveMeshPart.
    //
    // L'ALTRA DIFFERENZA, ed e' quella che conta: il dominio NON viene
    // ricopiato nelle parti DICHIARATE (syncPartAppearance non lo tocca, ed e'
    // deliberato). Lo script resta percio' l'autorita': un Run di
    // //MESH_BEGIN riscrive i domini e cancella queste modifiche, esattamente
    // come lo slider Steps convive con la direttiva "steps :=" dichiarata.
    // Il contrario -- preservarlo come si fa con l'aspetto -- farebbe sembrare
    // rotto il Run: si modifica la sezione //MESH_BEGIN e non cambia nulla.
    // Ritorna false se non c'e' una parte attiva ("All") o se i limiti sono
    // incoerenti (min >= max), cosi' il chiamante sa che non ha applicato.
    bool setActiveMeshDomain(float uMin, float uMax, float vMin, float vMax);
    // Gemelli per l'ambito "All": il dominio vale per tutte le mesh insieme e
    // SOSPENDE quelli per-parte senza cancellarli (come meshAppearanceUniform
    // fa per colore e texture). Vedi SurfaceEngine::setAllDomain.
    bool setAllMeshDomain(float uMin, float uMax, float vMin, float vMax);
    bool allMeshDomain(float &uMin, float &uMax, float &vMin, float &vMax) const;
    // Dominio della parte selezionata, per il DISPLAY dei campi. false se non
    // c'e' parte attiva: i campi vanno allora svuotati e disabilitati.
    bool activeMeshDomain(float &uMin, float &uMax, float &vMin, float &vMax) const;
    void setColor(float r, float g, float b);
    void setAlpha(float a);
    void setSpecularEnabled(bool enabled);
    // La luce dell'oggetto selezionato: 0 = Front, 1 = Side (ObjectState::lightStyle).
    // Si disegna con quella dell'ambiente (sceneLightStyle): in una scena la
    // luce e' una sola, e quella degli altri oggetti resta nei loro record.
    void setLightStyle(int style) { m_obj->lightStyle = style; update(); }
    int lightStyle() const { return m_obj->lightStyle; }
    int sceneLightStyle() const { return m_objects.front()->lightStyle; }
    // La luce con cui si disegna, una per la scena. Se l'ambiente non l'ha ancora
    // decisa (kLightUnset) e' quella del tipo della prima superficie: Side il ray
    // marching, Front le parametriche (scelta dell'utente, 2026-12-19).
    int shownLightStyle() const {
        const int scene = sceneLightStyle();
        if (scene != SurfaceObject::kLightUnset) return scene;
        const SurfaceObject &first = m_objects.size() > 1 ? *m_objects[1] : *m_objects.front();
        return first.engineMode == SurfaceObject::ModeImplicit ? 1 : 0;
    }
    void setLightIntensity(float intensity);
    // Luce di riempimento dall'osservatore (0 = spenta, default). Vedi
    // u_fillLight in UboData per il perche'. GLOBALE, non per-mesh: e' una
    // proprieta' dell'illuminazione della scena, non dell'aspetto di una parte.
    void setFillLight(float v);
    float fillLight() const { return m_fillLight; }
    // Spessore del guscio (modalita' Shell). Vedi u_shellThickness in UboData.
    // Serve un rebuildShader? No: e' un uniform, non entra nel sorgente.
    void setShellThickness(float v);
    float shellThickness() const { return m_obj->shellThickness; }
    // MARCHER del ray marching: false = sphere tracing storico, true = ibrido
    // (elimina le saldature sulle equazioni di grado alto, vedi u_marcherMode).
    // E' un uniform: cambiarlo NON richiede di ricompilare lo shader.
    void setHybridMarcher(bool on);
    bool hybridMarcher() const { return m_obj->hybridMarcher; }
    // RAGGIO DEL TUBO (u_tubeRadius): un uniform, quindi lo slider dello
    // spessore agisce senza ricompilare lo shader.
    void setTubeRadius(float r) { m_obj->tubeRadius = r; update(); }
    float tubeRadius() const { return m_obj->tubeRadius; }
    // BORDO DELLA SUPERFICIE (parametrico): tubi attorno ai lati del dominio,
    // raggio in unita' di scena, 0 = nessun bordo. Il raggio e' un uniform
    // (u_borderRadius), ma il codice del bordo esiste nello shader solo con
    // HAS_BORDER: si ricompila soltanto passando da 0 a un valore e viceversa.
    void setBorderRadius(float r);
    float borderRadius() const { return m_obj->borderRadius; }
    void setBorderColor(const QColor &c) { m_obj->borderColor = c; update(); }
    QColor borderColor() const { return m_obj->borderColor; }
    // Aspetto PROPRIO del bordo, indipendente da quello della superficie: Base
    // (0), Phong (1) o Wireframe (2), e in wireframe la densita' delle linee
    // (un anello ogni wireAlong punti lungo il lato, una linea lungo il tubo
    // ogni wireAround lati del poligono). Il bordo ha il suo blocco di uniform,
    // quindi anche Base/Phong sono suoi, non della scena.
    void setBorderRenderMode(int mode);
    int borderRenderMode() const { return m_obj->borderRenderMode; }
    // Tasti Density u (lungo il lato) e Density v (attorno al tubo) col
    // bersaglio Border: delta < 0 = piu' fitto.
    void adjustBorderWireStep(bool along, int delta);
    struct BorderStyle {
        float radius = 0.0f;
        QColor color = QColor::fromRgbF(1.0f, 1.0f, 1.0f);
        int mode = 0;
        int wireAlong = kBorderWireAlongDefault;
        int wireAround = kBorderWireAroundDefault;
        // TEXTURE del bordo (dalla Library): codice (o il solo tag //IMG:),
        // accesa/spenta, i due colori, l'inquadratura 2D della voce e il suo
        // nome (focus dell'albero).
        QString texCode;
        bool texEnabled = false;
        QColor texCol1 = QColor::fromRgbF(0.20f, 0.80f, 0.20f);
        QColor texCol2 = QColor(Qt::black);
        float texZoom = 1.0f;
        QVector2D texPan = QVector2D(0.0f, 0.0f);
        float texRotation = 0.0f;
        QString texLibName;
        // Messaggio della texture del bordo (hintText della voce): si compone
        // a schermo con quelli di superficie, texture e sfondo
        // (MainWindow::composedHintText) e va nel blocco "border" del record.
        QString texHint;
        float texHintSeconds = 6.0f;
    };
    static constexpr int kBorderWireAlongDefault = SurfaceObject::kBorderWireAlongDefault;
    static constexpr int kBorderWireAroundDefault = SurfaceObject::kBorderWireAroundDefault;
    static constexpr int kBorderWireAlongMax = 50;
    static constexpr int kBorderWireAroundMax = 6;   // in dodicesimi di giro: 2 linee
    BorderStyle borderStyle() const;
    void setBorderStyle(const BorderStyle &s);
    // Il bordo, acceso, si vedrebbe? Su una superficie chiusa (toro, sfera,
    // tori di Hopf, Oloid) ogni lato e' una cucitura, un polo o giace su
    // un'altra parte: il bordo non compare, e il dock ne spegne i comandi (che
    // altrimenti sporcherebbero la scena senza effetto). Lo dice la passata dei
    // lati coperti, riletta come SONDA poco dopo ogni cambio di geometria
    // (borderProbeKey; a bordo spento gira apposta); sulla mesh custom il test della CPU
    // (setBorderEdges). Unknown finche' non si sa: tubo, niente compute, prima
    // sonda non ancora arrivata. Cambiando emette borderAvailabilityChanged.
    using BorderAvailability = SurfaceObject::BorderAvailability;
    BorderAvailability borderAvailability() const;
    // TEXTURE DEL BORDO. Coordinate: lungo il lato (0..1 su ciascun lato) e
    // attorno al tubo (0..1). Il codice entra nel fragment come
    // getCustomColor_border solo col bordo acceso: cambiarlo ricompila.
    void setBorderTexture(const QString &code, bool enabled);
    void setBorderTextureEnabled(bool on) { m_obj->borderTexEnabled = on; update(); }
    QString borderTextureCode() const { return m_obj->borderTexCode; }
    bool borderTextureEnabled() const { return m_obj->borderTexEnabled; }
    // Disegnata davvero: bordo acceso, texture accesa e con codice, non in
    // wireframe (li' il fragment esce col colore pieno).
    bool borderTextureShown(const SurfaceObject &o) const {
        return o.borderRadius > 0.0f && o.borderTexEnabled
               && !o.borderTexCode.trimmed().isEmpty() && o.borderRenderMode != 2;
    }
    // Sull'oggetto selezionato: per chi sta fuori da GLWidget (MainWindow,
    // test). Dentro GLWidget si passa sempre l'oggetto in modo esplicito.
    bool borderTextureShown() const { return borderTextureShown(*m_obj); }
    void setBorderTexColors(const QColor &c1, const QColor &c2) { m_obj->borderTexCol1 = c1; m_obj->borderTexCol2 = c2; update(); }
    QColor borderTexColor1() const { return m_obj->borderTexCol1; }
    QColor borderTexColor2() const { return m_obj->borderTexCol2; }
    void setBorderTexTransform(float zoom, const QVector2D &pan, float rotation) {
        m_obj->borderTexZoom = zoom; m_obj->borderTexPan = pan; m_obj->borderTexRotation = rotation; update();
    }
    void setBorderTextureLibName(const QString &n) { m_obj->borderTexLibName = n; }
    QString borderTextureLibName() const { return m_obj->borderTexLibName; }
    void setBorderTextureHint(const QString &text, float seconds) {
        m_obj->borderTexHint = text.trimmed(); m_obj->borderTexHintSeconds = seconds;
    }
    QString borderTextureHint() const { return m_obj->borderTexHint; }
    float borderTextureHintSeconds() const { return m_obj->borderTexHintSeconds; }
    // Orologio proprio, avanzato da advanceClocksBy come gli altri.
    void setBorderTextureAnimating(bool on);
    bool isBorderTextureAnimating() const { return m_obj->borderTexAnimating; }
    // Il bordo ha un'immagine da campionare: la sua, o in mancanza quella
    // della superficie (senza nessuna delle due c'e' la scacchiera di ripiego).
    bool borderSamplesImage() const;
    void increaseWireframeUDensity();
    void decreaseWireframeUDensity();
    void increaseWireframeVDensity();
    void decreaseWireframeVDensity();
    // Riporta la densità wireframe (wfStepU/V) al valore di default. Va azzerata a ogni
    // nuova superficie (cambio tab / caricamento senza densità salvata) per non ereditare
    // quella della precedente. I preset che HANNO la densità salvata la ripristinano
    // invece via setWireframeDensity dopo il load (vedi applyCommonData).
    void resetWireframeDensity();
    // Densità wireframe corrente (passi di campionamento U/V). Serializzata nei preset
    // per riprodurre a schermo lo stesso numero di linee al reload.
    int getWireframeUStep() const { return m_obj->wfStepU; }
    int getWireframeVStep() const { return m_obj->wfStepV; }
    void setWireframeDensity(int uStep, int vStep);
    // Ricostruisce la geometria delle linee. Serve dopo aver scritto densita'
    // per-parte (che cambiano gli indici, non un uniform), p.es. al load di un
    // preset. Innocua se la mesh non e' ancora pronta.
    void rebuildWireframeGeometry() { buildWireframeGeometry(); update(); }
    // Chiamato dal popup di rallentamento quando l'utente sceglie "Keep going":
    // sopprime ogni ulteriore avviso finche' l'animazione non si ferma/riparte.
    void acknowledgePerformanceWarning() { m_perfWarnDismissed = true; }
    // Riarma il watchdog dopo che era stato zittito senza passare da rebuildShader
    // (es. la guardia displacement lo ha zittito disattivando la trasparenza; se
    // l'utente riabbassa lo slider vogliamo che torni a vigilare). Azzera anche il
    // livello mostrato cosi' un nuovo rallentamento riavvisa da capo.
    void rearmPerformanceWarning() { m_perfWarnDismissed = false; m_perfWarnLevelMs = 0.0f; }
    // true se un'animazione e' in corso e l'EMA del watchdog misura GIA' un
    // carico pesante (~sotto i 6-7 fps). Usato dalla UI per chiedere conferma
    // PRIMA di attivare effetti che moltiplicano il costo per pixel (ramo
    // trasparente RM: ~4-12x l'opaco -> dal carico pesante si passerebbe
    // dritti al collasso, che il watchdog fermerebbe solo DOPO il magenta).
    // A riposo m_avgFrameMs vale 16 -> false: mai popup su scene fluide o ferme.
    bool renderingUnderHeavyLoad() const { return m_avgFrameMs > 150.0f; }
    // Displacement RM attualmente applicato: la UI lo legge PRIMA di un apply per
    // capire se lo sta introducendo/cambiando (guardia trasparenza mobile: il
    // displacement gira dentro map() e col ramo trasparente il costo esplode).
    QString currentDisplacementCode() const { return m_obj->displacementCode; }
    // Texture RM attualmente applicata. Serve a ricommittare lo shader senza
    // perderla: validateAndApplyImplicitShader prende equazione, texture e
    // displacement insieme, quindi chi ricommitta la sola equazione (es. il load
    // di una superficie Cross Section) deve poter ripassare le altre due com'erano.
    QString currentTextureCode() const { return m_obj->textureCode; }
    // Texture PARAMETRICA globale attualmente compilata nel fragment. E' il
    // canale gemello di currentTextureCode() per l'altro modo: i due non si
    // leggono mai a vicenda, e vederli affiancati e' l'unico modo di accorgersi
    // che uno dei due e' rimasto indietro (vedi la sonda SE_TEX_PROBE).
    QString currentParametricTextureCode() const { return m_obj->customFragmentCode; }
    float getSurfaceScale() const { return m_obj->surfaceScale; }
    void rebuildShader();
    // Le pipeline di UN oggetto, anche non selezionato (rebuildShader() fa il
    // selezionato e riarma il watchdog).
    void rebuildShader(SurfaceObject &o);


    // ==========================================================
    // IL VOLUME DELLA SCENA (glwidget_volume.cpp)
    // ==========================================================
    // Gas luminoso e polvere che riempiono lo spazio di una scena R3, H3 o S3:
    // un campo fissato all'ambiente in cui gli oggetti sono immersi. Il codice
    // definisce vec4 volume(vec3 p): rgb la luce emessa per unita' di lunghezza,
    // a quanto il gas oscura cio' che sta dietro, per unita' di lunghezza; p e'
    // il punto della scena diviso Scale (in H3 e S3 nelle coordinate delle
    // posizioni degli oggetti; in S3 due carte, glwidget_volume.cpp). Vuoto =
    // il volume di prova.
    void setVolumeEnabled(bool on);
    bool isVolumeEnabled() const { return m_vol.enabled; }
    void setVolumeCode(const QString &code);
    QString volumeCode() const { return m_vol.code; }
    void setVolumeColors(const QColor &c1, const QColor &c2);
    // La grandezza delle strutture (unita' della scena per unita' di p).
    void setVolumeScale(float scale);
    float volumeScale() const { return m_vol.scale; }
    // Fin dove arriva il gas dalla camera (unita' della scena).
    void setVolumeReach(float reach);
    float volumeReach() const { return m_vol.reach; }
    // Quanto e' fitto il gas: moltiplica luce e oscuramento del codice.
    void setVolumeDensity(float density);
    float volumeDensity() const { return m_vol.density; }
    // Il lato in pixel delle colonne della griglia del gas (qualita').
    void setVolumeTilePixels(int px);
    int volumeTilePixels() const { return m_vol.tilePx; }
    // LA GRIGLIA DEL GAS per una vista di outputSize pixel a colonne di tilePx:
    // mai oltre kVolumeGridMax per lato, il limite delle texture 3D (vedi la
    // definizione).
    static constexpr int kVolumeGridMax = 2048;
    static QSize volumeGridFor(const QSize &outputSize, int tilePx);
    // LA QUALITA' del cursore Quality (1..kVolumeQualityMax): il lato delle
    // colonne, da 12 pixel a 2. Il default del dispositivo: 4 pixel sul
    // desktop, 8 sui telefoni.
    static constexpr int kVolumeQualityMax = 6;
    static int volumeTileForQuality(int quality);
    static int defaultVolumeQuality();
    // L'orologio del volume: gira se il codice usa il tempo e nessuno l'ha
    // fermato (MainWindow::applyAnimationState, Run/Stop del dock Script).
    void setVolumeAnimating(bool animating);
    bool isVolumeAnimating() const { return m_vol.animating; }
    void resetVolumeTime() { m_vol.time = 0.0f; update(); }
    // Compila subito il codice (compute e composizione) senza toccare il volume
    // in uso: false col messaggio dell'errore. Per il Run del dock Script.
    bool validateVolumeCode(const QString &code, QString *error);
    // Il volume si disegna: acceso, in una scena R3, H3 o S3 (in H3 e S3 da
    // dentro e da fuori, nel modello), nella vista 3D, e il suo codice compila.
    bool volumeShown() const;
    // L'errore di compilazione dell'ultimo codice (vuoto se compila).
    QString volumeError() const { return m_vol.error; }
    // L'orologio del volume (advanceClocksBy).
    float volumeTime() const { return m_vol.time; }

    // IL VOLUME DENTRO UN OGGETTO (scelta dell'utente, 2026-12-11; per ora
    // nelle scene R3): gas fissato all'oggetto, che si muove e gira con lui, solo
    // dove l'oggetto ha un dentro (il campo del ray marching negativo, nella sua
    // scatola di taglio; fra un attraversamento e l'altro di una superficie
    // parametrica chiusa, dal 2026-12-13). Lo stesso
    // contratto del volume della scena, ma p e' il punto dell'oggetto diviso
    // la sua Scale; Quality e' quella della scena, Reach non conta (il gas
    // arriva dovunque arrivi l'oggetto). index = l'oggetto
    // (da 1: l'ambiente ha il volume della scena).
    void setObjectVolumeEnabled(int index, bool on);
    void setObjectVolumeCode(int index, const QString &code);
    void setObjectVolumeColors(int index, const QColor &c1, const QColor &c2);
    void setObjectVolumeScale(int index, float scale);
    void setObjectVolumeDensity(int index, float density);
    void setObjectVolumeAnimating(int index, bool animating);
    void resetObjectVolumeTime(int index);
    bool objectVolumeEnabled(int index) const;
    bool objectVolumeAnimating(int index) const;
    float objectVolumeTime(int index) const;
    QString objectVolumeError(int index) const;
    // L'oggetto ha un dentro per il gas: chiuso, in una scena R3, H3 o S3.
    bool objectVolumeHasInside(int index) const;
    // Una superficie APERTA (un piano, un iperboloide, un giroide senza fine, una
    // a guscio tagliata dal cubo; una parametrica col bordo): niente da riempire.
    bool objectVolumeOpen(int index) const;
    // Il suo volume si disegna: acceso, con un dentro, in scena, il codice compila.
    bool objectVolumeShown(int index) const;
    // Compila subito il codice col campo dell'oggetto, senza toccare il volume in uso.
    bool validateObjectVolumeCode(int index, const QString &code, QString *error);
    // Un volume qualunque si disegna, della scena o di un oggetto.
    bool anyVolumeShown() const;
    // La parte del fragment del ray marcher che calcola il campo (rawField,
    // map, mapInner), con ingressi e uscite ridotti a globali: per i compute
    // che leggono il campo di un oggetto (la sonda della guida, il suo volume).
    static QString implicitFieldLibrary(const QString &fragment);

    // ==========================================================
    // TEXTURES, SCRIPTS & BACKGROUND
    // ==========================================================
    void loadTextureFromFile(const QString &filename);
    void loadTextureFromImage(const QImage &img);
    // Un'immagine qualsiasi come texture: RGBA8 nei colori sRGB, convertita dal
    // suo profilo colore (foto Display P3, HDR PQ/HLG...). Unica via per le
    // immagini della superficie, delle fasce e dello sfondo.
    static QImage textureImage(const QImage &img);
    void setGlobalTextureEnabled(bool enable);
    void setGlobalTextureColors(const QColor& c1, const QColor& c2);
    void clearTexture();

    void setScriptCheck(bool enabled);
    bool loadCustomShader(const QString &customCode);

    void setBackgroundColor(const QColor &color);
    void setBackgroundTexture(const QString &path);
    // La sola IMMAGINE nel sampler dello sfondo, senza cambiare modo: uno
    // script attivo resta attivo e la campiona da iChannel0. setBackgroundTexture
    // e' questa piu' il ritorno al modo immagine. Serve a togliere l'immagine
    // ("background.png", la default) quando lo script non la nomina piu'.
    void setBackgroundImage(const QString &path);
    // Percorso dell'ultima immagine caricata come sfondo ("background.png" per
    // la default, vuoto prima del primo caricamento): cio' che e' a schermo, e
    // quindi cio' che il Save deve scrivere nel tag //IMG: dello sfondo. Lo
    // verifica il test degli scenari.
    QString backgroundImagePath() const { return m_bgImagePath; }
    // L'immagine dell'UTENTE nello sfondo: vuoto se c'e' la default o niente.
    QString backgroundUserImagePath() const
    {
        return m_bgImagePath == QLatin1String("background.png") ? QString() : m_bgImagePath;
    }
    // Gemello per la texture di SUPERFICIE: il file dell'immagine dell'utente
    // caricata nel sampler, vuoto se non ce n'e' (scacchiera generata o
    // niente). E' cio' che il tag //IMG: del Save deve dire.
    QString surfaceImagePath() const { return m_obj->surfaceImagePath; }
    bool backgroundIsScript() const { return m_bgIsScript; }
    void setBackgroundTextureEnabled(bool enabled);
    bool isBackgroundTextureEnabled() const { return m_useBackgroundTexture; }
    // FORMA DELLO SFONDO (radio del gruppo "Background Controls" del Renderer).
    // Fixed (default): lo sfondo e' un poster incollato allo schermo. Le altre
    // lo rendono SOLIDALE con la scena: e' un cielo all'infinito, campionato
    // per DIREZIONE di vista -- ruotando la camera (path 3D/4D, camera libera)
    // scorre; traslandola no, come le stelle viste da un'auto in corsa. La forma
    // decide solo come l'immagine si distribuisce sulle direzioni:
    //   Sphere   -- equirettangolare, per i panorami 360 (2:1); stirata ai poli.
    //   Cylinder -- avvolta in orizzontale, dritta in verticale, proporzioni
    //               dell'immagine rispettate; aperta sopra e sotto (si ripete).
    //   Cube     -- la stessa immagine sulle sei facce, ognuna piatta: un'immagine
    //               qualsiasi non si deforma.
    //   Poincare' Ball -- il cielo dello spazio iperbolico: l'immagine, come in
    //               Sphere, sta sul bordo all'infinito della palla di Poincare'
    //               (raggio 1 attorno all'origine dell'ambiente, quella dei
    //               preset H3), vista dalla camera come da un punto DENTRO la
    //               palla, lungo le geodetiche. Al centro e' Sphere; verso il
    //               bordo il cielo si deforma e la zona di bordo piu' vicina
    //               riempie la vista. Qui anche la traslazione della camera conta.
    // I valori sono quelli che lo shader legge (vedi bgBaseUV): non riordinare.
    // Nessun rebuild: la scelta viaggia nell'UBO dello sfondo (vedi render()).
    enum BgSkyMode { BgFixed = 0, BgSphere = 1, BgCylinder = 2, BgCube = 3, BgPoincare = 4 };
    // Nome nel JSON dei record ("background"/"skyMode"). Parole e non numeri: il
    // file resta leggibile e sopravvive a un riordino dell'enum. Una sola tabella
    // per salvataggio e caricamento; un nome sconosciuto o assente = Fixed.
    static QString bgSkyModeName(int mode) {
        static const char *names[] = { "fixed", "sphere", "cylinder", "cube", "poincare" };
        return (mode >= BgFixed && mode <= BgPoincare) ? QString(names[mode]) : QString("fixed");
    }
    static int bgSkyModeFromName(const QString &name) {
        for (int m = BgFixed; m <= BgPoincare; ++m)
            if (name.compare(bgSkyModeName(m), Qt::CaseInsensitive) == 0) return m;
        return BgFixed;
    }
    void setBackgroundSkyMode(int mode) { if (m_bgSkyMode == mode) return; m_bgSkyMode = mode; update(); }
    int backgroundSkyMode() const { return m_bgSkyMode; }
    // La forma con cui lo sfondo si disegna: in una scena H3 sempre la
    // palla di Poincare', il cielo vero di H3 (il bordo all'infinito visto dalla
    // camera); la scelta dell'utente resta in m_bgSkyMode e torna fuori da H3.
    // (In S3 lo sfondo a texture non si dipinge: backgroundTextureDrawable.)
    int effectiveBackgroundSkyMode() const { return m_hyperbolic ? int(BgPoincare) : m_bgSkyMode; }
    // LO SFONDO A TEXTURE SI DIPINGE ovunque tranne che in S3, in tutte le
    // viste (decisione dell'utente, 2026-12-07; dal 2026-12-03 al 2026-12-07 si
    // dipingeva nella carta ortogonale, dietro le due palle). Da dentro ogni
    // raggio torna alla camera e finisce nella nebbia, la stereografica porta
    // S3 su tutto lo spazio, e la carta ortogonale resta vuota come la vista da
    // fuori di H3. La texture resta accesa e si salva: torna fuori da S3, e il
    // dock la mostra spenta (MainWindow::targetTextureOn).
    bool backgroundTextureDrawable() const { return !m_spherical; }
    // Stato GLOBALE della texture di superficie (quello che le parti senza
    // texture propria ereditano).
    bool isTextureEnabled() const { return m_obj->textureEnabled; }
    void loadBackgroundScript(const QString &scriptCode);

    void setTextureCode(const QString& code);
    void setDisplacementCode(const QString& code);

    bool validateAndApplyTextureDisplacement(const QString &texCode, const QString &dispCode);


    // ==========================================================
    // 2D FLAT VIEW
    // ==========================================================
    void setFlatView(bool active);
    bool isFlatView() const { return m_isFlatView; }
    // Passando da Superficie (0) a Sfondo (1) si abbandona l'editing della
    // texture della parte attiva: va fissata prima, o resta nei membri globali.
    // Tornando su Superficie si ricarica quella della parte.
    // Il commit SOLO in vista 2D, come in setActiveMeshPart: fuori dalla vista
    // 2D il buffer non segue ne' la mesh selezionata ne' il preset caricato, e
    // contiene l'inquadratura di chissa' quale texture precedente. Scriverlo
    // sulla parte attiva la corrompeva -- lo faceva ogni Save di un record (che
    // passa da Sfondo per leggerne lo zoom): la mesh 0 di Brieskorn-Pham (3,5)
    // prendeva lo zoom 0.57 della texture di Clifford Labyrinth aperto prima.
    // Le modifiche vere passano dai setFlat*(), che fanno il commit da se'.
    void setFlatViewTarget(int target) {
        if (target == m_flatViewTarget) { update(); return; }
        if (m_isFlatView) commitFlatTransformToActivePart();
        m_flatViewTarget = target;
        loadFlatTransformFromActivePart();
        update();
    }
    // 0 = texture di superficie, 1 = sfondo, 2 = texture del bordo: su cosa
    // agiscono zoom, pan e rotazione 2D (getFlat*/setFlat*) e cosa mostra la
    // vista 2D. Lo legge il test degli scenari.
    int flatViewTarget() const { return m_flatViewTarget; }
    float getFlatZoom() const;
    void setFlatZoom(float z);
    float getFlatRotation() const;
    void setFlatRotation(float angle);
    void addFlatRotation(float angle);
    void rotateFlat90();
    QVector2D getFlatPan() const;
    // Inquadratura dello SFONDO senza passare dal bersaglio della vista 2D (la
    // legge il Save: prima commutava il bersaglio avanti e indietro).
    float backgroundZoom() const { return m_bgZoom; }
    QVector2D backgroundPan() const { return m_bgPan; }
    float backgroundRotation() const { return m_bgRotation; }
    // Inquadratura dello sfondo scritta dalla scena (load, record, script).
    void setBackgroundFraming(float zoom, const QVector2D &pan, float rotation)
    { m_bgZoom = zoom; m_bgPan = pan; m_bgRotation = rotation; }
    // Colori della texture di sfondo (u_col1/u_col2 della sua copia dell'UBO).
    void setBackgroundTexColors(const QColor &c1, const QColor &c2)
    {
        m_bgTexCol1 = QVector3D(c1.redF(), c1.greenF(), c1.blueF());
        m_bgTexCol2 = QVector3D(c2.redF(), c2.greenF(), c2.blueF());
        m_bgTexColorsSet = true;
    }
    // PROPORZIONI DELLA VISTA INTERA, larghezza/altezza della vista A DOCK
    // CHIUSI: le scrive MainWindow (updateFullViewAspect) a ogni cambio di
    // misura della vista. Servono alle texture PROCEDURALI mostrate a schermo
    // intero -- lo sfondo in modalita' fissa (bgBaseUV) e la vista 2D di
    // superficie e bordo (buildTextureFunction): il loro dominio e' alto 1 e
    // largo quanto queste proporzioni, come un'immagine fatta per la vista
    // intera. Giusta a dock chiusi, stretta con un dock aperto: lo stesso
    // comportamento delle immagini, che si stirano sulla vista. Prima il
    // dominio era il quadrato [0,1]^2 stirato sulla vista: giusto solo con la
    // vista quasi quadrata (un dock aperto), allungato a dock chiusi
    // (segnalato dall'utente, 11-11).
    void setFullViewAspect(float aspect) { if (m_fullViewAspect == aspect) return; m_fullViewAspect = aspect; update(); }
    float fullViewAspect() const { return m_fullViewAspect; }
    // La larghezza di quel dominio: le proporzioni della vista intera, o quelle
    // della vista corrente finche' MainWindow non le ha scritte.
    float fullViewTextureWidth() const;
    void setFlatPan(float x, float y);
    // LO SCORRIMENTO DELLA TEXTURE COL MOUSE in vista 2D (tasto destro): la
    // texture segue il puntatore di (dx, dy) pixel della vista, a ogni zoom e
    // rotazione e su ogni bersaglio (superficie, sfondo, bordo). Falso fuori
    // dalla vista 2D o senza spostamento.
    bool panFlatOnScreen(float dx, float dy);
    // Il dominio della texture in vista 2D e' quello di uno SCRIPT (alto 1,
    // largo fullViewTextureWidth) o di un'IMMAGINE (stirata sulla vista, 1 x 1)?
    // Le stesse scelte del generatore degli shader (textureCodeIsImageOnly).
    bool flatTextureIsScript() const;

    // TRASFORMAZIONE 2D GLOBALE della texture di superficie, per la PERSISTENZA.
    // I getFlat*() qui sopra espongono il buffer di lavoro della vista 2D (lo usa
    // inputhandler per il trascinamento incrementale), che durante l'editing di
    // una fascia contiene l'inquadratura di QUELLA. Il preset deve invece salvare
    // quella della superficie, o riaprendolo l'ultima fascia toccata imporrebbe
    // il proprio zoom a tutte le altre.
    float globalTexZoom() const { return m_obj->globalTexZoom; }
    float globalTexRotation() const { return m_obj->globalTexRotation; }
    QVector2D globalTexPan() const { return m_obj->globalTexPan; }
    void setGlobalTexTransform(float zoom, const QVector2D &pan, float rotation) {
        m_obj->globalTexZoom = zoom;
        m_obj->globalTexPan = pan;
        m_obj->globalTexRotation = rotation;
        // In ambito "All" il buffer di lavoro E' la trasformazione globale:
        // tenerli allineati evita che il load di un preset lasci la vista 2D
        // sull'inquadratura precedente.
        if (m_obj->activeMeshPart < 0) {
            m_flatZoom = zoom;
            m_flatPan = pan;
            m_flatRotation = rotation;
        }
        update();
    }

    // Trasferimento della trasformazione 2D (zoom/pan/rotazione della texture)
    // fra i membri globali e la parte di mesh attiva. Sono il perno del
    // per-mesh: senza il commit la trasformazione resta globale e finisce nel
    // blocco UBO di TUTTE le parti (e dell'ambito All).
    void commitFlatTransformToActivePart();
    void loadFlatTransformFromActivePart();


    // ==========================================================
    // CAMERA 3D & 4D STATE
    // ==========================================================
    void set4DLighting(bool enable);
    void setLightingMode4D(int mode);
    bool is4DActive(const SurfaceObject &o) const;
    // Sull'oggetto selezionato: per chi sta fuori da GLWidget (MainWindow,
    // test). Dentro GLWidget si passa sempre l'oggetto in modo esplicito.
    bool is4DActive() const { return is4DActive(*m_obj); }

    void setRotation4D(float o, float p, float ps);
    // Sposta la quota del piano di sezione (Cross Section). Cumulativo.
    void moveCrossSectionP(float delta) { m_crossSectionP += delta; update(); }
    float crossSectionP() const { return m_crossSectionP; }
    // Valore ASSOLUTO, per il caricamento di un preset: moveCrossSectionP e'
    // incrementale (i tasti di spostamento) e non puo' ripristinare una posizione
    // salvata senza conoscere quella corrente.
    void setCrossSectionP(float p) { m_crossSectionP = p; update(); }
    float getOmega() const { return shownAngles4D(*m_obj).x(); }
    float getPhi() const { return shownAngles4D(*m_obj).y(); }
    float getPsi() const { return shownAngles4D(*m_obj).z(); }

    void setCameraPosAndDirection3D(const QVector3D& pos, const QVector3D& target, float roll);
    void setCameraFrom4DVectors(const QVector4D &pos4D, const QVector4D &target4D, const QVector4D &up4D);
    // Handoff camera tra path 3D<->4D: cattura la camera CORRENTE e per i primi
    // tick del nuovo path fonde (smoothstep) la vista catturata con quella del
    // path, evitando il teletrasporto al cambio. Chiamato dai Departure quando
    // l'ALTRO path era attivo al click.
    void beginPathHandoff();

    // anchor: dove sta il puntatore (rotella, pinch), in pixel della vista;
    // lo usa solo lo zoom della carta ortogonale di S3 (zoomSphericalChart).
    void zoomCamera(float delta, std::optional<QPointF> anchor = std::nullopt);
    void addCameraRotation(float dYaw, float dPitch);
    // Inquadratura e orientamento neutri (salvavita sulle distanze 3D e 4D),
    // FOV 45: la vista di partenza del reset di scena.
    void resetTransformations();

    // LE DUE META' DELLA POSA, che il tasto RESET rimette separatamente.
    // Inquadratura: camera 3D (la posizione e' anche lo zoom: rotella e tasti
    // Forward/Backward la spostano), osservatore 4D e quota della sezione.
    // Orientamento: cio' che muovono le rotazioni (quaternione dell'oggetto e
    // angoli 4D). Il FOV non e' qui: lo governa MainWindow::applyCameraFov.
    struct Framing {
        QVector3D cameraPos = QVector3D(0.0f, 0.0f, 4.0f);
        float yaw = 0.0f, pitch = 0.0f, roll = 0.0f;
        QVector4D observerPos = QVector4D(0.0f, 0.0f, 0.0f, 4.0f);
        float crossSectionP = 0.0f;
    };
    struct Orientation {
        QQuaternion rotation;
        // Mai zero secco: offset contro lo z-fighting in 4D. Deve combaciare col
        // valore usato all'avvio e nel guard di onStartClicked (0.0001): un 0.1
        // introdurrebbe una rotazione XW/YW/ZW reale che, proiettata 4D->3D,
        // deforma in modo asimmetrico le superfici con componente P.
        float omega = 0.0001f, phi = 0.0001f, psi = 0.0001f;
        // Il quaternione e' voluto (record, mouse): il primo Departure non lo
        // neutralizza (neutralizeDefaultRotationForPath).
        bool userRotated = false;
    };
    Framing framing() const;
    Orientation orientation() const;
    // Rimettono una posa. resetFraming torna anche alla vista libera (fuori
    // dalla modalita' path, pan e memorie per modalita' azzerati): un path in
    // corsa si riprende la camera al suo tick.
    void resetFraming(const Framing &f);
    void resetOrientation(const Orientation &o);
    // Di un oggetto qualunque della scena (2.0): il RESET di tutta la scena
    // rimette ogni oggetto alla sua posa d'apertura senza selezionarlo.
    Orientation objectOrientation(int index) const;
    void setObjectOrientation(int index, const Orientation &o);
    // Gli orologi di UN oggetto all'origine (geometria, texture, fasce, bordo):
    // il RESET dell'oggetto selezionato. resetAllClocks e' quello della scena.
    void resetObjectClocks(int index);
    // Qualche orologio (di un oggetto qualunque, o dello sfondo) e' avanzato
    // dall'origine: il RESET dei moti cambierebbe qualcosa.
    bool anyClockAdvanced() const;
    // Lo stesso per UN oggetto (gli orologi che azzera resetObjectClocks).
    bool objectClocksAdvanced(int index) const;
    void virtualMove(MoveDir dir, float speed3D, float speed4D);

    // SCENA IPERBOLICA: lo spazio della scena e' H3 e la camera e' una
    // sua isometria (hyperbolicspace.h), composta in double passo dopo passo.
    // La accende e la spegne MainWindow col tasto Scene (e col cambio di spazio,
    // MainWindow::switchSceneSpace); accenderla porta la camera a 4 unita' dal
    // centro della scena, e ogni oggetto gia' compilato si ricompila con lo
    // shader dello spazio nuovo. In H3 rotella, pinch e tasti
    // del dock 3D muovono la camera nel SUO riferimento (avanti = lungo la
    // geodetica di vista), il trascinamento gira il mondo attorno al centro
    // della scena, cielo compreso: il cielo e' il bordo all'infinito di H3.
    void setHyperbolicSpace(bool on);
    bool hyperbolicSpace() const { return m_hyperbolic; }
    const H3::Matrix &hyperbolicCamera() const { return m_h3Camera; }
    // SCENA SFERICA: lo spazio della scena e' S3 (sphericalspace.h), visto da
    // dentro come H3, e la camera e' una sua isometria. La accende e la spegne
    // MainWindow col tasto Scene. Vale tutto cio' che e' scritto qui per H3
    // (rotella, pinch, tasti, trascinamento, path, raggio di curvatura): e' la
    // SCENA CURVA, una sola costruzione per i due spazi (curvedspace.h). Di S3
    // sono la doppia immagine (ogni oggetto si vede nei due versi del cerchio
    // massimo: due istanze per draw, ramo SPHERICAL degli shader, vedi
    // objectImageCount) e lo spazio finito: la camera non ha una distanza
    // massima dal centro, e un raggio torna alla camera dopo 2 pi raggi.
    void setSphericalSpace(bool on);
    bool sphericalSpace() const { return m_spherical; }
    // La scena e' H3 o S3.
    bool curvedSpace() const { return m_hyperbolic || m_spherical; }
    // LA SCENA CURVA ACCESA (H3 o S3; fuori da tutte e due, H3): la camera, la
    // camera d'apertura, il raggio di curvatura, coi significati scritti qui
    // sotto per H3. Le funzioni col nome di H3 restano di H3 (la guida libera e i
    // test le usano nelle scene H3).
    const Space4::Matrix &curvedCamera() const { return m_spherical ? m_s3Camera : m_h3Camera; }
    // Il near della prospettiva da dentro, in raggi (render; ne dipende il
    // raggio della camera negli urti, driveCurvedRadius).
    double curvedNearPlane() const;
    // La camera di una scena H3 o S3 riaperta da file (MainWindow::applyCurvedSceneJson),
    // dopo il raggio di curvatura, che la riscalerebbe. Rifiuta (false) cio' che
    // non e' un'isometria o sta oltre la distanza massima dal centro. E' anche
    // la camera d'apertura della scena.
    bool setCurvedCamera(const Space4::Matrix &camera);
    Space4::Matrix curvedStartCamera() const;
    void setCurvatureRadius(double radius);
    double curvatureRadius() const { return 1.0 / curvedK(); }
    // Il raggio di partenza di ogni scena S3: la camera d'avvio, a 4 unita'
    // dal centro, sta a 1 raggio (57 gradi). Col 2 di H3 starebbe a 2 raggi,
    // oltre l'equatore (pi / 2), dove gli oggetti tornano a ingrandirsi.
    static constexpr double kS3DefaultCurvatureRadius = 4.0;
    // LA NEBBIA DI S3 (surface.frag, sphericalFog; richiesta dell'utente,
    // 2026-12-01): la densita' per raggio di curvatura lungo il raggio di luce.
    // Del raggio che arriva da distanza d passa exp(-densita' d), il resto e'
    // il colore di fondo della scena, che in S3 e' tutto il cielo (lo sfondo
    // non si dipinge). 0 = niente nebbia. Ogni scena S3 parte dal default:
    // l'oggetto al centro visto dalla camera d'avvio (1 raggio) ne passa
    // 0.74, la sua altra immagine (2 pi - 1) 0.21. Il cursore Fog del dock
    // Objects arriva a kS3MaxFogDensity (a pi resta lo 0.2 per mille).
    static constexpr double kS3DefaultFogDensity = 0.3;
    static constexpr double kS3MaxFogDensity = 2.0;
    void setSphericalFogDensity(double density);
    double sphericalFogDensity() const { return m_s3FogDensity; }
    // LA CAMERA D'APERTURA di H3, a cui la riporta il RESET View (resetFraming):
    // quella d'avvio (setHyperbolicSpace) o del file (setCurvedCamera),
    // riportata al raggio di curvatura di adesso restando dov'era in unita'
    // della scena, come fa il cursore del raggio con la camera.
    H3::Matrix hyperbolicStartCamera() const;
    // LA STESSA CAMERA IN R3 E IN H3, per il cambio di spazio di una scena
    // avviata (MainWindow::switchSceneSpace). Il riferimento della camera
    // (camera -> mondo: colonne lato, alto, indietro e la posizione), in unita'
    // della scena. In H3 la posizione e' quella della carta esponenziale nel
    // centro, come per gli oggetti, e l'orientamento quello portato dal centro
    // lungo la geodetica (curvedCameraRotation): una camera che guarda il
    // centro lo guarda anche nell'altro spazio, e andata e ritorno torna quella
    // di prima. In H3 la camera sta entro la distanza massima dal centro.
    // cameraPlacement: la camera di adesso, nello spazio di adesso (in R3 libera
    // o del path); hyperbolicPlacement: una camera di H3 col raggio di adesso.
    QMatrix4x4 cameraPlacement() const;
    QMatrix4x4 hyperbolicPlacement(const H3::Matrix &camera) const { return curvedPlacement(camera); }
    // Lo stesso nella scena curva accesa (H3 o S3).
    QMatrix4x4 curvedPlacement(const Space4::Matrix &camera) const;
    // IL RIFERIMENTO DELLA CAMERA DEL PATH 3D NELLE COORDINATE DELLE SUE
    // EQUAZIONI: la posa grezza (X, Y, Z, R al tempo dell'ultimo tick), prima
    // del riferimento di un oggetto (cameraPathFrame) e della scivolata
    // d'avvio. Colonne: lato, alto, indietro, posizione. E' cio' che serve per
    // modellare la traiettoria col mouse (MainWindow::pathScreenAxes): gli assi
    // dello schermo scritti nelle stesse coordinate dei campi, esatti anche con
    // un riferimento mobile o girato (la sua posa e' rigida: lascia gli assi
    // come sono). Falso senza una posa del path, o se e' degenere.
    bool rawPathPlacement(QMatrix4x4 *placement) const;
    // LE EQUAZIONI DEL PATH 4D CAMBIANO DI COLPO (Invio su un campo a path in
    // corsa, Departure dopo una modifica da fermo, RESET della traiettoria): i
    // prossimi fotogrammi prendono l'alto della traiettoria nuova, come alla
    // partenza, senza confrontarlo con quello della traiettoria di prima (vedi
    // l'anti-ribaltamento in setCameraFrom4DVectors). I cambi continui (il
    // mouse sulla traiettoria, le costanti) confrontano come sempre.
    void markPathUpJump() { m_pathUpJumpFrames = 2; }

    // LA TRAIETTORIA DEL PATH MODELLATA COL MOUSE (vedi pathreshape.h). Col
    // tasto MOUSE: PATH il trascinamento sinistro ruota la traiettoria (con
    // Maiuscole, nel path 4D, verso W), il destro la sposta, la rotella la
    // scala, a path in corsa o fermo: InputHandler lo chiede qui e MainWindow
    // riscrive i campi. Il cancello lo decide MainWindow (MOUSE: PATH, la
    // camera su un path, ambiente selezionato, niente REC); chiuso, il mouse e'
    // quello di sempre (bloccato a path in corsa).
    enum PathReshapeGesture { ReshapeRotate, ReshapeRotateW, ReshapeTranslate, ReshapeScale };
    void setPathReshapeGate(std::function<bool()> gate) { m_pathReshapeGate = std::move(gate); }
    bool pathReshapeActive() const { return m_pathReshapeGate && m_pathReshapeGate(); }
    // dx, dy: pixel del trascinamento; per la rotella dy e' il suo angleDelta.
    void requestPathReshape(PathReshapeGesture gesture, float dx, float dy) { emit pathReshapeRequested(gesture, dx, dy); }

    // LO ZOOM DEL VOLUME (tasto 3D Texture del dock Script; chiesto dall'utente,
    // 2026-12-13): acceso, rotella, pinch e grilletti del pad cambiano la Scale
    // del volume del selezionato invece di muovere la camera o l'oggetto. Anche
    // a path in corsa e durante la guida. Il valore lo tiene MainWindow.
    void setVolumeZoomMode(bool on) { m_volumeZoomMode = on; }
    bool volumeZoomMode() const { return m_volumeZoomMode; }
    void requestVolumeZoom(float factor) { emit volumeZoomRequested(factor); }

    // LA GUIDA LIBERA (cameradrive.h). A DRIVE acceso (il cancello, che
    // decide MainWindow) InputHandler scrive i comandi del mouse e dei tasti in
    // `controls`, invece di girare la scena; CameraDrive li legge a ogni passo.
    // Esc chiede di spegnerla (driveExitRequested).
    void setDriveControls(DriveControls *controls, std::function<bool()> gate)
    {
        m_driveControls = controls;
        m_driveGate = std::move(gate);
    }
    bool driveActive() const { return m_driveControls && m_driveGate && m_driveGate(); }
    DriveControls *driveControls() const { return m_driveControls; }
    void requestDriveExit() { emit driveExitRequested(); }
    // GLI URTI DELLA GUIDA (glwidget_drive.cpp, drivecollision.h): dove arriva la
    // camera, sfera di raggio `radius`, che da `from` vuole spostarsi di `move`,
    // scivolando sulle superfici lette dalla sonda; *contact = ha toccato. E la
    // distanza della superficie piu' vicina (scenari).
    QVector3D slideDriveCamera(const QVector3D &from, const QVector3D &move, float radius,
                               bool *contact = nullptr) const;
    float driveSurfaceDistance(const QVector3D &p) const;
    // In H3 e in S3: lo spostamento della camera `camera` nel suo riferimento
    // (raggi di curvatura), scivolando sulle superfici; e la distanza della
    // superficie piu' vicina dalla camera di adesso, in unita' della scena (scenari).
    QVector3D slideDriveCameraCurved(const Space4::Matrix &camera, const QVector3D &step, bool *contact = nullptr);
    float driveSurfaceDistanceCurved();
    // I TASTINI A TOCCO della guida sulla vista (CameraDrive::touchButtonRect):
    // quanti ce ne sono (0 = nessuno, 4 urti, inerzia, + e -, 6 anche W). Li disegna
    // MainWindow; il tocco li trova qui (InputHandler), perche' su iOS un widget
    // figlio della vista il tocco non lo riceve.
    void setDriveTouchButtons(int count) { m_driveTouchButtons = count; }
    int driveTouchButtons() const { return m_driveTouchButtons; }
    // Gli urti ci sono su questo dispositivo: la sonda e' un compute shader.
    bool driveCollisionsAvailable() const;
    // La camera e' della guida: i piani near/far non seguono piu' la sola
    // distanza dal centro della scena (render), che volando vicino al centro
    // stringeva il far fino a tagliare gli oggetti a qualche unita'.
    void setDriveCamera(bool on) { if (m_driveCamera != on) { m_driveCamera = on; update(); } }
    void resetDriveCarry();   // la guida riparte: nessuna posa di prima (driveCarry)
    // La camera di H3 o di S3 scritta dalla guida (non e' quella d'apertura, che resta).
    void setDriveCurvedCamera(const Space4::Matrix &camera);
    // Oltre questa distanza dal centro (in raggi) la camera di H3 non va.
    static double maxHyperbolicCameraDistance();
    // La W dell'osservatore 4D (e della camera 4D, che fuori dal path 4D
    // coincide), come i tasti P+/P-: va nell'UBO, la mesh non cambia.
    void setObserverW(float w) { m_observerPos.setW(w); m_cameraPos4D.setW(w); update(); }
    // La camera libera euclidea (posizione, yaw, pitch, roll) e il suo
    // riferimento, nei due versi. La camera libera non arriva dappertutto: il
    // suo alto e' (-sin roll, cos roll, 0), nel piano xy, quindi guardando in
    // orizzontale nel piano xy l'alto non puo' essere z, ed e' proprio la
    // camera che lasciano i path (alto lungo z) e che salvano le scene Torus
    // Ride e Torus World; e il pitch si ferma a 89 gradi. placementFraming da'
    // allora la piu' vicina (girata fino a 90 gradi: il caso segnalato
    // dall'utente, 2026-11-16), e freeCameraReaches dice se e' esatta.
    // Osservatore 4D e taglio restano quelli di base.
    static QMatrix4x4 framingPlacement(const Framing &f);
    static Framing placementFraming(const QMatrix4x4 &placement, const Framing &base);
    static bool freeCameraReaches(const QMatrix4x4 &placement);
    // LA CAMERA EUCLIDEA DA UN RIFERIMENTO, ESATTA: libera se la camera libera
    // ci arriva; se no come a path fermo (m_isPathFollowing, lo stato in cui un
    // path lascia la camera in R3), con l'alto esplicito e il bersaglio sulla
    // linea di vista, alla distanza del centro della scena; yaw e pitch quelli
    // della vista, cosi' rotella e tasti vanno dove si guarda.
    void setEuclideanCameraPlacement(const QMatrix4x4 &placement);
    // La camera nello spazio nuovo, a spazio gia' cambiato (in H3 dopo il
    // raggio di curvatura, che decide dove arriva in raggi): quella data (in
    // R3 setEuclideanCameraPlacement); con un path della camera in corsa la sua
    // posa, riapplicata nello spazio nuovo (applyCameraPathPose), e il path continua.
    void carryCameraTo(const QMatrix4x4 &camera);
    // LA CAMERA NEL CAMBIO DI SPAZIO (decisione dell'utente, 2026-12-06): da
    // S3, dove la grandezza apparente quasi non cala con la distanza, un
    // oggetto ben visibile diventava minuscolo in R3 e spariva in H3. La
    // distanza dal centro cambia perche' cio' che sta al centro abbia sullo
    // schermo la stessa grandezza: resta la larghezza di un fascio di raggi a
    // quella distanza, per unita' d'angolo (R3 d, H3 R sinh(d / R), S3
    // R |sin(d / R)|; in S3 al piu' R, l'equatore: niente vi appare piu'
    // piccolo). Direzione e assi restano. Raggi in unita' della scena (in R3
    // non contano). Andata e ritorno fra R3 e H3 tornano esatti; da S3 oltre
    // l'equatore si torna dal lato vicino.
    enum class SpaceKind { Flat, Hyperbolic, Spherical };
    static double distanceKeepingCentreSize(double d, SpaceKind from, double fromRadius, SpaceKind to,
                                            double toRadius);
    static QMatrix4x4 placementKeepingCentreSize(const QMatrix4x4 &placement, SpaceKind from, double fromRadius,
                                                 SpaceKind to, double toRadius);
    // In H3 (e in S3): la camera d'apertura del RESET View, da un riferimento.
    void setHyperbolicStartPlacement(const QMatrix4x4 &start) { setCurvedStartPlacement(start); }
    void setCurvedStartPlacement(const QMatrix4x4 &start);
    // IL RAGGIO DI CURVATURA della scena H3, in unita' della scena: le
    // lunghezze di H3 sono in raggi di curvatura, e un'unita' della scena
    // (passi della camera, posizioni e grandezze degli oggetti) ne vale
    // 1 / raggio. Cambiandolo, oggetti e camera restano dove sono in unita'
    // della scena (la camera entro la distanza massima dal centro): cambia solo
    // quanto e' curvo lo spazio. Verso l'infinito si torna a R3. Ogni scena H3
    // parte dal default (setHyperbolicSpace): 2, cosi' la camera d'avvio (4
    // unita') sta a 2 raggi e la geometria si vede subito (a 5 l'utente non
    // vedeva differenze con R3; a 1 gli oggetti d'ingresso erano puntini).
    static constexpr double kH3DefaultCurvatureRadius = 2.0;
    void setHyperbolicCurvatureRadius(double radius);
    double hyperbolicCurvatureRadius() const { return 1.0 / m_h3RadiiPerSceneUnit; }
    // IL RETICOLO DELLA SCENA: in H3 il {4,3,5}, le pareti di H3, cubi con
    // angoli diedri di 72 gradi, cinque attorno a ogni spigolo
    // (H3::honeycomb435), il cui lato e' di H3, non della scena: sempre 1.617
    // raggi di curvatura. In una scena 3D il {4,3,4}, il suo gemello piatto:
    // cubi con quattro attorno a ogni spigolo, col lato in unita' della scena
    // (setFlatLatticeSide). Acceso, densita', spessore e colore sono della
    // scena, condivisi dai due spazi (decisione dell'utente, 2026-11-16): il
    // cambio di spazio li porta con se'. Spento di default; ogni scena riparte
    // coi default (resetSceneLattice). Spigoli come tubi (geodetici in H3),
    // disegnati a istanze attorno alla cella che contiene la camera.
    void setSceneLattice(bool on);
    bool sceneLattice() const { return m_sceneLattice; }
    // Si vede: acceso, in una scena (R3, 4D, H3 o S3). In S3 uno dei quattro reticoli regolari (S3::regularLattice,
    // di default il {4,3,3}, l'ipercubo: otto cubi con angoli diedri di 120
    // gradi, tre attorno a ogni spigolo, lato pi / 3 raggi). E' finito: si
    // disegna tutto, ogni spigolo con le sue due immagini come gli oggetti; la
    // sua densita' ne divide le celle (sphericalLatticeSubdivisions).
    bool sceneLatticeShown() const { return m_sceneLattice && (m_hyperbolic || m_spherical || m_scene3D || m_scene4D); }
    // IL RETICOLO DI UNA SCENA 4D (richiesta dell'utente, 2026-12-23): un
    // IPERCUBO centrato nel centro della scena, diviso in n^4 celle: un pezzo
    // del {4,3,3,4}, il {4,3,4} con una dimensione in piu'. Non riempie lo
    // spazio come in R3: proiettato sarebbe un groviglio. Suoi sono il lato
    // dell'ipercubo intero, in unita' della scena (Size), e le parti n (una
    // tacca di Density ciascuna; 4 sono 2000 spigoli, di piu' non si legge);
    // il resto e' della scena. Gira con le rotazioni 4D della scena e del path,
    // come gli oggetti. Chiavi "latticeSide" e "latticeSubdivisions" del blocco
    // r4. Il lato di default lo tiene davanti all'osservatore 4D (P = 4)
    // comunque giri: i vertici distano dal centro quanto il lato.
    static constexpr int kHyperLatticeMaxParts = 4;
    static constexpr int kHyperLatticeDefaultParts = 2;
    static constexpr double kHyperLatticeDefaultSide = 2.0;
    void setHyperLatticeParts(int parts);
    int hyperLatticeParts() const { return m_hyperLatticeParts; }
    void setHyperLatticeSide(double sceneUnits);
    double hyperLatticeSide() const { return m_hyperLatticeSide; }
    // Il raggio dei tubi in 4D, prima della proiezione: lo spessore della
    // scena, al piu' un quinto del lato di una cella (come in S3).
    double hyperLatticeTubeRadius() const {
        return std::min(m_sceneLatticeThickness, 0.2 * m_hyperLatticeSide / m_hyperLatticeParts);
    }
    // IL RETICOLO DI S3 (richiesta dell'utente, 2026-12-01): quale dei
    // quattro regolari (il menu Cells del pannello; chiave "latticeCells" del
    // blocco s3: 8, 24, 120, 600). Ogni scena S3 riparte dal {4,3,3}.
    void setSphericalLatticeTiling(S3::Tiling tiling);
    S3::Tiling sphericalLatticeTiling() const { return m_s3Tiling; }
    // LA DENSITA' DI S3 (decisione dell'utente, 2026-12-02): in quante parti
    // si divide ogni spigolo delle celle, da 1 (il reticolo regolare) a
    // sphericalLatticeMaxSubdivisions; ogni scena S3 parte da
    // kS3DefaultLatticeSubdivisions. E' DI S3,
    // non la densita' della scena (sceneLatticeDensity, la portata di H3 e R3):
    // in S3 quella non conta, e il cambio di spazio non porta l'una nell'altra
    // (misurano cose diverse). Chiave "latticeSubdivisions" del blocco s3.
    // La richiesta resta com'e' cambiando reticolo; quella disegnata
    // (sphericalLatticeSubdivisions) e' la piu' vicina che il reticolo di
    // adesso ammette: entro il suo massimo, i cubi solo in parti dispari (con
    // n pari i piani per il centro della cella sono pareti, e gli assi della
    // scena, dove sta e guarda la camera d'avvio, sono spigoli: la camera
    // finiva dentro un tubo), i dodecaedri mai divisi.
    // IL DEFAULT E' 3 (segnalazione dell'utente, 2026-12-02: acceso, il
    // reticolo non si vedeva): dalla camera d'avvio gli spigoli del {4,3,3}
    // regolare stanno tutti ad almeno 45 gradi dall'asse di vista, ai bordi
    // dello schermo o fuori; diviso in 3 e' il meno fitto che si vede in mezzo.
    static constexpr int kS3DefaultLatticeSubdivisions = 3;
    void setSphericalLatticeSubdivisions(int subdivisions);
    int sphericalLatticeSubdivisions() const { return sphericalLatticeSubdivisionsFor(m_s3Tiling, m_s3Subdivisions); }
    static int sphericalLatticeSubdivisionsFor(S3::Tiling tiling, int subdivisions);
    // Il massimo, con gli spigoli entro ~16000 (~6000 sui dispositivi), due
    // immagini ciascuno: cubi 7 (8288 spigoli; solo dispari, 1 3 5 7),
    // ottaedri 5 (12000), tetraedri 3 (16560); sui dispositivi 5, 4 e 2.
    static int sphericalLatticeMaxSubdivisions(S3::Tiling tiling);
    // I LIVELLI DEL CURSORE Density in S3, una tacca per suddivisione ammessa:
    // il livello 0 e' il reticolo regolare; i cubi 1 3 5 7 (livello k: 2k + 1
    // parti), gli altri 1 2 3... (k + 1); i dodecaedri un livello solo.
    static int sphericalLatticeLevels(S3::Tiling tiling);
    static int sphericalLatticeSubdivisionsAtLevel(S3::Tiling tiling, int level);
    static int sphericalLatticeLevelOf(S3::Tiling tiling, int subdivisions);
    // Gli spigoli disegnati (una immagine), generando il reticolo se serve.
    int sphericalLatticeEdgeCount();
    // I default di una scena nuova: spento, densita' 1, colore e spessore di
    // default, il lato di R3 come il cubo centrale col raggio di default. Da
    // MainWindow::setSceneSpace a ogni scena che comincia o finisce.
    void resetSceneLattice();
    // IL LATO DEL {4,3,4} DI R3, in unita' della scena. Il cubo centrale e'
    // centrato nel centro della scena, come quello di H3.
    void setFlatLatticeSide(double sceneUnits);
    double flatLatticeSide() const { return m_flatLatticeSide; }
    static constexpr double kFlatLatticeMinSide = 0.25;
    static constexpr double kFlatLatticeMaxSide = 25.0;
    // Il lato col quale gli 8 vertici del cubo centrale di R3 stanno dove
    // stanno quelli del cubo centrale di H3 col raggio dato, letti nella carta
    // esponenziale nel centro come gli oggetti: 2 d / sqrt(3) * raggio, con d
    // la distanza dei vertici dal centro in raggi (1.226): 1.416 * raggio.
    // Il cambio di spazio H3 -> R3 lo usa (decisione dell'utente, 2026-11-16):
    // gli angoli del cubo centrale restano fermi, gli spigoli si raddrizzano.
    // Da S3 (spherical) lo stesso col cubo centrale del {4,3,3}, i cui
    // vertici distano pi / 3: 1.209 * raggio.
    static double flatLatticeSideForRadius(double curvatureRadius, bool spherical = false);
    // Fin dove arriva il {4,3,4} con la densita' di adesso: dal centro della
    // cella della camera, in lati (gli spigoli disegnati) e in unita' della scena.
    double flatLatticeReachSides();
    double flatLatticeReach() { return flatLatticeReachSides() * m_flatLatticeSide; }
    int flatLatticeDrawnEdges();
    int flatLatticeEdgeCount();
    // Gli spigoli del pezzo del modo attuale (prospettiva o vista da fuori).
    int hyperbolicLatticeEdgeCount();
    // LA DENSITA' DEL RETICOLO: quanta parte se ne disegna, da 0 (il solo cubo
    // attorno alla camera; nella vista da fuori di H3 quello centrale) a 1
    // (tutto il pezzo, il default). Si disegnano gli spigoli che stanno entro
    // una distanza dal centro della cella (hyperbolicLatticeReach, in raggi di
    // curvatura; flatLatticeReach in R3). Ogni scena riparte da 1. Conteggi e
    // reach generano il pezzo del modo attuale se ancora non c'e'. In S3 non
    // conta (la densita' di S3 e' sphericalLatticeSubdivisions): resta della
    // scena, per H3 e R3.
    void setSceneLatticeDensity(double t);
    double sceneLatticeDensity() const { return m_sceneLatticeDensity; }
    // IL COLORE DEL RETICOLO: il colore base delle pareti, indipendente dallo
    // sfondo e dalla superficie dell'ambiente (chiave "latticeColor" del blocco
    // h3 della scena, o r3 in una scena 3D). Resta illuminato: e' il colore
    // prima della luce, come gli oggetti. Ogni scena riparte dal default.
    void setSceneLatticeColor(const QColor &c);
    QColor sceneLatticeColor() const { return m_sceneLatticeColor; }
    // Il colore di prima (0.78, 0.80, 0.86) a 8 bit, come lo scrive #rrggbb:
    // salvato e riaperto resta identico.
    static QColor defaultSceneLatticeColor() { return QColor(199, 204, 219); }
    // LO SPESSORE DEL RETICOLO: il raggio dei tubi in unita' della scena
    // (richiesta dell'utente, 2026-11-15), che il raggio di curvatura non
    // cambia; le celle invece si', il {4,3,5} esiste solo col suo lato in
    // raggi. I vertici hanno una sfera dello stesso raggio, che chiude i giunti
    // dei 12 spigoli quando il tubo e' spesso (in R3 dei 6). Chiave
    // "latticeThickness" del blocco h3 (o r3); ogni scena riparte dal default.
    void setSceneLatticeThickness(double sceneUnits);
    double sceneLatticeThickness() const { return m_sceneLatticeThickness; }
    // Lo spessore va da 0.005 a 0.5 unita' della scena, A LIVELLI INTERI di
    // 0.005 (il cursore Thickness da 1 a 100; decisione dell'utente,
    // 2026-12-02). IL DEFAULT E' IL PIU' SOTTILE, il livello 1: sotto i 0.75
    // pixel i tubi si allargano e sfumano (kLatticeMinPixelRadius), e il
    // reticolo e' una trama di linee leggera anche fitto. Fino al 2026-12-02 il
    // default era 0.05 (kSceneLatticeThicknessBefore): le scene 3D salvate
    // senza la chiave lo tengono. Le scene H3 salvate prima della chiave hanno
    // kH3LatticeTubeRadius * il loro raggio, cioe' il reticolo che avevano.
    static constexpr double kH3LatticeTubeRadius = 0.025;
    static constexpr double kSceneLatticeThicknessStep = 0.005;
    static constexpr int kSceneLatticeThicknessLevels = 100;
    static constexpr double kSceneLatticeMinThickness = kSceneLatticeThicknessStep;
    static constexpr double kSceneLatticeMaxThickness = kSceneLatticeThicknessStep * kSceneLatticeThicknessLevels;
    static constexpr double kSceneLatticeDefaultThickness = kSceneLatticeMinThickness;
    static constexpr double kSceneLatticeThicknessBefore = 0.05;
    // LA GABBIA UNIFORME (richiesta dell'utente, 2026-12-23): le linee larghe
    // uguali sullo schermo a ogni distanza, come i fasci delle cellule
    // fotoelettriche, invece dei tubi in prospettiva. Nastri rivolti allo
    // schermo, tondi come tubi (piatti non piacevano, da spessi: l'utente,
    // 2026-12-23), del colore scelto senza la luce della scena (nel
    // LatticeUbo, screen.w; in S3 resta la nebbia). E' della scena come spessore e colore: la porta il
    // cambio di spazio; chiave "latticeUniform", scritta solo se accesa.
    void setSceneLatticeUniform(bool on);
    bool sceneLatticeUniform() const { return m_sceneLatticeUniform; }
    // La larghezza delle linee uniformi dallo stesso spessore: 1.5 pixel al
    // livello 1 e un quarto di pixel in piu' a livello, in una vista alta 1080.
    // In proporzione all'altezza: un'immagine o un video sono lo schermo in
    // grande (l'uscita puo' mostrarne solo una fascia, m_captureVerticalScale).
    static constexpr double kUniformLatticeWidth = 1.5;
    static constexpr double kUniformLatticeWidthStep = 0.25;
    static constexpr double kUniformLatticeViewHeight = 1080.0;
    double uniformLatticePixelRadius(const QSize &outputSize) const;
    // Il tetto del raggio del tubo, in raggi: la camera al centro della cella
    // dista 0.84 raggi dagli spigoli; oltre i tubi chiuderebbero il cubo.
    static constexpr double kH3LatticeMaxTubeRadius = 0.3;
    // Il raggio del tubo disegnato, in raggi di curvatura (col tetto), e lo
    // stesso in unita' della scena.
    double hyperbolicLatticeTubeRadius() const;
    double hyperbolicLatticeEffectiveThickness() const { return hyperbolicLatticeTubeRadius() / m_h3RadiiPerSceneUnit; }
    // Lo stesso in S3, con lo stesso tetto: la camera al centro di una cella
    // dista 0.96 raggi dagli spigoli (atan sqrt 2).
    // In S3 il tetto e' anche un quinto dello spigolo piu' corto del
    // reticolo disegnato: con le celle divise i tubi non le chiudono. Non e'
    // una semplice lettura: lo spigolo viene dal reticolo, che si genera
    // (sphericalLatticePiece) se celle o parti sono cambiate; per questo non
    // e' const, e il dock lo chiede solo a reticolo acceso.
    double sphericalLatticeTubeRadius();
    double sphericalLatticeEffectiveThickness() { return sphericalLatticeTubeRadius() / m_s3RadiiPerSceneUnit; }
    double hyperbolicLatticeReach();
    int hyperbolicLatticeDrawnEdges();
    // LA VISTA DA FUORI: in H3 la proiezione ortogonale porta fuori
    // dallo spazio, e allora si guarda il modello: la palla di Poincare' in R3
    // (geodetiche come archi di cerchio ortogonali al bordo), centrata nel
    // centro della scena, con una camera euclidea ortogonale che guarda dalla
    // parte della camera iperbolica (drag, zoom e path la muovono come in
    // prospettiva). La luce e' euclidea, sul modello.
    // IL SEMISPAZIO (Projection, il terzo posto in H3; decisione dell'utente,
    // 2026-12-10): anche lui una vista da fuori, del modello del semispazio
    // superiore di Poincare' (curvedView HalfSpace, halfSpaceProjection).
    bool hyperbolicOutsideView() const {
        return m_hyperbolic && (projectionMode == Ortho4D || projectionMode == PerspectiveWide4D);
    }
    bool hyperbolicHalfSpaceView() const { return m_hyperbolic && projectionMode == PerspectiveWide4D; }
    // La vista da fuori di una scena curva: in H3 l'ortogonale. In S3 due
    // (decisioni dell'utente, 2026-11-30 e 2026-12-01): Stereographic, la
    // proiezione stereografica dall'antipodo del centro della scena
    // (Curved::Space::toOutsideChart), tutto lo spazio tranne quel punto, con
    // la stessa camera ortogonale, ogni punto una volta sola (niente doppia
    // immagine); Orthogonal, la carta ortogonale (sphericalChartView).
    // QUALE VISTA DI UNA SCENA CURVA, in un posto solo (revisione del
    // 2026-12-02: "da fuori" in S3 sono due viste diverse, e i punti che le
    // trattano le distinguono con uno switch su questo, cosi' una vista
    // dimenticata la segnala il compilatore). None fuori dalle scene curve;
    // Inside la prospettiva da dentro; OutsideBall il modello in una palla
    // (Poincare' in H3, la stereografica in S3); TwoBalls la carta ortogonale
    // di S3, le due semisfere su due palle.
    // HalfSpace: in H3 il modello del semispazio superiore di Poincare', visto
    // da sopra di sbieco (halfSpaceProjection).
    enum class CurvedView { None, Inside, OutsideBall, TwoBalls, HalfSpace };
    CurvedView curvedView() const {
        if (m_hyperbolic) return projectionMode == Ortho4D             ? CurvedView::OutsideBall
                                 : projectionMode == PerspectiveWide4D ? CurvedView::HalfSpace
                                                                       : CurvedView::Inside;
        if (!m_spherical) return CurvedView::None;
        return projectionMode == Ortho4D             ? CurvedView::TwoBalls
               : projectionMode == PerspectiveWide4D ? CurvedView::OutsideBall
                                                     : CurvedView::Inside;
    }
    bool curvedOutsideView() const {
        return curvedView() == CurvedView::OutsideBall || curvedView() == CurvedView::TwoBalls
               || curvedView() == CurvedView::HalfSpace;
    }
    // LA VISTA DEL SEMISPAZIO DI H3 (CurvedView::HalfSpace; decisione
    // dell'utente, 2026-12-10). Dal punto P dell'iperboloide nel riferimento
    // della palla (quello della vista Orthogonal: x a destra, y in alto, z verso
    // chi guarda) il semispazio superiore (u, t, v) = (x, 1, z) / (w - y): il
    // punto all'infinito e' l'alto dello schermo della vista Orthogonal, il
    // bordo dello spazio e' il pavimento t = 0, il centro della scena sta a
    // t = 1, e le metriche sono |dH| / t. In coordinate omogenee il punto e'
    // (x, 1, z, w - y), con w - y > 0 sempre: gli shader lo passano alla
    // proiezione cosi', e la GPU taglia da se' cio' che va verso l'infinito.
    // La camera e' parallela e guarda il pavimento dall'alto, di sbieco
    // (kHalfSpaceTilt sotto l'orizzontale). LA FINESTRA viene da quella della
    // vista Orthogonal (curvedOrthoHalfHeight, curvedOutsideOffset: la
    // distanza e la posizione laterale della camera iperbolica): il punto
    // della palla sotto il suo centro va nel semispazio e la finestra si scala
    // col fattore conforme fra le due carte, 2 t / (1 - |b|^2); passando da
    // una vista all'altra cio' che sta al centro resta al centro, grande
    // uguale in larghezza (in altezza lo scorcio del pavimento).
    static constexpr double kHalfSpaceTilt = 40.0;   // gradi sotto l'orizzontale
    // La finestra: il punto del semispazio al centro (sul piano verticale
    // v = 0), la mezza altezza, il fattore conforme li' (per i gesti).
    struct HalfSpaceWindow {
        QVector3D centre;
        double half = 1.0;
        double scale = 2.0;
    };
    HalfSpaceWindow halfSpaceWindow() const;
    // La proiezione intera (ortogonale per la vista inclinata): agisce sul
    // punto omogeneo (x, 1, z, w - y). La vista inclinata da sola, dalla carta
    // all'occhio (il volume lavora nell'occhio).
    QMatrix4x4 halfSpaceProjection(float aspect) const;
    QMatrix4x4 halfSpaceView() const;
    // LA MAPPA DEL SEMISPAZIO in GLSL, una sede sola (come panoramaShaderCode),
    // per chi la disegna: mesh (la luce), reticolo, ray marching, volume, cielo.
    static const QString &halfSpaceShaderCode();
    // IL TERZO POSTO DEL TASTO PROJECTION (decisione dell'utente, 2026-12-09):
    // sulle superfici a mesh, che si possono sempre ruotare in 4D, la
    // stereografica 4D; sulle IMPLICITE (3D e Cross Section), che restano in 3D
    // e dove la stereografica 4D non avrebbe niente da proiettare, il PANORAMA
    // 360 (panoramaShaderCode): tutta la sfera delle direzioni attorno alla
    // camera. Lo stesso nelle scene R3 (gli oggetti restano in R3); in H3 sara'
    // il semispazio; S3 e 4D tengono la loro stereografica.
    // panoramaContext: qui il terzo posto e' il Panorama (la superficie sola in
    // ray marching, una scena R3). panoramaSelected: ed e' scelto.
    // panoramaView: e si disegna (non nella vista piatta 2D della texture).
    bool panoramaContext() const;
    bool panoramaSelected() const { return projectionMode == PerspectiveWide4D && panoramaContext(); }
    bool panoramaView() const { return panoramaSelected() && !m_isFlatView; }
    // Il campo verticale (gradi) della prospettiva FITTIZIA che porta la
    // finestra del Panorama agli shader: 360 gradi sulla larghezza della vista,
    // la stessa scala in altezza, e tan(campo / 2) = i radianti della mezza
    // altezza (panoramaShaderCode). Una cattura la scala come la prospettiva vera
    // (effectiveCameraFov) e la sposta (setCaptureShift).
    float panoramaFov() const;
    // IL VIDEO 360 (VideoRecorder, decisione dell'utente del 2026-12-10): nel
    // Panorama i 360 gradi vanno sulla larghezza dell'USCITA della cattura
    // (beginHiResCapture), non della vista: a 2:1 il fotogramma e' esattamente
    // la sfera, 360 per 180 gradi, l'equirettangolare dei video 360. Solo il
    // recorder lo accende, per i suoi formati 360; le immagini restano il pezzo
    // della vista sotto il riquadro.
    void setPanorama360Capture(bool on) { m_panorama360Capture = on; }
    // LA MAPPA DEL PANORAMA in GLSL (panoramaOutside, panoramaEyeDir,
    // panoramaDepthClip, panoramaEyeClip): una sede sola, che il C++ mette in ogni shader che
    // disegna il Panorama -- i raggi del ray marching, il cielo dello sfondo, il
    // gas e le stelle del volume, le mesh delle scene R3. Non in common.glsl: il
    // volume non lo include.
    static const QString &panoramaShaderCode();
    // Il test delle tre copie per la cucitura dietro la camera
    // (panoramaWrongCopy): solo nei fragment, perche' usa le derivate (mesh e
    // reticolo delle scene R3).
    static const QString &panoramaFragmentShaderCode();
    // LA CARTA ORTOGONALE DI S3 (Projection Orthogonal): le due semisfere,
    // attorno al centro della scena (w >= 0) e attorno al suo antipodo
    // (w <= 0), proiettate sulla palla unitaria (le prime tre coordinate) e
    // affiancate nella vista, la prima a sinistra e l'altra a destra, coi
    // centri a kS3ChartBallCentre dal centro della vista (surface.vert,
    // sphericalChartPoint); come i due dischi di una sfera vista da sopra e
    // da sotto: la palla di destra e' specchiata lungo x (decisione
    // dell'utente, 2026-12-02), e i due bordi che si guardano sono lo stesso
    // punto dell'equatore. Lo specchio raddrizza l'orientazione: la sola
    // proiezione xyz della semisfera w <= 0 la rovescia (e' quella di w >= 0
    // dopo la riflessione w -> -w), e la palla di destra mostrava gli oggetti
    // allo specchio, coi trasparenti col davanti e il dietro scambiati (le
    // due passate le sceglie il verso dei triangoli). Ogni draw ha due
    // istanze: le due palle. La camera euclidea ortogonale le guarda dalla
    // parte della camera di S3 (curvedViewer), con la finestra che le
    // contiene (sphericalChartHalfHeight).
    bool sphericalChartView() const { return curvedView() == CurvedView::TwoBalls; }
    // Il centro delle palle, a sinistra e a destra del centro della carta.
    // Passa allo shader dal segnaposto %S3_CHART_BALL_CENTRE% di surface.vert
    // (createVertexShaderSource) e a quello del reticolo: un valore solo.
    static constexpr double kS3ChartBallCentre = 1.1;
    // LA PROFONDITA' DI S3 DA DENTRO (sphericalDepthShaderCode): la distanza
    // lungo il raggio, da 0 a 2 pi (oltre pi l'altra immagine), LINEARE nella
    // profondita' della finestra, fino a questo fondo (un soffio oltre 2 pi).
    static constexpr double kS3DepthFar = 2.0 * 3.14159265358979323846 * 1.001;
    // Il GLSL che la scrive, con la convenzione del backend per lo z del clip:
    // sphericalWindowDepth per le mesh (surface.frag, pixel per pixel) e il ray
    // marching, sphericalClipZ (dai vertici) solo per il reticolo; il volume la
    // legge al contrario (glwidget_volume.cpp, vol_opaqueDistance).
    QString sphericalDepthShaderCode() const;
    // Il margine attorno alle due palle intere (5%), e quanto il loro bordo
    // puo' entrare nella finestra quando la carta, ingrandita, scorre
    // (panSphericalChart).
    static constexpr double kS3ChartMargin = 1.05;
    float sphericalChartHalfHeight(float aspect) const;
    // ZOOM E PAN DELLA CARTA (decisione dell'utente, 2026-12-02): come una
    // mappa. La rotella e il pinch la ingrandiscono attorno al puntatore (o al
    // centro delle dita), il trascinamento col destro e le due dita la
    // spostano, i tasti del dock avanti e indietro la ingrandiscono e gli altri
    // la spostano. Da 1 (le due palle intere) a kS3ChartMaxZoom; la carta
    // non esce dalla finestra: intera resta ferma al centro, ingrandita scorre
    // fino ai bordi delle palle, col margine della vista intera. RESET View e
    // ogni scena S3 nuova
    // tornano alle due palle. La camera di S3 intanto non si muove (prima la
    // rotella la spostava senza che si vedesse niente); girare il mondo o la
    // camera gira ancora le palle.
    static constexpr double kS3ChartMaxZoom = 64.0;
    double sphericalChartZoom() const { return m_s3ChartZoom; }
    QVector2D sphericalChartCentre() const { return m_s3ChartCentre; }
    // factor > 1 ingrandisce; anchor in pixel della vista (senza: il centro).
    void zoomSphericalChart(double factor, std::optional<QPointF> anchor = std::nullopt);
    // Sposta la carta di (ndcX, ndcY) dello schermo: cio' che si vede segue il puntatore.
    void panSphericalChart(double ndcX, double ndcY);
    void resetSphericalChartWindow();
    // MAIUSCOLE + TRASCINAMENTO NELLA CARTA ORTOGONALE (decisione dell'utente,
    // 2026-12-02: prima era uguale al trascinamento, perche' la carta prende
    // dalla camera solo l'orientamento): S3 SCORRE FRA LE DUE PALLE. Uno
    // scorrimento della carta (m_s3ChartSlide), rotazioni nei piani xw e yw
    // della vista: trascinando a destra, cio' che sta nella palla di sinistra
    // va a destra ed entra in quella di destra dal bordo che la guarda; al
    // centro della palla di sinistra il contenuto segue il puntatore. Gli
    // oggetti e la camera restano dove sono: cambia quale meta' di S3 sta in
    // ciascuna palla. curvedViewer lo mette in fondo alla vista, cosi' oggetti,
    // reticolo, clic e trascinamenti lo vedono. RESET View e ogni scena S3
    // nuova lo azzerano. dx, dy in pixel della vista.
    void slideSphericalChart(float dx, float dy);
    const Space4::Matrix &sphericalChartSlide() const { return m_s3ChartSlide; }
    // L'oggetto e' disegnato in H3 (shader con HYPERBOLIC, posa di
    // hyperbolicObjectMatrices): le mesh nel vertex shader, il ray marching nel
    // suo fragment (raymarch_template.txt, h3RayAt), con le stesse matrici.
    bool hyperbolicObject(const SurfaceObject &o) const {
        return m_hyperbolic && (o.engineMode == ModeParametric || o.engineMode == ModeImplicit);
    }
    // L'oggetto e' disegnato in S3 (shader con SPHERICAL, posa di
    // sphericalObjectMatrices): le mesh nel vertex shader, il ray marching nel
    // suo fragment (raymarch_template.txt, s3RayAt), con le stesse matrici.
    bool sphericalObject(const SurfaceObject &o) const {
        return m_spherical && (o.engineMode == ModeParametric || o.engineMode == ModeImplicit);
    }
    // Una Cross Section in una scena S3: la taglia la sfera (kCrossSectionS3).
    bool sphericalSection(const SurfaceObject &o) const {
        return sphericalObject(o) && o.engineMode == ModeImplicit && o.implicitUsesCrossSection;
    }
    // IL TAGLIO ATTORNO ALL'ANTIPODO di una sezione della sfera, mezzo lato del
    // cubo dei limiti in unita' del modello, oltre al quale quelli dell'utente
    // (di default +/-1000) non vanno. Senza, il raggio di ogni pixel marciava per
    // tutto il giro dello spazio, coi passi che si annullano vicino all'antipodo
    // del centro: era il carico sulla GPU del prototipo. Col cubo chiuso in una
    // palla s3SetupRay salta i pixel che non la incontrano. Per una sezione
    // piccola il cubo arriva a kS3SectionReach nella stereografica (148 gradi dal
    // polo lungo gli assi: ci sta ogni forma della libreria, e chi passa per
    // l'antipodo, come una sfera massima per il centro, finisce li'); cresce con
    // la scala, e alla grandezza vera (lambda = 1) e' tutta la sfera.
    static constexpr float kS3SectionReach = 3.5f;
    static float sphericalSectionLimit(float sigma) {
        const float lambda = std::min(0.5f * sigma, 1.0f);
        return 2.0f / std::max(sigma, 1.0e-6f) * std::atan2(lambda * kS3SectionReach, 1.0f - lambda);
    }
    // UNA SUPERFICIE DI S3 IN UNA SCENA S3 (SurfaceObject::sphericalNative): il
    // vec4 normalizzato e' il punto di S3 nel riferimento dell'oggetto, senza la
    // mappa esponenziale (surface.vert, S3_NATIVE). Gli angoli 4D sono
    // isometrie di S3: l'oggetto non e' rigido (rigidObject).
    bool sphericalNativeObject(const SurfaceObject &o) const {
        return sphericalObject(o) && o.engineMode == ModeParametric && o.sphericalNative;
    }
    void setObjectSphericalNative(int index, bool on);
    bool objectSphericalNative(int index) const {
        return index >= 0 && index < int(m_objects.size()) && sphericalNativeObject(*m_objects[index]);
    }
    // LA DOPPIA IMMAGINE DI S3: quante istanze ha ogni draw di una mesh, 2 in
    // prospettiva (l'istanza 1 e' la luce che fa l'altro arco del cerchio
    // massimo, surface.vert, sphericalImage) e nella carta ortogonale (le due
    // palle), 1 altrove. Il ray marching una: il suo raggio fa il giro intero.
    // NEL PANORAMA (scene R3) tre: la vista e le due copie spostate di un giro
    // per i triangoli a cavallo della cucitura dietro la camera (surface.vert,
    // panoramaClip).
    quint32 objectImageCount(const SurfaceObject &o) const {
        if (panoramaView() && o.engineMode == ModeParametric) return 3u;
        return (sphericalObject(o) && o.engineMode == ModeParametric && !m_isFlatView
                && curvedView() != CurvedView::OutsideBall) ? 2u : 1u;
    }
    // Il trascinamento col mouse o col dito gira il mondo (non un oggetto).
    // Anche con un oggetto fisso selezionato: ai gesti risponde come l'ambiente.
    bool dragOrbitsCurvedCamera() const {
        return curvedSpace() && (isEnvironment(*m_obj) || m_obj->fixed);
    }
    void orbitCurvedCamera(float dYawDeg, float dPitchDeg);
    // Con le Maiuscole la camera gira su se stessa (Curved::turnedCamera):
    // per guardarsi intorno, per esempio alle spalle. Stessi gradi e stesso
    // verso del giro attorno al centro.
    void turnCurvedCamera(float dYawDeg, float dPitchDeg);
    // I nomi di H3 (i test e la guida libera li usano nelle scene H3).
    bool dragOrbitsHyperbolicCamera() const { return dragOrbitsCurvedCamera(); }
    void orbitHyperbolicCamera(float dYawDeg, float dPitchDeg) { orbitCurvedCamera(dYawDeg, dPitchDeg); }

    QVector3D getCameraPos() const { return m_cameraPos; }
    float getCameraYaw() const { return m_cameraYaw; }
    float getCameraPitch() const { return m_cameraPitch; }
    float getCameraRoll() const { return m_cameraRoll; }

    // YAW/PITCH EFFETTIVI, cioe' quelli che descrivono DAVVERO la direzione di
    // vista in questo istante.
    //
    // Servono al SALVATAGGIO. In modalita' path la vista non passa da
    // m_cameraYaw/m_cameraPitch: paintGL usa lookAt(m_cameraPos, m_pathTarget),
    // e quei due campi restano al valore che avevano prima -- tipicamente 0.
    // Salvare i campi grezzi produceva quindi un record con la posizione giusta
    // e la direzione sbagliata: al ricaricamento, con il path non riavviato, la
    // vista ricadeva su front=(0,0,-1) e il soggetto usciva dall'inquadratura.
    // MISURATO sul record "Calabi-Yau Orbit": camera in (2.19, 0.20, 1.89) con
    // yaw=pitch=0 -- 130.8 gradi di scarto dalla direzione che inquadra
    // l'origine, soggetto spostato a sinistra e in parte fuori campo.
    //
    // ATTENZIONE: m_isPathFollowing e' la MODALITA', non "il path sta
    // animando", e PERSISTE dopo lo stop del path (la spegne solo
    // resetTransformations). E' proprio questo a rendere il caso frequente:
    // basta aver usato un path, fermarlo, avviare le rotazioni e salvare.
    float getEffectiveCameraYaw() const;
    float getEffectiveCameraPitch() const;
    void setCameraPos(const QVector3D& pos) { m_cameraPos = pos; m_obj->meshNeedsUpdate = true; update(); }
    void setCameraYaw(float y) { m_cameraYaw = y; m_obj->meshNeedsUpdate = true; update(); }
    void setCameraPitch(float p) { m_cameraPitch = p; m_obj->meshNeedsUpdate = true; update(); }
    void setCameraRoll(float r) { m_cameraRoll = r; m_obj->meshNeedsUpdate = true; update(); }
    // Attiva/disattiva la soppressione del watchdog di performance durante
    // l'esportazione video (vedi m_isRecording). Chiamato dal VideoRecorder.
    // Al ritorno live (on=false) riarma lo STATO DI MISURA del watchdog per non
    // scambiare il transitorio di ripristino export per un rallentamento reale.
    void setRecordingActive(bool on);
    bool isRecording() const { return m_isRecording; }
    // IL PAD (gamepad.h; lo crea MainWindow): ogni suo passo muove la vista e
    // l'oggetto come il mouse (InputHandler::handleGamepad). Non durante il
    // REC (il loop legge gli eventi ogni 5 fotogrammi e il gesto entrerebbe
    // nel video a scatti) ne' sotto una finestra modale (il mouse non ci arriva).
    void setGamepad(Gamepad *pad);
    QQuaternion getRotationQuat() const { return m_obj->rotationQuat; }
    // setRotationQuat imposta la rotazione "di default" (load preset / stato iniziale):
    // azzera userRotatedManually perche' questa NON e' una rotazione dell'utente.
    // Un quaternione nullo (rot_w = rot_x = rot_y = rot_z = 0 nel camera3D di un
    // file: il Twisted Fiber Tube) vale l'identita': moltiplicato da ogni
    // trascinamento restava nullo e l'oggetto non ruotava piu', si poteva solo
    // zoomare. Gli altri restano come sono (i Save devono riscriverli uguali).
    void setRotationQuat(const QQuaternion& q) {
        m_obj->rotationQuat = (q.lengthSquared() > 1e-12f) ? q : QQuaternion();
        m_obj->userRotatedManually = false; m_obj->meshNeedsUpdate = true; update();
    }
    // All'avvio di un path: se l'orientamento corrente e' quello di default del
    // preset/avvio (l'utente non ha ruotato a mano), lo riporta a neutro; se invece
    // l'utente ha ruotato col mouse, lo conserva.
    // Dell'AMBIENTE: e' il suo path (gli oggetti restano come sono).
    void neutralizeDefaultRotationForPath() {
        SurfaceObject &env = *m_objects.front();
        if (!env.userRotatedManually) {
            env.rotationQuat = QQuaternion();
            // Gli oggetti seguivano l'ambiente (sceneRotation): tornano con lui.
            m_sceneRotation.rotation = QQuaternion();
            env.meshNeedsUpdate = true; update();
        }
    }
    // Marcato dalla rotazione manuale (mouse/touch) via InputHandler.
    void markUserRotated() { gestureTarget().userRotatedManually = true; }
    float getObserverPos4D() const { return m_observerPos.w(); }
    // Posizione COMPLETA dell'osservatore 4D. I tasti X/Y/Z/P del dock 4D la
    // scrivono in modalita' parametrica (in Ray Marching X/Y/Z sono spenti e P
    // muove invece la quota della sezione, m_crossSectionP): serve al readout
    // numerico del dock, che deve mostrare il valore giusto in ENTRAMBI i modi.
    QVector4D observerPos() const { return m_observerPos; }
    void setObserverPos4D(float pos) { m_observerPos.setW(pos); m_cameraPos4D.setW(pos); m_obj->meshNeedsUpdate = true; update(); }


    // ==========================================================
    // ANIMATION & MOTION CONTROL
    // ==========================================================
    // LE ROTAZIONI DELL'AMBIENTE DI UNA SCENA girano tutta la scena (vedi
    // sceneRotation) e sono il moto della camera come in 1.x: esclusive coi
    // path ma selezionabili, GO ferma il path e Departure ferma il GO
    // (utente, 2026-10-24; dal 10-21 al 10-23 non ruotava mai, poi solo a
    // path fermo). Durante un path il trascinamento dell'ambiente e gli scatti
    // 4D restano spenti come con una superficie sola (InputHandler,
    // setNavControlsEnabled); quello di un oggetto selezionato no.
    // Gli assi del trascinamento sono quelli dello SCHERMO: vedi
    // screenAxesFor.
    // IL BERSAGLIO DEI GESTI: il selezionato, o l'ambiente se il selezionato e'
    // un oggetto fisso (trascinarlo gira il mondo, non lui).
    SurfaceObject &gestureTarget() { return m_obj->fixed ? *m_objects.front() : *m_obj; }
    void addObjectRotation(float dPrecession, float dNutation, float dSpin) {
        SurfaceObject &o = gestureTarget();
        addObjectRotation(o, dPrecession, dNutation, dSpin, screenAxesFor(o));
    }
    // `screenAxes`: le colonne sono gli assi x, y, z dello schermo nel mondo
    // (identita' = quelli del mondo, la scena euclidea e il timer delle rotazioni).
    void addObjectRotation(SurfaceObject &o, float dPrecession, float dNutation, float dSpin,
                           const QMatrix4x4 &screenAxes = QMatrix4x4());
    // Avanza rotazioni oggetto (prec/nut/spin) e 4D (omega/phi/psi) di
    // dtSeconds di tempo d'animazione, alle velocita' correnti, di OGNI
    // oggetto col GO acceso (SurfaceObject::rotating). Unica implementazione:
    // la usa il tick live (updateRotation, dt=16ms) e il loop di registrazione
    // (dt del frame virtuale) — niente copie della cinematica nel recorder
    // (vedi CLAUDE.md).
    // `seekEnvironment`: solo l'AMBIENTE, anche a GO spento (il cursore T, vedi
    // seekEnvironmentRotations): stessa cinematica, nessun altro oggetto.
    void advanceRotationsBy(float dtSeconds, bool seekEnvironment = false);
    // CURSORE T con le rotazioni dell'ambiente: porta la posa dell'ambiente (e
    // della scena, sceneRotation) a quella che avrebbe al tempo `target`, e T con
    // lei. Indietro si riparte dalla posa che c'era a T = 0 (catturata alla
    // prima partenza da T = 0, o qui), poi avanti UN TICK ALLA VOLTA con
    // advanceRotationsBy, alle velocita' di adesso: lo stesso moto del dal vivo
    // e del REC. Gli altri oggetti non si toccano. Limite: una rotazione data col
    // mouse dopo T = 0 si perde tornando indietro.
    void seekEnvironmentRotations(float target);
    // Clock esterno (registrazione): con il flag attivo i tick live NON
    // avanzano i moti — li avanza il loop del recorder col tempo virtuale del
    // frame. Lo STATO pero' resta vero (rotationTimer attivo, isAnimating()
    // sincero), cosi' bottoni, mutua esclusivita' e handler dei moti
    // funzionano normalmente anche durante il REC.
    void setExternalClockActive(bool on) { m_externalClockActive = on; }
    void setNutationSpeed(float v) { m_obj->nutationSpeed = v; }
    void setPrecessionSpeed(float v) { m_obj->precessionSpeed = v; }
    void setSpinSpeed(float v) { m_obj->spinSpeed = v; }
    void setOmegaSpeed(float v) { m_obj->omegaSpeed = v; }
    void setPhiSpeed(float v) { m_obj->phiSpeed = v; }
    void setPsiSpeed(float v) { m_obj->psiSpeed = v; }

    float getNutationSpeed() const { return m_obj->nutationSpeed; }
    float getPrecessionSpeed() const { return m_obj->precessionSpeed; }
    float getSpinSpeed() const { return m_obj->spinSpeed; }
    float getOmegaSpeed() const { return m_obj->omegaSpeed; }
    float getPhiSpeed() const { return m_obj->phiSpeed; }
    float getPsiSpeed() const { return m_obj->psiSpeed; }

    // ROTAZIONI PER OGGETTO (2.0, tappa 4). Ogni oggetto ha il suo GO
    // (SurfaceObject::rotating) e le sue velocita'; rotationTimer e' il tick
    // comune e gira finche' almeno un oggetto ruota. isAnimating(), pauseMotion
    // e resumeMotion sono quelli di sempre e agiscono sull'oggetto SELEZIONATO:
    // con un oggetto solo coincidono col timer, come in 1.x. "Ruota" vuol dire
    // GO acceso E timer in corsa: stopAllTimers ferma tutto senza toccare i GO,
    // e il primo resumeMotion fa ripartire chi lo aveva acceso.
    bool isAnimating() const { return isObjectRotating(*m_obj); }
    // Il GO dell'oggetto selezionato, anche a tick fermo (menu, dialoghi): e'
    // cio' che la scena salva (MainWindow::objectMotionJson).
    bool isGoOn() const { return m_obj->rotating; }
    bool isObjectRotating(int index) const;
    void setObjectRotating(int index, bool on);
    // Una velocita' di rotazione 3D o 4D non nulla (la soglia di
    // MainWindow::hasAnyRotationSpeed), di un oggetto qualunque: in una scena
    // quelle dell'ambiente sono il moto della camera anche con un altro
    // oggetto selezionato.
    bool objectHasRotationSpeed(int index) const;
    // Qualcosa da avanzare per il tick (o per il recorder): timer in corsa e
    // almeno un GO acceso.
    bool anyObjectRotating() const;
    // Riparte il tick se qualche oggetto ha il GO acceso (dopo stopAllTimers:
    // il recorder lo usa a fine dialoghi per gli oggetti non selezionati).
    void resumeObjectRotations();
    // MOTI TENUTI FERMI PER OGGETTO, per la durata di un menu: il tick delle
    // rotazioni e l'orologio della geometria di tutti gli oggetti, e alla fine
    // di nuovo in moto proprio chi lo era. Non per selezione: una voce del menu
    // puo' cambiare l'oggetto selezionato (Add to Scene), e "riprendi il
    // selezionato" faceva girare il nuovo oggetto al posto di quello di prima.
    // Il GO degli oggetti (SurfaceObject::rotating) NON si spegne: una voce del
    // menu puo' salvare la scena, che deve scriverlo com'e' (isGoOn). Un
    // oggetto tolto nel frattempo si salta.
    struct ObjectMotionHold {
        std::vector<const SurfaceObject *> geometryClock;
    };
    ObjectMotionHold holdObjectMotion();
    void releaseObjectMotion(const ObjectMotionHold &hold);
    void pauseMotion();
    void resumeMotion();

    // "Il path sta ANIMANDO". Distinto da m_isPathFollowing, che e' la MODALITA'
    // CAMERA (tangent vs center, render() riga ~298) e deve restare attiva anche
    // dopo lo stop perche' l'utente non perda l'orientamento tangente. Questo flag
    // serve SOLO al watchdog di performance per sapere se c'e' rendering continuo;
    // MainWindow lo spegne allo stop del path. Vedi render().
    void setPathAnimating(bool animating) {
        m_pathAnimating = animating;
        // Stop del path a handoff in corso: il blend va annullato, altrimenti
        // un Departure successivo SENZA subentro riprenderebbe la scivolata
        // da una vista catturata ormai stantia.
        if (!animating) m_pathHandoffActive = false;
    }
    bool isPathAnimating() const { return m_pathAnimating; }
    // La MODALITA' path (camera guidata da un path, anche fermo): vedi
    // m_isPathFollowing.
    bool isPathFollowing() const { return m_isPathFollowing; }

    void startAnimationTimer();
    void stopAnimationTimer();
    void stopAllTimers();
    void resetTime();
    // Azzera il SOLO orologio della texture: quello di SUPERFICIE (colore +
    // displacement, che nello shader leggono lo stesso clock) o quello dello
    // SFONDO, che e' separato. Serve al riclic in Library sulla texture gia'
    // attiva: come per superfici, suoni e record, ricliccare riavvia il preset
    // dall'inizio. resetTime() non va bene, azzererebbe TUTTI gli orologi --
    // geometria compresa -- che quel gesto non riguarda.
    void resetTextureTime(bool background = false);
    // Tutti gli orologi all'origine, fasce comprese: e' il "ricomincia da
    // t = 0" del tasto RESET. resetTime() lascia le fasce ai loro reset (load
    // del record, riclic della texture). I flag di moto non si toccano: cio'
    // che gira riparte dall'inizio, cio' che e' fermo resta fermo a t = 0.
    void resetAllClocks();
    void setSurfaceAnimating(bool animating);
    bool isSurfaceAnimating() const { return m_obj->surfaceAnimating; }
    bool isSurfaceClockHeld() const { return m_obj->surfaceClockHeld; }

    void setBackgroundTextureAnimating(bool animating);
    void setSurfaceTextureAnimating(bool animating);
    bool isBackgroundTextureAnimating() const { return m_bgAnimating; }
    bool isSurfaceTextureAnimating() const { return m_obj->texAnimating; }

    // OROLOGI DI ANIMAZIONE (geometria, texture, sfondo, texture per-mesh).
    // Ognuno E' il tempo che il suo modulo mostra, e avanza solo col proprio
    // flag. Unica implementazione dell'avanzamento, condivisa fra il tick live
    // (dt reale, dal render) e il loop di registrazione (dt del frame
    // virtuale): stesso contratto di advanceRotationsBy (vedi CLAUDE.md).
    void advanceClocksBy(float dt);
    // Gli orologi di UN oggetto (geometria, texture, fasce, bordo): la parte
    // di advanceClocksBy che si ripete per ogni oggetto.
    void advanceObjectClocksBy(SurfaceObject &o, float dt);
    // In registrazione gli orologi li avanza SOLO il recorder, con
    // advanceClocksBy: il render non aggiunge il dt reale. Spento a fine REC,
    // lo schermo prosegue da dove il video e' arrivato.
    void setClocksDrivenByRecorder(bool on) { m_clocksDrivenByRecorder = on; }
    // Tempo che arriva allo shader per ciascun modulo globale (il render li
    // legge da qui; servono anche al test degli orologi).
    struct ClockTimes { float geom; float tex; float bg; };
    ClockTimes clockTimes(const SurfaceObject &o) const;
    // Sull'oggetto selezionato (test degli orologi).
    ClockTimes clockTimes() const { return clockTimes(*m_obj); }
    // Mai t = 0 esatto allo shader: e' l'origine storica degli orologi (la
    // vecchia base m_manualTime partiva da qui), e uno shader che divide per t
    // non deve vedere un infinito al primo frame.
    static constexpr float kClockOrigin = 0.00001f;


    // ==========================================================
    // UTILITIES
    // ==========================================================
    int projectionMode = 0;
    // FOV verticale (gradi) dell'obiettivo 3D (slider Fov del dock Path 3D).
    // Letto in render() -> vale identico per tick live e registrazione.
    void setCameraFov(float deg);
    float cameraFov() const { return m_cameraFov; }
    QImage getFrameForVideo(int targetW = -1, int targetH = -1, bool useFbo = false);
    // Cattura a risoluzione PIENA (vero "FBO"): fissa la dimensione in pixel del
    // color buffer offscreen di QRhiWidget alla risoluzione di export, così la
    // scena viene renderizzata NATIVAMENTE a quella risoluzione e grabFramebuffer()
    // restituisce pixel nitidi senza upscale (fix wireframe sfocato nei video).
    // begin va chiamata una volta prima del loop di registrazione, end alla fine.
    // Un'uscita PIU' PICCOLA DELLA VISTA si disegna alla scala della vista e si
    // riduce (captureRenderSize): getFrameForVideo restituisce comunque w x h.
    void beginHiResCapture(int w, int h);
    // LA DIMENSIONE A CUI SI DISEGNA un'uscita di `out` pixel. Uguale a `out`,
    // tranne quando l'uscita e' piu' piccola della vista (lungo l'altezza; nelle
    // immagini piu' larghe della vista conta la fascia ridotta da
    // `verticalScale`): li' si disegna alla scala della vista, con le stesse
    // proporzioni, e getFrameForVideo riduce con ricampionamento morbido.
    // Cosi' un'immagine o un video piccoli sono la vista rimpicciolita: le
    // texture che misurano in pixel (fwidth, dFdx: Wireframe, frattali)
    // uscivano larghe una frazione di pixel, spezzate e granulose.
    QSize captureRenderSize(const QSize &out, float verticalScale) const;
    // Ricampionamento acceso o spento (spento: l'uscita si disegna alla sua
    // misura). Acceso di default: le immagini ricampionano sempre. Il recorder lo
    // imposta con la scelta dell'utente nel dialogo dei video (spento di default:
    // l'esportazione e' piu' lenta) e lo riaccende a fine registrazione; i test
    // lo spengono per confrontare.
    void setCaptureResampling(bool on) { m_captureResample = on; }
    // Cattura di un'IMMAGINE (vedi ImageCapture): il campo visivo VERTICALE e' quello
    // della vista moltiplicato per questa scala (1 = invariato, mai oltre). Serve a
    // un'immagine piu' LARGA della vista: col campo verticale fisso mostrerebbe di
    // piu' ai lati di cio' che si vede a schermo; scalandolo, l'orizzontale resta
    // quello della vista e il riquadro guida (la parte della vista che entra
    // nell'immagine) dice la verita'. Si rimette a 1 a cattura finita.
    void setCaptureVerticalScale(float scale);
    // Cattura di un'IMMAGINE col riquadro guida SPOSTATO (trascinato nella vista,
    // ImageCapture::captureShiftFor): l'immagine e' la parte della vista sotto il
    // riquadro, cioe' una finestra decentrata dello stesso campo visivo. E' una
    // traslazione nel clip space (x += dx * w, y += dy * w; NDC di OpenGL, y in
    // alto) dopo la proiezione: la ricevono le mesh, il ray marching (che ricava
    // i raggi dall'inversa di u_mvpMatrix), il reticolo di H3 e il cielo dello
    // sfondo, che ha la sua matrice dei raggi. Zero = centrato, il disegno di
    // sempre. Si rimette a zero a cattura finita.
    void setCaptureShift(const QVector2D &ndc) { m_captureShift = ndc; }
    // Spessore, in pixel dell'immagine, con cui si disegnano le linee dei wireframe
    // durante una cattura (1 = linea nativa della GPU). Le linee della GPU sono
    // sempre larghe un pixel: in un'immagine molto piu' grande della vista
    // sparirebbero. Si ottiene con strisce di triangoli (prepareWireQuads) o, per tubi
    // e mesh custom, ridisegnandole con la finestra spostata di qualche pixel. Si
    // rimette a 1 a cattura finita, e le strisce si liberano.
    void setCaptureLineWidth(int pixels);
    // True se il wireframe di TUTTI gli oggetti si disegna a strisce di triangoli
    // (spessore libero, bordo sfumato); false se qualcuno ricade sulle linee native
    // ridisegnate (tubi, mesh custom). Valido dopo il primo fotogramma della cattura.
    bool wireframeQuadsActive() const;
    // Prima della cattura: il wireframe di tutti gli oggetti PUO' andare a strisce?
    bool wireframeQuadsEligible() const;
    // Quanti strati avrebbe il depth peeling a questa dimensione (0 = nessuno, i
    // trasparenti si disegnano a due passate, con l'ordine per oggetto).
    int peelLayersFor(const QSize &size) const;
    // True se la scena usa il depth peeling: due o piu' trasparenti.
    bool sceneUsesPeel() const { return transparentObjectsOnStage().size() >= 2; }
    // True se qualcosa si sta disegnando in wireframe (un oggetto, o una sua parte).
    bool hasVisibleWireframe() const {
        for (const auto &o : m_objects)
            if (objectShowsWireframe(*o)) return true;
        return false;
    }
    bool objectShowsWireframe(const SurfaceObject &o) const {
        if (o.engineMode != SurfaceObject::ModeParametric || !o.engine || o.wireframeIndexCount <= 0) return false;
        if (!isOnStage(o)) return false;
        const std::vector<MeshPart> &parts = o.engine->getMeshParts();
        if (parts.size() <= 1) return o.renderMode == 2;
        for (const MeshPart &p : parts) if (effectivePartRenderMode(o, p) == 2) return true;
        return false;
    }
    // Quanti indici di linea ha il wireframe visibile (0 = nessun wireframe): il costo
    // di un ridisegno, per limitare lo spessore di una cattura. Solo cio' che si
    // disegna: le superfici piene hanno gli indici ma non le linee.
    qint64 wireframeIndexTotal() const {
        qint64 n = 0;
        for (const auto &o : m_objects) {
            if (!objectShowsWireframe(*o)) continue;
            const std::vector<MeshPart> &parts = o->engine->getMeshParts();
            if (o->wireframeRanges.size() <= 1) {
                n += o->wireframeIndexCount;
                continue;
            }
            for (const WireframeRange &r : o->wireframeRanges)
                if (r.meshIndex < 0 || r.meshIndex >= int(parts.size())
                    || effectivePartRenderMode(*o, parts[r.meshIndex]) == 2) n += r.indexCount;
        }
        return n;
    }
    // Il lato massimo di una texture / buffer della GPU (QRhi::TextureSizeMax).
    int maxTextureSize();
    // Lato massimo di un'immagine dell'utente caricata come texture: oltre, la
    // si legge gia' ridotta (vedi readTextureImage). 8192x8192 RGBA = 256 MB.
    static constexpr int kTextureImageMaxSide = 8192;
    // Memoria massima per DECODIFICARE un'immagine (circa 16384x16384 per i
    // formati che decodificano interi; il JPEG decodifica gia' ridotto): oltre,
    // readTextureImage rinuncia e lo dice, invece di rischiare la memoria.
    static constexpr qint64 kTextureImageMaxDecodeMB = 1024;
    // Legge un'immagine dell'utente per farne una texture, ridotta se un lato
    // supera kTextureImageMaxSide. Vuota se non si legge; in *reason il motivo,
    // in inglese, pronto per l'avviso.
    static QImage readTextureImage(const QString &path, QString *reason = nullptr);
    // Riduce img al lato massimo che QUESTA GPU accetta (QRhi::TextureSizeMax).
    // Si chiama all'upload, dove il QRhi esiste di sicuro.
    static void fitToGpuTextureLimit(QRhi *rhi, QImage &img);
    void endHiResCapture();
    QString getShaderError() const { return m_lastCompilationError; }
    bool validateAndApplyParametricShader(const QString &customLogic);
    bool validateAndApplyImplicitShader(const QString &eqF, const QString &texCode, const QString &dispCode,
                                        bool useCrossSection = false);
      bool validateAndApplyImplicitScript(const QString &scriptCodeGLSL);
    bool validateAndApplyBackgroundShader(const QString &scriptCode);
    bool validateAndApplyParametricScript(const QString &scriptCodeGLSL);


signals:
    void rotationChanged();
    // La scala dell'oggetto selezionato e' cambiata da rotella/pinch/tasti: la
    // scena e' da salvare.
    void objectScaleChangedByUser();
    // Lo stesso per la posizione, dai tasti del dock 3D.
    void objectPositionChangedByUser(const QVector3D &position);
    // L'utente ha toccato/cliccato la scena in quel punto (coordinate locali al
    // widget). Serve a MainWindow per chiudere il messaggio in sovrimpressione
    // quando il tocco cade dentro il suo riquadro: su iOS il gesto passa TUTTO
    // da handleTouch, che consuma l'evento e ritorna true, quindi ne' la QLabel
    // ne' un eventFilter sul widget vedono mai un evento di mouse.
    void scenePressedAt(const QPoint &pos);
    // L'interno di un oggetto di ray marching si e' aperto o chiuso
    // (objectVolumeHasInside): il radio Volume compare o sparisce. Parte fuori
    // da render().
    void objectVolumeInsideChanged();
    // Il fragment shader non compila e le pipeline sono state azzerate: a schermo
    // la superficie SPARISCE. Senza questo segnale l'unica traccia era un
    // qWarning sulla console, invisibile all'utente, che vedeva solo il vuoto.
    // Il caso tipico sono due texture per-mesh i cui script dichiarano lo stesso
    // simbolo (vedi la rinomina in buildTextureFunction): il generatore copre le
    // forme note, ma uno script NUOVO puo' sempre introdurne una non prevista.
    void shaderCompilationFailed(const QString &error);
    // Un'immagine di texture non si e' potuta CARICARE: il file esiste ed e'
    // leggibile (chi chiama lo verifica prima), ma Qt non ne ricava pixel —
    // formato non supportato, file corrotto o immagine troppo grande. Senza
    // questo segnale loadTextureFromFile usciva in SILENZIO, lasciando a
    // schermo la texture precedente: all'utente sembrava che il preset avesse
    // una texture "sbagliata" o "di default", senza alcun indizio del perche'.
    // reason e' il motivo, in inglese (readTextureImage): prima l'avviso diceva
    // sempre "corrotto", anche per un'immagine solo troppo grande.
    void textureImageLoadFailed(const QString &path, const QString &reason);
    // Emesso dopo ogni rigenerazione della griglia, quando le parti di mesh
    // possono essere cambiate (nuovo script, nuove sezioni //MESH_BEGIN).
    // MainWindow lo usa per riallineare il selettore di mesh del dock renderer e
    // per riversare l'aspetto per-mesh di un preset appena caricato. E' un
    // segnale e non una chiamata diretta perche' updateSurfaceData() ha otto
    // chiamanti sparsi (script, equazioni, cambio tab, load...): agganciarsi al
    // punto in cui le parti NASCONO copre tutti i percorsi, incluso quello degli
    // script, che non passa da checkAndTriggerMeshUpdate.
    void meshPartsChanged();
    // borderAvailability() e' cambiata, o il bordo si e' acceso o spento: il
    // dock riallinea il radio Border (MainWindow::updateBorderControlsGate).
    // Puo' partire da render(): va collegato in coda (Qt::QueuedConnection).
    void borderAvailabilityChanged();
    // Emesso quando il throughput di rendering resta basso (animazione che
    // rallenta sensibilmente) abbastanza a lungo da segnalare un carico GPU
    // eccessivo. MainWindow lo intercetta per avvisare l'utente. Vedi la logica
    // di misura intervallo-frame in render().
    void performanceWarning();
    // L'UTENTE ha mosso la scena col mouse: trascinamento (rilascio) o rotella.
    // Distinto da rotationChanged(), che viene emesso a ogni frame anche dal moto
    // AUTOMATICO (advanceRotationsBy) e quindi non distingue chi ha mosso cosa.
    // MainWindow lo usa per marcare il lavoro non salvato.
    void userMovedView();
    // Esc a DRIVE acceso (InputHandler): MainWindow spegne la guida.
    void driveExitRequested();
    // Un gesto del mouse sulla traiettoria del path (PathReshapeGesture, vedi
    // requestPathReshape).
    void pathReshapeRequested(int gesture, float dx, float dy);
    // Lo zoom del volume (setVolumeZoomMode): la Scale per questo fattore.
    void volumeZoomRequested(float factor);
    // Il widget ha cambiato misura (finestra ridimensionata, dock aperto o
    // chiuso). MainWindow ricalcola le proporzioni della vista intera
    // (setFullViewAspect); va collegato in coda, a layout dei dock finito.
    void viewResized();

protected:
    void initialize(QRhiCommandBuffer *cb) override;
    void render(QRhiCommandBuffer *cb) override;
    void releaseResources() override;
    void resizeEvent(QResizeEvent *e) override;
    // Le risorse GPU di UN oggetto: create da initialize (e, per gli oggetti
    // aggiunti dopo, al loro primo frame), liberate da releaseResources.
    void initObjectResources(SurfaceObject &o);
    void releaseObjectResources(SurfaceObject &o);
    // LE FASI DEL FRAME di un oggetto (glwidget_object.cpp), nell'ordine in
    // cui render() le chiama: uniform (posa, parti, bordo), texture, pipeline
    // e buffer, compute fuori dal render pass (restituisce il batch non
    // consumato), disegno nel pass; drawFlatObject e' l'anteprima 2D.
    void prepareObjectUniforms(SurfaceObject &o, QRhiResourceUpdateBatch *resourceUpdates);
    void prepareObjectTexture(SurfaceObject &o, QRhiResourceUpdateBatch *resourceUpdates);
    void prepareObjectGeometry(SurfaceObject &o, QRhiResourceUpdateBatch *resourceUpdates);
    QRhiResourceUpdateBatch *runObjectCompute(SurfaceObject &o, QRhiCommandBuffer *cb,
                                              QRhiResourceUpdateBatch *resourceUpdates);
    // Le tre fasi del disegno: render() le fa per tutti gli oggetti, una
    // dopo l'altra (opachi, trasparenti in ordine di profondita', linee).
    // Transparent: tutto il trasparente di un oggetto in una volta (un solo oggetto
    // trasparente in scena). Con piu' oggetti trasparenti si disegna a DUE passate
    // su tutti: prima le facce posteriori (e, per il ray marching, il "resto"),
    // poi le anteriori (la riflessione della prima faccia), ciascuna dal piu'
    // lontano al piu' vicino per centro: per i solidi convessi compenetrati e'
    // molto piu' fedele del disegno oggetto per oggetto.
    // Peel: un solo strato del depth peeling (disegna nei render target degli strati).
    enum class DrawPhase { Opaque, Transparent, TransparentBack, TransparentFront, Peel, LinesDepth, Lines };
    bool hasTransparentPart(const SurfaceObject &o) const;
    // Profondita' in vista (z, piu' negativo = piu' lontano) della faccia piu'
    // vicina e di quella piu' lontana dell'oggetto, da una sfera che lo contiene
    // (vertici della mesh, o l'ingombro misurato sul campo): l'ordine dei
    // trasparenti nelle due passate.
    void objectDepthExtent(SurfaceObject &o, float &front, float &back) const;
    void drawObject(SurfaceObject &o, QRhiCommandBuffer *cb, const QSize &outputSize, DrawPhase phase);
    void drawFlatObject(SurfaceObject &o, QRhiCommandBuffer *cb, const QSize &outputSize);
    void mousePressEvent(QMouseEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void wheelEvent(QWheelEvent *event) override;
    bool event(QEvent *e) override;
    void mouseReleaseEvent(QMouseEvent *event) override;
    // I tasti della guida (InputHandler::handleKey); gli altri proseguono. Il
    // focus perso li rilascia tutti: un tasto lasciato fuori dalla vista
    // resterebbe premuto per sempre.
    void keyPressEvent(QKeyEvent *event) override;
    void keyReleaseEvent(QKeyEvent *event) override;
    void focusOutEvent(QFocusEvent *event) override;

public slots:
    void rebuildBackgroundShader(bool isTextureMode, const QString &customCode = "");

    // ==========================================================
    // GEODESIC FLOW CALCULATIONS
    // ==========================================================

    void setConstants(const QMap<QString, float>& constants) { m_obj->constants = constants; }

private slots:
    void updateRotation();

private:
    // ==========================================================
    // CORE ARCHITECTURE
    // ==========================================================
    std::unique_ptr<InputHandler> m_inputHandler;
    QPointer<Gamepad> m_gamepad;
    // Un passo del pad (Gamepad::stepped), vedi setGamepad.
    void applyGamepadStep(float dt);
    // GLI OGGETTI DELLA SCENA (surfaceobject.h). Per ora uno solo, la
    // superficie di sempre, creato dal costruttore. m_obj e' quello su cui
    // agiscono i comandi e, finche' e' l'unico, quello che si disegna.
    std::vector<std::unique_ptr<SurfaceObject>> m_objects;
    SurfaceObject *m_obj = nullptr;
    SurfaceObject *createObject();
    // Oggetti tolti, ancora vivi per qualche frame: le letture asincrone gia'
    // chieste (sonda del bordo) arrivano dopo e vi scrivono.
    struct RetiredObject { std::unique_ptr<SurfaceObject> obj; int frames; };
    std::vector<RetiredObject> m_retiredObjects;
    static constexpr int kRetiredObjectFrames = 4;
    void releaseRetiredObjects();


    // ==========================================================
    // ENGINE STATE & REFACTORING
    // ==========================================================

    void detectImplicitConditioning(const QString &eqF);

    // ==========================================================
    // TEXTURE
    // ==========================================================

    using PartImage = SurfaceObject::PartImage;
    void syncPartImages(SurfaceObject &o, QRhiResourceUpdateBatch *resourceUpdates);
    void rebindPartImages(SurfaceObject &o);
    void releasePartImages(SurfaceObject &o);
    // La texture propria della fascia, se ne ha una caricata e l'aspetto
    // per-fascia e' in vigore (ambito Mesh); altrimenti nullptr.
    const PartImage *partImageFor(const SurfaceObject &o, const MeshPart &p) const;
    // I binding con cui disegnare la fascia: i suoi, o quelli della superficie.
    QRhiShaderResourceBindings *bindingsForPart(const SurfaceObject &o, const MeshPart &p) const;

    QRhiTexture *m_backgroundTexture = nullptr;
    QImage m_pendingBackgroundImage;
    bool m_backgroundTextureNeedsUpload = false;
    QRhiBuffer *m_bgVbo = nullptr;
    QRhiGraphicsPipeline *m_bgPipeline = nullptr;
    QRhiShaderResourceBindings *m_bgBindings = nullptr;
    bool m_bgVboUploaded = false;
    QString m_bgScriptCode;



    // ==========================================================
    // RISORSE QRHI
    // ==========================================================

    // Avviso di shader non compilato gia' emesso: impedisce la RAFFICA di popup.
    // buildPipeline puo' fallire a ogni frame, e il popup desktop e' modale
    // (event loop annidato), quindi ogni segnale in coda ne aprirebbe un altro
    // sopra il precedente. Si riarma appena uno shader torna valido.
    bool m_shaderErrorReported = false;
    QRhiTexture *m_dummyTexture = nullptr;
    QRhiSampler *m_sampler = nullptr;

    // DEPTH PEELING dei trasparenti (due o piu' in scena). Ogni strato k e' il
    // frammento PIU' VICINO oltre quello dello strato k-1, per pixel: colore RGBA8 +
    // profondita' R32F (1 - z, scritta dallo shader, PEEL in surface.frag), in un
    // render target offscreen. Gli strati si fondono poi nel main pass dal piu'
    // lontano al piu' vicino (drawPeelComposite), con la profondita' dello strato
    // come gl_FragDepth: gli opachi gia' disegnati li coprono come sempre.
    // Lo shader dell'oggetto legge la profondita' dello strato PRECEDENTE da
    // m_peelPrev (binding 5 di tutti i binding di superficie, peelPrevBinding).
    static constexpr int kMaxPeelLayers = 6;
    struct PeelLayer {
        QRhiTexture *color = nullptr;
        QRhiTexture *depth = nullptr;
        QRhiTextureRenderTarget *rt = nullptr;
        QRhiShaderResourceBindings *compSrb = nullptr;
    };
    PeelLayer m_peel[kMaxPeelLayers];
    int m_peelLayers = 0;
    QSize m_peelSize;
    QRhiTexture *m_peelPrev = nullptr;
    QRhiTextureRenderTarget *m_peelPrevRt = nullptr;
    QRhiRenderPassDescriptor *m_peelPrevRp = nullptr;
    QRhiRenderBuffer *m_peelDepthRb = nullptr;
    QRhiRenderPassDescriptor *m_peelRp = nullptr;
    QRhiSampler *m_peelSampler = nullptr;
    QRhiGraphicsPipeline *m_peelCompositePipeline = nullptr;
    qint64 m_peelFailedPixels = std::numeric_limits<qint64>::max();   // da qui in su non si ritenta
    bool ensurePeelResources(const QSize &size, int layers);
    void releasePeelResources(bool all);
    bool ensurePeelPipeline(SurfaceObject &o);
    std::vector<SurfaceObject *> transparentObjectsOnStage() const;
    // Gli strati nei loro render target (fuori dal main pass); false = niente
    // peeling, si disegna a due passate.
    bool renderPeelLayers(QRhiCommandBuffer *cb, const QSize &outputSize, int layers,
                          const std::vector<SurfaceObject *> &objs, QRhiResourceUpdateBatch *&updates);
    void drawPeelComposite(QRhiCommandBuffer *cb, const QSize &outputSize);
    QRhiShaderResourceBinding peelPrevBinding() const;
    void refreshSurfaceBindings();

    // IL VOLUME DELLA SCENA (glwidget_volume.cpp): lo stato, le risorse e i
    // tre pezzi del disegno (la griglia del gas, la scena con la profondita'
    // leggibile, la composizione).
    struct VolumeState {
        bool enabled = false;
        bool failed = false;          // codice che non compila o GPU senza compute: spento
        bool animating = false;
        float time = 0.0f;            // il suo orologio (advanceClocksBy)
        float density = 1.0f;
        QString code;
        QString error;
        QVector3D col1 { 1.0f, 0.62f, 0.35f };
        QVector3D col2 { 0.35f, 0.23f, 0.6f };
        float scale = 1.0f;
        float reach = 40.0f;
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
        int tilePx = 8;
#else
        int tilePx = 4;
#endif
        QRhiBuffer *ubo = nullptr;
        QRhiSampler *linear = nullptr;
        QRhiSampler *nearest = nullptr;
        QRhiTexture *froxels = nullptr;
        QSize gridSize;
        QRhiComputePipeline *compute = nullptr;
        QRhiShaderResourceBindings *computeSrb = nullptr;
        QRhiGraphicsPipeline *composite = nullptr;
        QRhiShaderResourceBindings *compositeSrb = nullptr;
        QString programsBuiltFor;
        QRhiTexture *depth = nullptr;
        QRhiTextureRenderTarget *rtScene = nullptr;
        QRhiTextureRenderTarget *rtCompose = nullptr;
        QRhiTextureRenderTarget *rtRest = nullptr;
        QRhiRenderPassDescriptor *rpScene = nullptr;
        QRhiRenderPassDescriptor *rpCompose = nullptr;
        QRhiRenderPassDescriptor *rpRest = nullptr;
        QRhiTexture *targetsFor = nullptr;
        QSize targetsSize;
        // COI VOLUMI DEGLI OGGETTI (kObjectInside): la griglia di un oggetto e
        // la profondita' del suo interno, che gli oggetti usano uno dopo l'altro.
        QRhiTexture *objMedium = nullptr;
        QRhiTexture *objRangeTex = nullptr;
        QSize objMediumSize;
        // IL GAS DELLA SCENA FUORI DAGLI OGGETTI COL LORO (kHolesFunc): la lista
        // dei tratti interni di ogni pixel e i programmi che la saltano.
        // holed: in questo fotogramma.
        bool holed = false;
        QRhiTexture *holes = nullptr;
        QRhiBuffer *crossings = nullptr;      // gli attraversamenti di una mesh (kMeshLists)
        quint32 crossingsNodes = 0;
        float crossingsPerPixel = 0.0f;       // quanti ne servono a pixel, misurati (readCrossingsPeak)
        float crossingsPeak = 0.0f;           // l'ultima misura
        int crossingsIdle = 0;                // da quante misure ne bastano molti meno
        std::shared_ptr<QRhiReadbackResult> crossingsRead;   // la misura in arrivo
        QSize crossingsSize;
        QRhiBuffer *map = nullptr;            // la mappa dell'interno di una mesh, in S3 (kMeshMap)
        int mapSize = 0;
        QRhiComputePipeline *holedCompute = nullptr;
        QRhiGraphicsPipeline *holedComposite = nullptr;
        QRhiShaderResourceBindings *holedCompositeSrb = nullptr;
        QString holedBuiltFor;
        // Questo fotogramma: il gas della scena c'e', e gli oggetti col gas, immagine
        // per immagine, dal piu' lontano (composeVolume).
        bool sceneGas = false;
        struct Gas {
            SurfaceObject *object;
            int image;
            SurfaceObject::Volume::Image &view() const { return object->volume.images[image]; }
        };
        std::vector<Gas> gasObjects;
    };
    VolumeState m_vol;
    QString volumeSpaceDefines() const;
    QString volumeRayCode() const;
    QString volumeSource(bool compute, const QString &code, bool holed = false) const;
    void forgetVolumePrograms();   // si rifanno al prossimo fotogramma
    bool buildVolumePrograms(bool holed, QRhiComputePipeline *&compute, QRhiGraphicsPipeline *&composite,
                             QRhiShaderResourceBindings *compositeSrb);
    bool ensureVolumeHoles(const QSize &outputSize, int layers);
    bool ensureHoledPrograms();
    // L'interno di un oggetto, di ray marching o parametrico: chiuso, aperto, non
    // ancora saputo.
    SurfaceObject::VolumeInside::State volumeInsideState(const SurfaceObject &o) const;
    bool volumeSeeThrough(const SurfaceObject &o) const;
    // Gli attraversamenti di una superficie parametrica (kMeshLists).
    bool ensureCrossings(const QSize &outputSize);
    void readCrossingsPeak(QRhiCommandBuffer *cb);
    void readMeshPairs(SurfaceObject &o, QRhiCommandBuffer *cb);
    bool ensureMeshCrossings(SurfaceObject &o);
    void setMeshCrossingsBindings(SurfaceObject &o);
    // map: nella mappa dell'interno (S3, kMeshMap) invece che nella vista.
    void drawMeshCrossings(SurfaceObject &o, QRhiCommandBuffer *cb, const QSize &outputSize, bool map);
    bool ensureVolumeTargets(const QSize &size);
    bool ensureVolumeGrid(const QSize &outputSize, bool env);
    // Prima del main pass; false = niente volume in questo fotogramma.
    // ubos: i blocchi degli oggetti di questo fotogramma (i cursori).
    bool renderVolumeGrid(QRhiCommandBuffer *cb, const QSize &outputSize,
                          QRhiResourceUpdateBatch *&updates, const std::vector<UboData> &ubos);
    // Quante immagini di un oggetto si vedono: due in S3 da dentro.
    int volumeImageCount() const { return curvedView() == CurvedView::Inside && m_spherical ? 2 : 1; }
    // I volumi degli oggetti da disegnare (in scena, accesi, col dentro).
    std::vector<SurfaceObject *> objectVolumesToDraw() const;
    bool ensureObjectVolumeTextures();
    // I programmi del volume di un oggetto: la profondita' del suo interno, la
    // sua griglia, il gas per pixel (con le stelle, se il codice le da'), e la
    // lista dell'interno per il gas della scena (ensureObjectHoles).
    QString objectVolumeSource(SurfaceObject &o, int kind, const QString &code);
    QString curvedRayLibrary(SurfaceObject &o);
    bool ensureObjectVolumePrograms(SurfaceObject &o);
    void setObjectVolumeBindings(SurfaceObject &o);
    bool ensureObjectHoles(SurfaceObject &o);
    void setObjectHolesBindings(SurfaceObject &o);
    void releaseObjectVolume(SurfaceObject &o);
    SurfaceObject *objectAt(int index) const;
    // Dopo gli opachi, dentro il main pass: lo chiude, compone, lo riapre.
    void composeVolume(QRhiCommandBuffer *cb, const QSize &outputSize);
    // Aperto o chiuso, per gli oggetti che lo chiedono (selezionato, o col
    // volume acceso): una lettura asincrona quando cambia il campo.
    QRhiResourceUpdateBatch *runVolumeInsideProbes(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *updates,
                                                   const std::vector<UboData> &ubos);
    void releaseVolumeInside(SurfaceObject &o);
    void setVolumeInsideBindings(SurfaceObject &o);
    // Il codice dell'utente da cui nasce il campo di un'implicita, e se legge
    // il tempo e la texture (nel dubbio si'): chi lo campiona sa quando rifarlo.
    static QString implicitUserCode(const SurfaceObject &o);
    static bool implicitCodeReadsTime(const QString &code);
    static bool implicitCodeReadsTexture(const QString &code);
    void releaseVolumeResources();




    QRhiBuffer *m_bgUbo = nullptr;

    UboData m_uboData;

    // ==========================================================
    // MULTI-MESH: UBO ad array + dynamic offset
    // ==========================================================
    // I limiti u_min/u_max/v_min/v_max e u_meshIndex sono per-parte, ma sono
    // uniform: servono N blocchi nello stesso buffer, uno per parte, e ogni draw
    // call ne seleziona uno con un dynamic offset. Alternativa scartata: N
    // updateDynamicBuffer sullo stesso blocco, che serializzerebbe i draw.
    //
    void ensureDynamicBindings(SurfaceObject &o, QRhiTexture *tex);
    bool ensureUboCapacity(SurfaceObject &o, int partCount);

    // SEZIONE TRASPORTATA DEI TUBI. Una passata compute a ogni frame, prima
    // del disegno, distribuisce gli anelli lungo la curva PROIETTATA (fitti
    // dove la tangente gira in fretta), porta la sezione da un anello al
    // successivo (trasporto parallelo) e scrive in tubeFrameTex, due texel
    // per anello e una riga per tubo, sezione + u dell'anello e tangente; il
    // vertex li legge (slot 2, tubeTransportedRing in surface.vert). Il compute
    // e' il vertex stesso ridotto a libreria di funzioni, quindi curva,
    // rotazioni e proiezione sono le stesse del disegno. Senza compute (o
    // RGBA32F in load/store) la texture non esiste e restano gli anelli
    // uniformi in u con l'orientamento locale di sempre.
    static constexpr int kTubeFrameMaxRings = 1024;   // = TUBE_MAX_RINGS nel compute
    static constexpr int kTubeFrameMaxParts = 64;
    // Campioni fitti della curva per tubo, per distribuire gli anelli (=
    // TUBE_MAX_SAMPLES nel compute: al piu' 2048 intervalli).
    static constexpr int kTubeFrameMaxSamples = 2049;
    static constexpr int kTubeFrameWorkVec4 = kTubeFrameMaxParts * kTubeFrameMaxRings * 3 + kTubeFrameMaxParts * 2
                                              + kTubeFrameMaxParts * kTubeFrameMaxSamples;
    void createTubeFrameResources(SurfaceObject &o);
    void buildTubeFramePipeline(SurfaceObject &o, const QString &vertexSource);
    void releaseTubeFramePipeline(SurfaceObject &o);
    // Sull'oggetto selezionato: per chi sta fuori da GLWidget (MainWindow,
    // test). Dentro GLWidget si passa sempre l'oggetto in modo esplicito.
    void releaseTubeFramePipeline() { releaseTubeFramePipeline(*m_obj); }
    // La passata gira in questo frame: tubo a schermo e pipeline pronta.
    bool tubeFramesActive(const SurfaceObject &o) const;
    // Sull'oggetto selezionato: per chi sta fuori da GLWidget (MainWindow,
    // test). Dentro GLWidget si passa sempre l'oggetto in modo esplicito.
    bool tubeFramesActive() const { return tubeFramesActive(*m_obj); }
    // Lo slot 2 di ogni binding della superficie: la texture delle direzioni,
    // o la dummy dove non c'e' (il layout deve essere lo stesso per tutte).
    QRhiShaderResourceBinding tubeFramesBinding(const SurfaceObject &o) const;

    // LATI DELLA MESH CUSTOM (flusso geodetico) PER IL BORDO. I vertici della
    // mesh custom sono posizioni, non parametri: lo shader non sa calcolare il
    // punto in (u, v) da cui il bordo costruisce i suoi tubi. setCustomMesh
    // copia allora i quattro lati della griglia, ciascuno con la riga accanto
    // verso l'interno, in borderEdgeTex (RGBA32F, un texel per punto, righe
    // in kBorderEdgeRows; nell'ultima, texel 0, numU e numV della griglia), e il
    // vertex li legge (slot 3, borderRawPoint in surface.vert). Senza RGBA32F la
    // texture non esiste e il flusso geodetico resta senza bordo.
    static constexpr int kBorderEdgeMaxSamples = 1024;   // griglia geodetica: al piu' 501 punti per lato
    static constexpr int kBorderEdgeRows = 9;
    void createBorderEdgeResources(SurfaceObject &o);
    void setBorderEdges(const QVector<QVector<QVector4D>> &grid, const std::vector<char> &drawnQuad);
    // Il bordo si puo' disegnare sulla mesh corrente: sempre sulle superfici,
    // sulla mesh custom solo se c'e' la texture dei lati.
    bool borderSupported(const SurfaceObject &o) const { return !o.isCustomMesh || o.borderEdgeTex; }
    // Lo shader dell'oggetto costruisce un tubo attorno a una curva (IS_TUBE) o
    // il bordo a tubi (HAS_BORDER): le condizioni con cui si compone (una sede
    // sola, createVertexShaderSource e compagne le leggono da qui).
    bool drawsAsTube(const SurfaceObject &o) const {
        return o.engine && o.engine->isTubeModeActive() && !o.engine->isScriptModeActive() && !o.isCustomMesh;
    }
    bool drawsBorder(const SurfaceObject &o) const { return o.borderRadius > 0.0f && borderSupported(o); }
    // Lo slot 3 di ogni binding della superficie: i lati della mesh custom, o
    // la dummy.
    QRhiShaderResourceBinding borderEdgesBinding(const SurfaceObject &o) const;

    // LATI DEL BORDO COPERTI. Un tratto di lato non e' un bordo se un'altra
    // parte della superficie ci passa sopra e prosegue in un'altra direzione:
    // le cuciture, le giunture fra le patch del Calabi-Yau, i lati che si
    // ripiegano (Oloid) o che avvolgono piu' volte la stessa curva (Wound
    // Sphere), i poli, e i tratti di orlo che passano DENTRO un'altra mesh (le
    // fasce dell'Octahedron Bands dove si incrociano). La CPU non sa valutare
    // gli script, e nel vertex ogni punto del bordo dovrebbe confrontarsi con
    // tutta la superficie: una passata compute in quattro tempi
    // (buildSharedEdgePipeline) campiona i lati e una griglia dell'interno di
    // ogni parte in sharedEdgeSamples, racchiude blocchi di celle in sfere
    // (sharedEdgeTiles), decide per ogni campione dei lati se e' coperto
    // (sharedEdgeRaw) e, ripuliti i tratti corti, lo scrive in
    // sharedEdgeTex (colonna = campione, riga = parte * 4 + lato). Il vertex nasconde i lati coperti per intero e, finche' la
    // passata e' attiva, non rifa' il suo test delle cuciture; il fragment
    // scarta i tratti coperti (slot 4, borderEdgeShared e borderFragmentCovered
    // negli shader). Come i tubi, il compute e' il vertex stesso ridotto a
    // libreria, con `mesh` dalla tabella delle parti (sharedEdgeParts:
    // dominio e indice di ciascuna). Si costruisce al primo frame col bordo
    // acceso o alla sonda, e gira solo quando la geometria cambia
    // (sharedEdgeKey: costanti, tempo, parti; le rotazioni no). Le quattro
    // passate leggono la fase da blocchi UBO propri, dopo quelli del bordo
    // (u_isBorder = 10, 11, 12, 13; quattro per istante della sonda).
    // Senza compute la texture non esiste e resta il test del vertex
    // (cuciture diritte e ritorte, poli).
    // Le mesh custom (flusso geodetico) fanno il test sulla CPU, per lato
    // intero, sulla mesh disegnata: vedi setBorderEdges.
    static constexpr int kSharedEdgeMaxParts = 64;
    static constexpr int kSharedEdgeSamples = 256;    // intervalli per lato (= EDGE_SAMPLES negli shader)
    static constexpr int kSharedEdgeGrid = 64;        // celle per lato del dominio (= GRID)
    static constexpr int kSharedEdgeTileCells = 8;    // celle per lato di un blocco (= TILE)
    static constexpr int kSharedEdgeTiles = (kSharedEdgeGrid / kSharedEdgeTileCells) * (kSharedEdgeGrid / kSharedEdgeTileCells);
    static constexpr int kSharedEdgePartVec4 = 8 * (kSharedEdgeSamples + 1) + (kSharedEdgeGrid + 1) * (kSharedEdgeGrid + 1);
    static constexpr int kBorderProbeInstants = SurfaceObject::kBorderProbeInstants;
    static constexpr float kBorderProbeStep = SurfaceObject::kBorderProbeStep;
    static constexpr int kBorderProbeWatchMs = SurfaceObject::kBorderProbeWatchMs;
    void finishBorderProbe(SurfaceObject &o);
    void setBorderAvailability(SurfaceObject &o, BorderAvailability a);
    void createSharedEdgeResources(SurfaceObject &o);
    void buildSharedEdgePipeline(SurfaceObject &o);
    void releaseSharedEdgePipeline(SurfaceObject &o);
    void setSharedEdgeBindings(SurfaceObject &o);
    // La passata si puo' usare in questo frame: parametrico (niente tubo ne'
    // mesh custom), pipeline pronta. Anche a bordo spento, come sonda.
    bool sharedEdgesActive(SurfaceObject &o);
    // Sull'oggetto selezionato: per chi sta fuori da GLWidget (MainWindow,
    // test). Dentro GLWidget si passa sempre l'oggetto in modo esplicito.
    bool sharedEdgesActive() { return sharedEdgesActive(*m_obj); }
    // Lo slot 4 di ogni binding della superficie: i lati coperti, o la dummy.
    QRhiShaderResourceBinding sharedEdgesBinding(const SurfaceObject &o) const;
    // Il vertex ridotto a libreria per un compute: ingressi e uscite globali,
    // main rinominato in `mainName`, gl_Position sostituita da `position`,
    // gl_InstanceIndex a 0 (la doppia immagine di S3: l'immagine diretta).
    // Vuoto se manca #version.
    static QString vertexAsComputeLibrary(const QString &vertexSource, const QString &define,
                                          const QString &mainName, const QString &position);


    // ==========================================================
    // RISORSE QRHI IMPLICIT (RAY MARCHING)
    // ==========================================================
    void buildImplicitPipeline(SurfaceObject &o);
    // La pipeline con cui disegnare un oggetto in ray marching: quella di
    // sempre, o per uno TRASPARENTE la variante che non scrive la profondita'
    // (la prima faccia di un trasparente nascondeva tutto cio' che gli stava
    // dietro, anche un altro trasparente).
    QRhiGraphicsPipeline *implicitPipelineFor(SurfaceObject &o, bool transparent);
    // Il ray marching trasparente con OGGETTI OPACHI in scena si disegna in due
    // parti (la riflessione della prima faccia, e il resto alla profondita'
    // dell'uscita), cosi' il test di profondita' toglie la parte che sta dietro
    // un opaco. Le due pipeline (senza scrittura della profondita'), costruite
    // al primo uso; false se non si e' riusciti a farle.
    bool implicitSplitPipelines(SurfaceObject &o, QRhiGraphicsPipeline *&front, QRhiGraphicsPipeline *&rest);
    // Almeno un altro oggetto IN SCENA che disegna qualcosa di opaco.
    bool sceneHasOpaqueBesides(const SurfaceObject &o) const;
    QRhiGraphicsPipeline *newImplicitNoDepthWritePipeline(SurfaceObject &o, const QShader &vs, const QShader &fs);
    // splitPass: 0 lo shader di sempre; 1 e 2 le due parti del disegno diviso
    // del ray marching trasparente (RM_SPLIT_PASS nel template).
    QString createImplicitFragmentShader(SurfaceObject &o, int splitPass = 0);
    QString createBackgroundFragmentShader(bool isTextureMode, const QString &customCode);

public:
    // Riarma il dominio di riferimento delle texCoord geodetiche: il prossimo
    // calcolo lo rifissa sull'intervallo corrente. La chiamano i percorsi che
    // stabiliscono un nuovo "stato di partenza" -- load di preset/record e
    // reset di modalita' -- MAI un semplice cambio di limiti, che e' proprio il
    // caso in cui il riferimento deve restare fermo.
    void resetGeodesicUvReference() { m_obj->uvRefValid = false; }

private:


    // ==========================================================
    // RENDERING & TEXTURE STATE
    // ==========================================================
    bool applyToActiveMeshPart(const std::function<void(MeshPart&)> &fn);
    // Modalita' con cui una parte va DISEGNATA: la sua se dichiarata, ma in
    // ambito "All" (uniform) vince sempre il globale. Punto unico, cosi' render
    // e partizione wireframe/solido non possono divergere.
    int effectivePartRenderMode(const SurfaceObject &o, const MeshPart &p) const {
        return o.meshAppearanceUniform ? o.renderMode : p.effectiveRenderMode(o.renderMode);
    }
    // Sposta di 'delta' il passo wireframe della parte selezionata. Ritorna
    // false se non c'e' una parte attiva: il chiamante ricade sul globale.
    bool adjustActiveWireframeStep(bool isU, int delta);
    // Luce di riempimento (headlight): della vista, comune a tutti gli oggetti.
    // 0 = spenta: il default riproduce esattamente l'illuminazione storica.
    float m_fillLight = 0.0f;
    // Binding del bordo: quelli della sua immagine, se ne ha una caricata.
    QRhiShaderResourceBindings *borderBindings(const SurfaceObject &o) const;


    bool m_useBackgroundTexture = false;
    int m_bgSkyMode = BgFixed;      // vedi setBackgroundSkyMode
    bool m_bgIsScript = false;
    float m_fullViewAspect = 0.0f;  // vedi setFullViewAspect
    QString m_bgImagePath;          // vedi backgroundImagePath
    // defaultBackgroundColor (librarymanager.h): 77 su 255, il valore che il Save scrive.
    QVector3D m_bgColor = QVector3D(77.0f / 255.0f, 77.0f / 255.0f, 77.0f / 255.0f);
    int m_lightingMode4D = 0;


    // ==========================================================
    // 2D / FLAT VIEW STATE
    // ==========================================================
    bool m_isFlatView = false;
    bool m_volumeZoomMode = false;
    // true tra beginHiResCapture/endHiResCapture: il color buffer è già fissato
    // alla risoluzione di export, quindi getFrameForVideo NON deve riscalare.
    bool m_hiResCapture = false;
    QSize m_captureOutputSize;      // l'uscita chiesta a beginHiResCapture (vedi captureRenderSize)
    bool m_panorama360Capture = false;   // vedi setPanorama360Capture
    bool m_captureResample = true;  // vedi setCaptureResampling
    // true durante l'esportazione video: il rendering e' frame-by-frame (con
    // cattura + scrittura su disco tra i frame), quindi gli intervalli sono
    // naturalmente lentissimi -> il watchdog di performance darebbe un FALSO
    // avviso "il rendering rallenta". Lo si disattiva mentre e' true.
    bool m_isRecording = false;
    int m_flatViewTarget = 0;
    // BUFFER DI LAVORO della vista 2D: e' cio' che il mouse muove e cio' che il
    // fragment legge per la parte in editing. NON e' la trasformazione globale:
    // vedi globalTexZoom/Pan/Rotation qui sotto.
    float m_flatZoom = 1.0f;
    float m_flatRotation = 0.0f;
    QVector2D m_flatPan;
    // Inquadratura e colori della texture di SFONDO: unica, non per-parte.
    // Finche' nessuno scrive i colori lo sfondo usa quelli della superficie.
    float m_bgZoom = 1.0f;
    float m_bgRotation = 0.0f;
    QVector2D m_bgPan;
    QVector3D m_bgTexCol1, m_bgTexCol2;
    bool m_bgTexColorsSet = false;


    // ==========================================================
    // CAMERA & TRANSFORMATIONS STATE
    // ==========================================================
    QMatrix4x4 m_projection;
    QMatrix4x4 m_view;

    QVector3D m_cameraPos;
    // La camera in H3 (vedi setHyperbolicSpace): dal riferimento della camera
    // al mondo, posizione = m_h3Camera * origine; guarda lungo -z come quella
    // euclidea. m_cameraPos e gli angoli restano quelli della scena euclidea.
    bool m_hyperbolic = false;
    H3::Matrix m_h3Camera = H3::Matrix::identity();
    // Raggi di curvatura per unita' della scena (1 / raggio di curvatura).
    double m_h3RadiiPerSceneUnit = 1.0 / kH3DefaultCurvatureRadius;
    // La camera d'apertura col raggio di allora (hyperbolicStartCamera).
    H3::Matrix m_h3StartCamera = H3::Matrix::identity();
    double m_h3StartRadiiPerSceneUnit = 1.0 / kH3DefaultCurvatureRadius;
    // La camera in S3 (setSphericalSpace), con gli stessi significati di
    // quelle di H3 qui sopra: dal riferimento della camera al mondo, raggi
    // per unita' della scena, camera d'apertura col raggio di allora.
    bool m_spherical = false;
    S3::Matrix m_s3Camera = S3::Matrix::identity();
    double m_s3RadiiPerSceneUnit = 1.0 / kS3DefaultCurvatureRadius;
    S3::Matrix m_s3StartCamera = S3::Matrix::identity();
    double m_s3StartRadiiPerSceneUnit = 1.0 / kS3DefaultCurvatureRadius;
    double m_s3FogDensity = kS3DefaultFogDensity;   // la nebbia (setSphericalFogDensity)
    double m_s3ChartZoom = 1.0;          // la carta ortogonale: ingrandimento (zoomSphericalChart)
    QVector2D m_s3ChartCentre;           // e centro della finestra, nelle coordinate della carta
    Space4::Matrix m_s3ChartSlide = Space4::Matrix::identity();   // e scorrimento (slideSphericalChart)
    // LA SCENA CURVA ACCESA (vedi curvedCamera): lo spazio, i raggi per unita'
    // della scena, la camera da scrivere.
    Curved::Space curvedGeometry() const {
        return Curved::Space(m_spherical ? Curved::Geometry::Spherical : Curved::Geometry::Hyperbolic);
    }
    double curvedK() const { return m_spherical ? m_s3RadiiPerSceneUnit : m_h3RadiiPerSceneUnit; }
    Space4::Matrix &curvedCameraRef() { return m_spherical ? m_s3Camera : m_h3Camera; }
    // La camera d'apertura della scena curva accesa, col raggio di adesso.
    void setCurvedStart(const Space4::Matrix &start);
    // Il reticolo (setSceneLattice): gli spigoli del pezzo attorno
    // all'origine come riferimenti (H3::frameTowards, generati alla prima
    // accensione), la cella che contiene la camera (si cammina dal fotogramma
    // prima), e la pipeline propria: un tubo canonico lungo z (VBO statico),
    // una matrice di Lorentz per istanza (camera^-1 * cella * spigolo, in double
    // sulla CPU: ogni spigolo e' ricentrato su se stesso, niente perdita di
    // precisione lontano), il suo blocco uniform (LatticeUBO, uguale nei due stadi).
    bool m_sceneLattice = false;
    H3::Matrix m_h3LatticeCell = H3::Matrix::identity();
    // I PEZZI: gli spigoli in ordine di distanza dal centro della cella
    // (reach: il piu' lontano dei due estremi), cosi' la densita' ne disegna i
    // primi; fine = quanti col tubo intero (gli altri, lontani, col tubo
    // semplice). Due pezzi, generati al primo uso: attorno alla cella della
    // camera in prospettiva, piu' grande e attorno alla cella centrale nella
    // vista da fuori (hyperbolicLatticePiece sceglie e genera).
    // I vertici (per le loro sfere) allo stesso modo: una
    // traslazione dall'origine per vertice, in ordine di distanza.
    struct LatticePiece {
        std::vector<H3::Matrix> edges;
        std::vector<double> reach;
        std::vector<H3::Matrix> vertices;
        std::vector<double> vertexReach;
    };
    LatticePiece m_h3LatticeAround;
    LatticePiece m_h3LatticeWhole;
    LatticePiece &hyperbolicLatticePiece();
    double m_sceneLatticeDensity = 1.0;
    // Colore base delle pareti (prima della luce): nel LatticeUbo, color.
    QColor m_sceneLatticeColor = defaultSceneLatticeColor();
    double m_sceneLatticeThickness = kSceneLatticeDefaultThickness;
    bool m_sceneLatticeUniform = false;
    // IL PEZZO DEL {4,3,4} DI R3, nel reticolo dei lati (cubo centrale
    // [-1/2, 1/2]^3), generato al primo uso e uguale ovunque: gli spigoli come
    // inizio (x, y, z) e asse (w: 0 x, 1 y, 2 z), in ordine di distanza dal
    // centro della cella come quelli di H3; i vertici per le loro sfere. Al
    // fotogramma si sposta nella cella della camera.
    struct FlatLatticePiece {
        std::vector<QVector4D> edges;
        std::vector<double> reach;
        std::vector<QVector3D> vertices;
        std::vector<double> vertexReach;
    };
    FlatLatticePiece m_flatLatticePiece;
    const FlatLatticePiece &flatLatticePiece();
    // IL {4,3,4} NEL PANORAMA (prepareFlatLattice, drawSceneLattice): ogni
    // istanza in tre copie per la cucitura dietro la camera, come le mesh;
    // gli spigoli entro due lati dalla camera (i primi m_flatPanoramaNear, in
    // ordine di distanza) col tubo fitto, che si curva.
    int flatLatticeCopies() const { return panoramaView() ? 3 : 1; }
    int m_flatPanoramaNear = 0;
    // IL RETICOLO DI S3, tutto (e' finito): gli spigoli come riferimenti
    // (S3::frameTowards) con la loro lunghezza, i vertici come traslazioni
    // dall'origine, lo spigolo piu' corto; generati quando cambiano reticolo
    // o suddivisione, uguali per ogni camera. Le istanze (le due immagini, o
    // le due palle della carta ortogonale, o una) vanno nella GPU solo
    // quando cambiano: a ogni fotogramma cambia la vista (LatticeUbo::view).
    struct SphericalLatticePiece {
        std::vector<S3::Matrix> edges;
        std::vector<double> lengths;
        std::vector<S3::Matrix> vertices;
        double shortest = 1.0;
        S3::Tiling tiling = S3::Tiling::Cubes8;
        int subdivisions = 0;   // 0: non ancora generato
    };
    S3::Tiling m_s3Tiling = S3::Tiling::Cubes8;
    int m_s3Subdivisions = kS3DefaultLatticeSubdivisions;   // la richiesta (setSphericalLatticeSubdivisions)
    QRhiBuffer *m_s3LatticeInstances = nullptr;
    int m_s3LatticeInstanceImages = 0;   // 0: da ricaricare
    // Molti spigoli (oltre kS3DenseLatticeEdges): tubi corti a 4 anelli e
    // sfere semplici, come gli spigoli lontani della vista da fuori di H3.
    bool m_s3LatticeDense = false;
    SphericalLatticePiece m_s3LatticePiece;
    const SphericalLatticePiece &sphericalLatticePiece();
    double m_flatLatticeSide = flatLatticeSideForRadius(kH3DefaultCurvatureRadius);
    int m_hyperLatticeParts = kHyperLatticeDefaultParts;
    double m_hyperLatticeSide = kHyperLatticeDefaultSide;
    // Del fotogramma: spigoli disegnati, dove finisce ciascuna delle quattro
    // fasce della vista da fuori (in prospettiva tutte a m_latticeDrawn), e da
    // quale pezzo; le sfere dei vertici, di cui intere, e dove cominciano le
    // loro istanze nel buffer.
    int m_latticeDrawn = 0;
    int m_latticeTierEnd[4] = { 0, 0, 0, 0 };
    int m_latticeVerticesDrawn = 0;
    int m_latticeVerticesFine = 0;
    int m_latticeVertexInstance = 0;
    bool m_latticeWholeDraw = false;
    QRhiGraphicsPipeline *m_latticePipeline = nullptr;
    QRhiShaderResourceBindings *m_latticeSrb = nullptr;
    QRhiBuffer *m_latticeUbo = nullptr;
    QRhiBuffer *m_latticeVbo = nullptr;
    QRhiBuffer *m_latticeInstances = nullptr;        // prospettiva: a ogni fotogramma
    QRhiBuffer *m_latticeWholeInstances = nullptr;   // vista da fuori: caricate una volta
    // Le maglie canoniche nel VBO, in quest'ordine: il tubo della prospettiva,
    // i quattro della vista da fuori (dal piu' fitto), la sfera intera, la
    // semplice (primo vertice e quanti).
    // Poi il tubo corto degli spigoli fitti di S3 (4 anelli, 6 lati).
    enum LatticeMeshKind { LatticeTubePerspective, LatticeTubeArc0, LatticeTubeArc1, LatticeTubeArc2, LatticeTubeArc3,
                           LatticeTubeShort, LatticeSphereFine, LatticeSphereCoarse,
                           // La gabbia uniforme: nastri bombati di 8, 32, 16 e 4 tratti (Thin: con
                           // meno strisce di traverso), e il disco dei vertici.
                           LatticeRibbon8, LatticeRibbon32, LatticeRibbon16, LatticeRibbon8Thin, LatticeRibbon4,
                           LatticeDisc,
                           LatticeMeshCount };
    struct LatticeMesh { int first = 0; int count = 0; };
    LatticeMesh m_latticeMesh[LatticeMeshCount];
    std::vector<float> m_latticeVertices;   // le maglie canoniche, fino al caricamento nel VBO
    // Nella vista da fuori, la fine della seconda fascia di tubi e delle sfere
    // intere (in raggi): kLatticeFineReach al raggio di sempre, piu' in la' per
    // i tubi piu' spessi (stessa larghezza sullo schermo).
    double hyperbolicLatticeFineReach() const;
    bool m_latticeVboUploaded = false;
    // Prima del render pass: cella della camera, istanze, uniform (e la
    // pipeline, la prima volta; outputSize per il tubo piu' sottile in pixel).
    // Nel render pass: il disegno, dopo gli oggetti opachi e prima dei trasparenti.
    // In R3 lo stesso (prepareFlatLattice): istanze affini nel riferimento
    // della camera, ogni fotogramma, nella rotazione della scena.
    void prepareHyperbolicLattice(QRhiResourceUpdateBatch *updates, const QSize &outputSize);
    void prepareFlatLattice(QRhiResourceUpdateBatch *updates, const QSize &outputSize);
    // IN ORTOGONALE il {4,3,4} grande quanto la finestra (decisione
    // dell'utente, 2026-12-06; glwidget.cpp): il pezzo si fa per la finestra,
    // attorno al punto che la camera guarda. Le istanze stanno nel reticolo e
    // la vista nel blocco: si rifanno solo quando il pezzo cambia
    // (m_flatOrthoKey; m_flatOrthoKeyValid falso quando le istanze sono di un
    // altro pezzo). flatOrthoLatticeDepth: quanto e' spesso, in unita' della
    // scena attorno a quel punto (0 se non si disegna); flatOrthoLatticeFade:
    // quanto si vede (sfuma quando le celle sono troppo piccole).
    void prepareFlatLatticeOrtho(QRhiResourceUpdateBatch *updates, const QSize &outputSize,
                                 const QMatrix4x4 &toCamera);
    double m_flatOrthoKey[9] = {};
    bool m_flatOrthoKeyValid = false;
    double m_flatOrthoDepth = 0.0;
    double m_flatOrthoFade = 0.0;
    // In S3 (prepareSphericalLattice) tutti gli spigoli e i vertici, nel
    // riferimento di chi guarda; in prospettiva ogni istanza due volte, le
    // due immagini (la dispari col punto opposto, come le mesh).
    void prepareSphericalLattice(QRhiResourceUpdateBatch *updates, const QSize &outputSize);
    // In 4D (prepareHyperLattice): gli spigoli girati in 4D e tagliati dove la
    // proiezione va all'infinito; ogni istanza porta i due estremi (x, y, z, P),
    // e la proiezione, come quella delle mesh (project4D), la fa il vertex shader.
    void prepareHyperLattice(QRhiResourceUpdateBatch *updates, const QSize &outputSize);
    void drawSceneLattice(QRhiCommandBuffer *cb, const QSize &outputSize);
    bool createLatticePipeline();
    void releaseSceneLattice();
    // LA SCENA CURVA (H3 o S3, la camera di curvedCamera): le costruzioni
    // sono quelle di curvedspace.h, una volta per i due spazi.
    // Un passo nel riferimento della camera (traslazione o rotazione), a
    // destra della matrice; rifiutato se la porterebbe oltre la distanza massima.
    void moveCurvedCamera(const Space4::Matrix &localStep);
    // L'orientamento della camera trasportato nell'origine (la matrice che
    // resta togliendo la traslazione).
    QMatrix4x4 curvedCameraRotation() const;
    // GLI ASSI DELLO SCHERMO (colonne x, y, z) nel riferimento in cui sta la
    // rotazione propria di o: quelli su cui il trascinamento la gira.
    QMatrix4x4 screenAxesFor(SurfaceObject &o);
    // IL MONDO GIRATO DALL'AMBIENTE: le rotazioni dell'ambiente (GO)
    // girano tutta la scena attorno al centro (m_sceneRotation): in H3 anche il
    // reticolo e il cielo, che e' il bordo del mondo. Per loro la camera e' quella
    // vista dal mondo girato: rotazione della scena^-1 * camera. Gli oggetti la
    // ricevono gia' nella loro posa (hyperbolicObjectMatrices, sphericalObjectMatrices).
    Space4::Matrix curvedSceneRotation() const;
    Space4::Matrix curvedWorldCamera() const;
    // Per il cielo: l'orientamento della camera del mondo girato, trasportato
    // nel centro; in H3 la sua posizione nella palla di Poincare'.
    QMatrix4x4 curvedSkyRotation() const;
    QVector3D hyperbolicCameraInBall() const;
    // ORTOGONALE (vista da fuori): la mezza altezza della finestra in
    // coordinate della carta di fuori (in H3 poco piu' di 1: tutta la palla di
    // Poincare'), e lo spostamento laterale della camera euclidea (x, y della
    // camera nella carta, nel riferimento della vista: zero se guarda il
    // centro). Una sede sola per la proiezione e il cielo.
    float curvedOrthoHalfHeight() const;
    float hyperbolicOrthoHalfHeight() const { return curvedOrthoHalfHeight(); }   // il nome dei test di H3
    QVector2D curvedOutsideOffset() const;
    // Il riferimento da cui si guarda: in prospettiva la camera stessa; nella
    // vista da fuori il suo orientamento trasportato nel centro della scena
    // (la carta e' centrata li'), nella carta ortogonale di S3 anche lo
    // scorrimento fra le palle (slideSphericalChart). camera e'
    // curvedCamera() per gli oggetti, curvedWorldCamera() per reticolo e cielo.
    Space4::Matrix curvedViewer(const Space4::Matrix &camera) const;
    // I PATH DELLA CAMERA nella scena curva: la posa che il path consegna
    // (posizione, bersaglio, alto e rollio, in unita' della scena, come per la
    // camera euclidea) diventa la camera dello spazio. La posizione e il
    // bersaglio sono vettori dal centro della scena, come le posizioni degli
    // oggetti (mappa esponenziale nell'origine); la camera guarda verso il
    // bersaglio lungo la geodetica, l'alto e' nel riferimento portato
    // dall'origine. Entro la distanza massima dal centro (Curved::lookAtCamera).
    void setCurvedCameraLookAt(const QVector3D &pos, const QVector3D &target, const QVector3D &up, float rollDeg);
    void setHyperbolicCameraLookAt(const QVector3D &pos, const QVector3D &target, const QVector3D &up, float rollDeg) {
        setCurvedCameraLookAt(pos, target, up, rollDeg);
    }
    // La stessa camera, senza scriverla (framePathPose).
    Space4::Matrix curvedLookAtMatrix(const QVector3D &pos, const QVector3D &target, const QVector3D &up,
                                      float rollDeg) const;
    // La posa di un oggetto in H3 per l'UBO. L'isometria che porta il suo
    // centro nel riferimento della camera (camera^-1 * rotazione della scena *
    // traslazione nella sua posizione) e' m = k * spinta lungo z di R * kp.
    // `local` = kp * rotazione e scala dell'oggetto in raggi di curvatura (va
    // in u_mMatrix), `lorentz` = k nel 3x3, R in (3,3) e in (0,3) la scelta
    // dello spessore dei tubi (va in u_mvMatrix).
    // Il vertex shader (HYPERBOLIC, hyperbolicPoint) fa il resto.
    void hyperbolicObjectMatrices(SurfaceObject &o, QMatrix4x4 &local, QMatrix4x4 &lorentz);
    // La posa di un oggetto in S3 per l'UBO. Niente scomposizione: in S3 le
    // coordinate non superano 1 e il prodotto in float non perde cifre.
    // `local` = rotazione e scala dell'oggetto in raggi di curvatura (va in
    // u_mMatrix), `view` = l'isometria che porta il suo centro nel riferimento
    // di chi guarda, intera (va in u_mvMatrix; l'immagine 1 la cambia di segno
    // nello shader). Il vertex shader (SPHERICAL, sphericalPoint) fa il resto.
    void sphericalObjectMatrices(SurfaceObject &o, QMatrix4x4 &local, QMatrix4x4 &view);
    QVector4D m_cameraPos4D = QVector4D(0.0f, 0.0f, 4.0f, 4.0f);
    QVector4D m_observerPos = QVector4D(0.0f, 0.0f, 0.0f, 4.0f);
    // QUOTA DEL PIANO DI SEZIONE (sotto-tab Cross Section): il valore di p a cui
    // si taglia l'ipersuperficie. Stato PROPRIO e non m_observerPos.w, che e' la
    // DISTANZA dell'osservatore 4D per la proiezione parametrica e parte da 4.0:
    // usarla come quota farebbe nascere la sezione fuori dall'oggetto (schermo
    // vuoto). I tasti P+/P- del dock 4D scrivono questa.
    float m_crossSectionP = 0.0f;

    float m_cameraYaw;
    float m_cameraPitch;
    float m_cameraRoll = 0.0f;
    float m_cameraFov = 45.0f; // gradi, vedi setCameraFov()
    int m_captureLineWidth = 1;            // vedi setCaptureLineWidth
    QVector<QPoint> wireframeOffsets() const;
    void prepareWireQuads(SurfaceObject &o, QRhiResourceUpdateBatch *resourceUpdates);
    int m_captureSerial = 0;
    float m_captureVerticalScale = 1.0f;   // vedi setCaptureVerticalScale
    QVector2D m_captureShift;              // vedi setCaptureShift
    // Il campo visivo verticale con cui si disegna: m_cameraFov, scalato in
    // tangente durante una cattura d'immagine.
    float effectiveCameraFov() const;
    // LA PARTE DELLA VISTA CHE ENTRA NELL'IMMAGINE, per cio' che si disegna
    // a schermo intero senza proiezione (lo sfondo in modalita' fissa, la
    // vista piatta 2D): (kx, ky, sx, sy) con ndc_vista = (ndc_immagine - s) * k,
    // la stessa finestra che la proiezione da' alle mesh (rapporto
    // dell'immagine, campo verticale ridotto, riquadro spostato). (1, 1, 0, 0)
    // a schermo: k vale solo nelle catture e non supera mai 1 (un video piu'
    // largo della vista stira lo sfondo come prima, invece di uscirne).
    QVector4D captureViewWindow() const;
    bool m_externalClockActive = false; // vedi setExternalClockActive()
    bool setCustomMesh(SurfaceObject &o, const QVector<QVector<QVector4D>>& grid, bool tolerateTruncated,
                       float uMin, float uMax, float vMin, float vMax);
    // Orologio di scena della timeline: vedi sceneTime.
    float m_sceneTime = 0.0f;
    QVector3D effectivePosition(SurfaceObject &o);
    // Il path dell'oggetto al suo tempo, P compresa (w); zero per l'ambiente.
    QVector4D pathOffset(SurfaceObject &o);
    bool isOnStage(const SurfaceObject &o) const;
    // Rotazione 4D del path per gli oggetti: vedi setViewRotation4D.
    float m_viewOmega = 0.0f, m_viewPhi = 0.0f, m_viewPsi = 0.0f;
    // La rotazione della scena data dall'ambiente: vedi sceneRotation.
    SceneRotation m_sceneRotation;
    // Il riferimento del path 3D della camera: vedi cameraPathFrame.
    int m_cameraPathFrame = 0;
    // LA POSA GREZZA DEL PATH 3D, prima del riferimento (setCameraPosAndDirection3D),
    // e la camera che ne e' uscita (m_framedSet*): la ripresa al render
    // (refreshFramedCamera) parte dalla prima, e la seconda dice se nel
    // frattempo qualcun altro ha mosso la camera.
    bool m_rawPathValid = false;
    QVector3D m_rawPathPos, m_rawPathTarget;
    float m_rawPathRoll = 0.0f;
    QVector3D m_framedSetPos, m_framedSetTarget, m_framedSetUp;
    float m_framedSetRoll = 0.0f;
    Space4::Matrix m_framedSetCurved = Space4::Matrix::identity();
    // La posa del path 3D in camera (vista e, in H3, camera iperbolica), nel
    // riferimento se c'e'. fromTick: dal tick del path (avanza la scivolata
    // d'avvio); false dalla ripresa al render.
    void applyCameraPathPose(bool fromTick);
    // Posizione, bersaglio e alto del path dal riferimento al centro della scena.
    void framePathPose(QVector3D &pos, QVector3D &target, QVector3D &up);
    bool refreshFramedCamera();
    // m_view dalla camera di adesso (path o vista libera): euclideanView, la
    // stessa che legge cameraPlacement.
    void updateViewMatrix();
    QMatrix4x4 euclideanView() const;
    // La vista di una posa di path: lookAt e poi il rollio. Unica formula per
    // la camera del path (euclideanView) e per la sua posa grezza
    // (rawPathPlacement).
    static QMatrix4x4 pathLookAtView(const QVector3D &pos, const QVector3D &target, const QVector3D &up,
                                     float rollDeg);
    // Chi permette di modellare la traiettoria col mouse: vedi setPathReshapeGate.
    std::function<bool()> m_pathReshapeGate;
    // La guida libera: i comandi, chi li accende, e se la camera e' sua (vedi setDriveControls).
    DriveControls *m_driveControls = nullptr;
    std::function<bool()> m_driveGate;
    bool m_driveCamera = false;
    int m_driveTouchButtons = 0;
    bool m_driveNoCompute = false;   // i test: come un dispositivo senza compute shader
    int m_driveProbeBuildBudget = 1; // sonde da compilare in questo fotogramma (runDriveProbe)
    // La sonda degli urti (glwidget_drive.cpp): accesa con la camera della guida
    // e gli urti; nel render, dopo runObjectCompute; liberata con l'oggetto.
    bool driveCollisionsOn() const;
    QRhiResourceUpdateBatch *runDriveProbe(SurfaceObject &o, QRhiCommandBuffer *cb,
                                           QRhiResourceUpdateBatch *resourceUpdates);
    QRhiResourceUpdateBatch *runDriveFieldProbe(SurfaceObject &o, QRhiCommandBuffer *cb,
                                                QRhiResourceUpdateBatch *resourceUpdates);   // le implicite
    bool buildDriveProbePipeline(SurfaceObject &o, DriveProbe &probe);
    void setDriveProbeBindings(SurfaceObject &o, DriveProbe &probe);
    void releaseDriveProbe(SurfaceObject &o);
    std::vector<DrivePlacedCollider> driveColliders() const;   // quelli delle superfici in scena, letti dal vertex di adesso
    bool driveColliderUsable(const SurfaceObject &o) const;
    // La camera nello spazio del modello dell'oggetto, e quante unita' della
    // scena vale un'unita' del modello (R3, H3 e S3).
    bool driveCameraInModel(SurfaceObject &o, QVector3D *cam, float *unit);
    // Il raggio della camera negli urti delle scene curve, in raggi di curvatura.
    float driveCurvedRadius() const;
    // I triangoli vicini alla camera nella sua carta (Klein in H3, gnomonica in
    // S3), entro `reach` raggi. `step`: il passo della guida, che legge e
    // aggiorna la posa di prima (driveCarry).
    std::vector<DrivePlacedCollider> driveChartColliders(const Space4::Matrix &camera, float reach,
                                                         std::vector<DriveCollider> &store, bool step = false);
    // Un riferimento della camera (cameraPlacement) come camera di H3, col
    // raggio di adesso, entro la distanza massima dal centro.
    Space4::Matrix curvedCameraFromPlacement(const QMatrix4x4 &placement) const;
    // CIO' CHE PRECEDE LA POSA DI UN OGGETTO nel suo modello: la rotazione della
    // scena data dall'ambiente, poi le pose dei suoi riferimenti (SurfaceObject::
    // frame), dal piu' lontano, come sono ORA (path e GO compresi). Euclideo, in
    // H3, e la sola rotazione (per riportare uno spostamento visto a schermo
    // nelle coordinate dell'oggetto).
    QMatrix4x4 placementPrefix(SurfaceObject &o);
    Space4::Matrix curvedPlacementPrefix(SurfaceObject &o);
    QQuaternion placementRotation(const SurfaceObject &o) const;
    // I riferimenti di o, dal piu' lontano al piu' vicino (vuota senza).
    std::vector<SurfaceObject *> frameChain(const SurfaceObject &o) const;
    // Scena 3D: gli oggetti parametrici sono rigidi (rigidObject, setScene3D).
    bool m_scene3D = false;
    bool m_scene4D = false;
    // La posa dell'ambiente a T = 0 (o dove le rotazioni sono subentrate), per il cursore T (seekEnvironmentRotations).
    struct EnvironmentRotationBase {
        bool valid = false;
        QQuaternion rotation;
        float omega = 0.0f, phi = 0.0f, psi = 0.0f;
        SceneRotation scene;
        float time = 0.0f;   // il T di quella posa (0, o dove le rotazioni hanno preso il posto del path)
    };
    EnvironmentRotationBase m_envRotationBase;
    // Il T a cui le rotazioni dell'ambiente sono arrivate: se T e' altrove l'ha
    // mosso un altro moto (il path) e la posa di base non vale piu'.
    float m_envRotationEndT = 0.0f;
    void captureEnvironmentRotationBase();
    // La posa di base va rifatta: mai presa, T = 0, o T mosso da altro dopo.
    bool environmentRotationBaseStale() const;
    // Una rotazione 4D dell'ambiente (scatti, GO): la stessa agli oggetti.
    void rotateSelected4D(float dOmega, float dPhi, float dPsi);
    // I tasti del dock 3D sull'oggetto selezionato (virtualMove): lo spostamento
    // e il rollio come si vedono a schermo.
    void moveObjectOnScreen(const QVector3D &delta);
    void rollObjectOnScreen(float angle);
    // La posizione nuova data da tasti o mouse: entro kObjectPositionLimit, e
    // il dock la mostra (objectPositionChangedByUser).
    void placeObjectByUser(const QVector3D &position);
    // IL CENTRO DI UN OGGETTO NEL RIFERIMENTO DI CHI GUARDA, come lo disegna
    // il vertex shader: in euclideo il punto della vista (m_view per la posa,
    // objectPlacement) con w = 1; in H3 il punto dell'iperboloide nel
    // riferimento di curvedViewer (la camera, o la palla nella vista da
    // fuori), in double: vicino all'infinito il float perde la profondita'.
    // Una sede per lo spostamento col mouse e per la sua verifica (scenario
    // object-drag).
    H3::Vec4 objectCentreInView(int index);
    // IL TRASCINAMENTO NELLA CARTA ORTOGONALE DI S3 (dragObjectOnScreen,
    // decisione dell'utente, 2026-12-02): il puntatore che il mouse porta,
    // nelle coordinate della vista (palle centrate in -kS3ChartBallCentre e
    // +kS3ChartBallCentre), la palla in cui ha lasciato l'oggetto e il centro
    // che ne e' venuto. Il centro segue il puntatore dentro le palle; col
    // puntatore fuori aspetta sul bordo della sua (l'equatore); col puntatore
    // nell'altra palla ci passa. Un centro che si e' mosso da se' (un moto, la
    // scena che gira) si porta dietro il puntatore, che resta dov'era rispetto
    // a lui; un altro oggetto, o il centro passato da se' nell'altra palla, lo
    // rimette sul centro.
    struct SphericalChartDrag {
        int object = -1;
        bool right = false;
        H3::Vec4 centre{};
        double x = 0.0, y = 0.0;
    };
    SphericalChartDrag m_s3ChartDrag;
    // Lo stesso punto a schermo, in pixel della vista dall'alto a sinistra.
    // Falso dietro la camera.
    bool objectScreenPoint(int index, QPointF *pixel);
    // Il centro della scena (l'origine del mondo) nello stesso riferimento.
    H3::Vec4 sceneCentreInView() const;
    // Un punto del riferimento di chi guarda a schermo: la carta del vertex
    // shader e la proiezione. Falso dietro la camera.
    bool viewPointOnScreen(const H3::Vec4 &p, QPointF *pixel) const;
    // IL PANORAMA PER I GESTI (viewPointOnScreen, dragObjectOnScreen,
    // dragSceneOnScreen): la longitudine e la latitudine di un punto della
    // camera (falso nella camera), e lo stesso punto spostato sullo schermo di
    // (ndcX, ndcY), alla stessa distanza (la mappa di panoramaShaderCode).
    static bool panoramaAngles(double x, double y, double z, double *lon, double *lat);
    H3::Vec4 panoramaMoved(const H3::Vec4 &p, double ndcX, double ndcY) const;
    // I due casi della scena curva (H3, S3) di dragSceneOnScreen, con lo spostamento in NDC.
    bool panCurvedCamera(double ndcX, double ndcY);
    // (sx, sy): lo spostamento del contenuto nella carta di fuori (palla di
    // Poincare', stereografica), dalla NDC divisa per la scala della proiezione.
    bool panCurvedOutsideView(double sx, double sy);
    // In H3 e in S3 la scena segue l'ambiente anche senza oggetti: la scena
    // e' il mondo, col reticolo e il cielo (curvedWorldCamera). Cosi' anche in
    // R3 e in 4D col reticolo acceso: prima senza oggetti restava fermo.
    bool sceneFollowsEnvironment(const SurfaceObject &o) const {
        return (m_objects.size() > 1 || curvedSpace() || sceneLatticeShown()) && isEnvironment(o);
    }
    bool isObjectRotating(const SurfaceObject &o) const {
        return o.rotating && rotationTimer && rotationTimer->isActive();
    }

    bool m_isPathFollowing = false;   // MODALITA' camera tangent (persiste dopo stop)
    bool m_pathAnimating = false;     // path in animazione (solo per il watchdog)
    QVector3D m_pathTarget;
    QVector3D m_pathUp;
    float m_pathRoll = 0.0f;

    // --- Handoff camera al cambio path 3D<->4D (vedi beginPathHandoff) ---
    float advancePathHandoff();      // avanza il blend, torna il fattore smoothstep
    bool m_pathHandoffActive = false;
    float m_pathHandoffK = 0.0f;      // 0..1, avanzato a ogni tick del nuovo path
    QVector3D m_handoffPos;
    QVector3D m_handoffTarget;
    QVector3D m_handoffUp;
    float m_handoffRoll = 0.0f;
    QVector4D m_handoffObserver;
    QVector4D m_handoffCam4D;


    // ==========================================================
    // ANIMATION & MOTION STATE
    // ==========================================================
    // Periodo del tick di rotationTimer: UNICA fonte, usata sia dal
    // setInterval sia dalla conversione tempo->tick di advanceRotationsBy.
    // Mai duplicarlo come letterale: se i due valori divergono, live e video
    // ruotano a velocita' diverse (vedi CLAUDE.md).
    static constexpr int kRotationTickMs = 16;
    QTimer* rotationTimer;
    QTimer* m_animTimer = nullptr;
    QElapsedTimer m_surfaceTimer;

    // --- Watchdog di performance (avviso da rallentamento) ---
    // Misura l'intervallo TRA frame consecutivi (non la durata di render(): in
    // QRhiWidget render() registra solo i comandi, la GPU li esegue dopo, quindi
    // il throughput reale si legge dal ritmo dei frame, non dall'encoding CPU).
    QElapsedTimer m_frameClock;          // delta dall'ultimo frame
    QElapsedTimer m_perfGraceClock;      // finestra di grazia dopo l'export: entro
                                         // kPerfGraceMs il watchdog scarta le misure
                                         // (il transitorio di ripristino, di durata
                                         // variabile su mobile, non e' carico GPU)
    float m_avgFrameMs = 16.0f;          // media mobile (EMA) dell'intervallo, ms
    float m_slowAccumMs = 0.0f;          // tempo accumulato sotto soglia
    int   m_slowFrameRun = 0;            // campioni lenti (dt > kSlowFrameMs) consecutivi:
                                         // con l'EMA asimmetrica (salita 0.35) un singolo
                                         // picco fin quasi a 2 s porta la media oltre
                                         // soglia da solo, quindi l'immunita' ai picchi
                                         // isolati la garantisce QUESTO contatore
                                         // (avviso solo con >= kSlowRunToWarn di fila)
    int   m_hugeFrameRun = 0;            // frame consecutivi > kHugeFrameMs (>2 s): un
                                         // frame isolato = buco da inattivita' (scartato),
                                         // una SEQUENZA = collasso GPU reale (es. iPad a
                                         // 0.2 fps con RM+trasparenza) -> va segnalata
    float m_perfWarnLevelMs = 0.0f;      // livello del primo avviso (0 = armato per la
                                         // scena corrente); riarmato solo da rebuildShader()
    bool m_perfWarnDismissed = false;    // gia' avvisato per QUESTA scena: sopprime ogni
                                         // ulteriore avviso finche' non cambiano le
                                         // impostazioni (riarmo SOLO in rebuildShader(),
                                         // NON su stop/riavvio moti ne' su oscillazione)
    bool m_wasAnimating = false;         // stato anim. al frame precedente: per saltare
                                         // il primo frame dopo lo start (transitorio)



    QVector3D m_lastValidUp{0.0f, 1.0f, 0.0f};
    bool m_isFirstPathRun{true};
    // L'anti-ribaltamento del path 4D (setCameraFrom4DVectors): i fotogrammi
    // che restano dopo un salto delle equazioni (markPathUpJump).
    int m_pathUpJumpFrames = 0;

    float m_lastRealTime = 0.0f;
    // Orologio dello SFONDO, della vista; quelli di geometria e texture sono
    // dell'oggetto (SurfaceObject::timeGeom, timeTex). Ciascun orologio E' il
    // tempo mostrato (piu' kClockOrigin). Nessuna base comune: prima c'era
    // m_manualTime, sommata a tutti, con due sorgenti incompatibili (elapsed
    // reale allo stop, tempo del recorder in REC). Nel video il tempo del
    // recorder entrava due volte (velocita' doppia, partenza da zero) e ogni
    // stop/start dell'orologio faceva saltare avanti le animazioni.
    float m_timeBg = 0.0f;
    bool  m_clocksDrivenByRecorder = false;   // vedi setClocksDrivenByRecorder

    bool m_bgAnimating = false;


    // ==========================================================
    // MEMORIA DI STATO DELLA VISTA (Parametrica vs Implicita)
    // ==========================================================
    struct ViewState {
        QVector3D cameraPos = QVector3D(0.0f, 0.0f, 4.0f);
        float cameraYaw = 0.0f;
        float cameraPitch = 0.0f;
        float cameraRoll = 0.0f;
        QQuaternion rotationQuat;
        float flatZoom = 1.0f;
        float flatRotation = 0.0f;
        QVector2D flatPan = QVector2D(0.0f, 0.0f);
        // Anche la trasformazione 2D GLOBALE e' per-vista, come il buffer di
        // lavoro qui sopra: senza, passando da Parametric a Ray Marching
        // l'inquadratura globale dell'una restava applicata all'altra.
        float globalTexZoom = 1.0f;
        float globalTexRotation = 0.0f;
        QVector2D globalTexPan = QVector2D(0.0f, 0.0f);
    };

    // Array con i 2 slot di memoria (0 = Parametrico, 1 = Implicito)
    ViewState m_viewStates[2];

    // ==========================================================
    // PRIVATE HELPER METHODS
    // ==========================================================
    // --- Geometry & Mesh Builders ---
    void buildWireframeGeometry();

    // --- Shader Generation & Compilation ---
    QString createVertexShaderSource(SurfaceObject &o, const QString &xEq, const QString &yEq, const QString &zEq, const QString &wEq);
    // Sull'oggetto selezionato: per chi sta fuori da GLWidget (MainWindow,
    // test). Dentro GLWidget si passa sempre l'oggetto in modo esplicito.
    QString createVertexShaderSource(const QString &xEq, const QString &yEq, const QString &zEq, const QString &wEq) {
        return createVertexShaderSource(*m_obj, xEq, yEq, zEq, wEq);
    }
    // forBorder: la variante delle pipeline del bordo (borderPipelineOpaque).
    QString createFragmentShaderSource(SurfaceObject &o, const QString &customCode, bool forBorder = false);
    // Sull'oggetto selezionato: per chi sta fuori da GLWidget (MainWindow,
    // test). Dentro GLWidget si passa sempre l'oggetto in modo esplicito.
    QString createFragmentShaderSource(const QString &customCode, bool forBorder = false) {
        return createFragmentShaderSource(*m_obj, customCode, forBorder);
    }
    // Genera UNA funzione texture procedurale col nome dato. Chiamata piu' volte
    // nello stesso shader per le texture per-mesh (getCustomColor_<k>).
    QString buildTextureFunction(const QString &customLogic, const QString &funcName);
    QString generateGlslHelperVars(const QString& sourceCode);
    // Compila per il solo backend in uso; gli shader validi gia' compilati
    // si riprendono da m_bakedShaders.
    QShader bakeShader(const QByteArray &source, QShader::Stage stage);
    // Shader compilati da bakeShader, per sorgente e stadio. Accendere e
    // spegnere il bordo, cambiare texture o tornare a una superficie gia' vista
    // ricompila sorgenti gia' visti: la traduzione (glslang + SPIRV-Cross) e'
    // la parte lenta del rebuild sulla CPU. Oltre kBakedShadersMax voci si
    // riparte da vuoto.
    QHash<QByteArray, QShader> m_bakedShaders;
    static constexpr int kBakedShadersMax = 48;
    bool applyTubeSource(const std::function<void()> &setCurve,
                         const std::vector<SurfaceEngine::TubeCopy> &copies);

    // --- Pipeline & Resource Initialization ---
    void buildPipeline(SurfaceObject &o);
    void initBackgroundShader();

    // --- Texture Utilities ---
    // cb: necessario per sottomettere l'upload della scacchiera di fallback.
    void createDummyTexture(QRhiCommandBuffer *cb);

    // --- Math & Projections ---
    QVector3D projectPoint4Dto3D(const QVector4D& point4D);


    // ==========================================================
    // UTILITIES
    // ==========================================================
    bool m_useFbo = false;
    int m_fboWidth = 0;
    int m_fboHeight = 0;
    QString m_lastCompilationError;
};

#endif // GLWIDGET_H
