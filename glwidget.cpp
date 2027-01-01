#include "glwidget.h"
#include "cameradrive.h"
#include <QKeyEvent>
#include <QFocusEvent>
#include "geometrybuilder.h"
#include "inputhandler.h"
#include "gamepad.h"
#include "surfaceengine.h"
#include "glsltranslator.h"
#include "expressionparser.h"
#include "tubecurvesampler.h"

#include <QCryptographicHash>
#include <QTimer>
#include <cmath>
#include <vector>
#include <limits>
#include <QtMath>
#include <QMouseEvent>
#include <algorithm>
#include <QFile>
#include <QDir>
#include <QTextStream>
#include <QRegularExpression>
#include <QSet>
#include <QFileInfo>
#include <QImageReader>
#include <QCoreApplication>
#include <QApplication>
#include <QPainter>
#include <QLinearGradient>
#include <QColorSpace>
#include <QDebug>
#include <cstddef>
#include <cstring>

// Diagnostica del "triangolo-artefatto" geodetico: 1 = ispeziona la mesh FINALE
// (vertices+indices effettivamente inviati alla GPU) in setCustomMesh e logga i
// triangoli con un lato spropositato rispetto alla mediana + il numero di
// sentinelle (0,0,0,0) intercettate. Puramente osservativo, NON altera la mesh.
// Servì a localizzare il triangolo (vertice grid[0][0]=(0,0,0) triangolato su
// Mali, intermittente). Lasciato a 0; rimettere a 1 se ricompare un artefatto.
#define GEO_DIAG_TRIANGLE 0
#include <rhi/qrhi.h>
#ifdef Q_OS_WIN
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#endif

#define STEP_MIN 1
#define STEP_MAX 50
// Densità wireframe di default (deve coincidere con l'init di wfStepU/wfStepV in glwidget.h).
#define STEP_DEF 4

// MULTI-MESH: blocchi UBO pre-allocati all'avvio. Le superfici a mesh singola ne
// usano 1; il buffer cresce da solo se uno script dichiara piu' parti.
static const int kInitialUboBlocks = 8;

// Ultima risorsa di shader NON caricabile dal .qrc. Vuota = tutto bene.
// Serve a distinguere due guasti che a valle si presentano identici (shader non
// valido, pipeline non costruite, schermo vuoto) ma hanno cause opposte:
//   - lo script dell'utente non compila     -> il baker riporta l'errore GLSL;
//   - la RISORSA non c'e' proprio nel binario -> il baker riceve sorgente VUOTO
//     e fallisce con errorMessage() VUOTO, senza dire perche'.
// Nel secondo caso l'avviso all'utente parlava di conflitti fra texture - una
// spiegazione plausibile ma FALSA, che manda a cercare nella direzione sbagliata
// (successo davvero: build Xcode col qrc_resources_CMAKE_.cpp della sola
// configurazione Debug a 0 byte, mentre da Qt Creator andava tutto).
QString g_lastMissingShaderResource;

QString loadShaderSource(const QString& path) {
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        qWarning() << "Errore caricamento shader:" << path;
        // Si ricorda QUALE risorsa manca: e' l'informazione che rende
        // riconoscibile un binario costruito male, e a valle non e' piu'
        // ricavabile (il sorgente vuoto e' indistinguibile da un altro vuoto).
        g_lastMissingShaderResource = path;
        return "";
    }
    QTextStream in(&file);
    return in.readAll();
}

#ifdef Q_OS_WIN
// SU WINDOWS SI DISEGNA CON OPENGL, NON CON DIRECT3D 11 (la scelta di Qt).
// Direct3D passa ogni shader al compilatore HLSL di Microsoft, che copia ogni
// funzione dove viene chiamata: sul ray marching (Cross Sections comprese) e sui
// flussi geodetici restava fermo da mezzo minuto a senza fine. OpenGL, come su
// Linux, da' lo shader al driver, che lo compila in pochi secondi.
// Vulkan no: diverse superfici geodetiche escono vuote.
// Senza un OpenGL 4.3 vero (compute shader; niente driver, desktop remoto) resta
// Direct3D, e ci si puo' tornare a mano con SE_GRAPHICS=d3d11.
static bool windowsOpenGLUsable()
{
    static const bool usable = [] {
        if (qgetenv("SE_GRAPHICS").toLower() == "d3d11") return false;
        QOffscreenSurface surface;
        surface.create();
        QOpenGLContext context;
        if (!surface.isValid() || !context.create() || !context.makeCurrent(&surface)) return false;
        const QByteArray renderer(reinterpret_cast<const char *>(
            context.functions()->glGetString(GL_RENDERER)));
        const bool ok = !context.isOpenGLES()
                        && context.format().version() >= qMakePair(4, 3)
                        && !renderer.contains("GDI Generic") && !renderer.contains("llvmpipe");
        context.doneCurrent();
        return ok;
    }();
    return usable;
}
#endif

GLWidget::GLWidget(QWidget *parent)
    : QRhiWidget(parent)
{
#ifdef Q_OS_WIN
    // Prima che la finestra compaia: dopo, l'API non si cambia piu'.
    if (windowsOpenGLUsable()) setApi(Api::OpenGL);
#endif
    // Il primo oggetto della scena, l'ambiente: la superficie di sempre.
    m_obj = createObject();

    // La copia di lavoro degli uniform: il taglio x/y/z di partenza (+-10) e'
    // ora dell'oggetto (SurfaceObject::xMin...), come costanti e dominio.
    m_uboData = UboData();

    // --- 1. SETUP LOGICA APPLICATIVA E INPUT ---
    m_inputHandler = std::make_unique<InputHandler>(this);

    // --- 2. INIZIALIZZAZIONE VARIABILI DI STATO ---
    m_flatPan = QVector2D(0.0f, 0.0f);
    m_flatZoom = 1.0f;
    m_flatRotation = 0.0f;

    m_surfaceTimer.start();

    m_cameraPos = QVector3D(0.0f, 0.0f, 4.0f);
    m_cameraYaw = 0.0f;
    m_cameraPitch = 0.0f;
    m_cameraRoll = 0.0f;

    m_pathTarget = QVector3D(0.0f, 0.0f, 0.0f);
    m_pathUp = QVector3D(0.0f, 0.0f, 1.0f);

    // --- 3. ATTRIBUTI DEL WIDGET ---
    setAttribute(Qt::WA_OpaquePaintEvent, true);
    setAttribute(Qt::WA_NoSystemBackground, false);
    setAttribute(Qt::WA_AcceptTouchEvents);
    setFocusPolicy(Qt::StrongFocus);

    // --- 4. TIMERS ---
    rotationTimer = new QTimer(this);
    rotationTimer->setInterval(kRotationTickMs);
    connect(rotationTimer, &QTimer::timeout, this, &GLWidget::updateRotation);
    rotationTimer->stop();

    m_animTimer = new QTimer(this);
    m_animTimer->setInterval(33); // ~30 FPS

    // In RHI, chiamare update() farà scattare automaticamente l'evento render()
    connect(m_animTimer, &QTimer::timeout, this, QOverload<>::of(&GLWidget::update));
}

GLWidget::~GLWidget()
{
}

// ==========================================================
// OGGETTI DELLA SCENA
// ==========================================================

// Un oggetto nuovo coi valori di partenza di sempre, in coda alla scena. Le
// risorse GPU le crea initialize (il primo) o il suo primo frame (gli altri).
SurfaceObject *GLWidget::createObject()
{
    auto obj = std::make_unique<SurfaceObject>();
    SurfaceObject *o = obj.get();
    o->engine = std::make_unique<SurfaceEngine>();
    o->red = o->green = o->blue = 0.5f;
    o->alpha = 1.0f;

    // Sonda dei lati coperti (borderAvailability): parte quando la geometria
    // resta ferma per un po', non al primo fotogramma del caricamento.
    o->borderProbeTimer = new QTimer(this);
    o->borderProbeTimer->setSingleShot(true);
    o->borderProbeTimer->setInterval(400);
    connect(o->borderProbeTimer, &QTimer::timeout, this, [this, o] {
        o->borderProbeArmed = true;
        update();
    });
    m_objects.push_back(std::move(obj));
    return o;
}

int GLWidget::selectedObject() const
{
    for (int i = 0; i < int(m_objects.size()); ++i)
        if (m_objects[i].get() == m_obj) return i;
    return 0;
}

int GLWidget::addObject()
{
    createObject();
    update();
    return int(m_objects.size()) - 1;
}

void GLWidget::selectObject(int index)
{
    if (index < 0 || index >= int(m_objects.size())) return;
    m_obj = m_objects[index].get();
    update();
}

// Mai l'ultimo oggetto: la scena ne ha sempre almeno uno, l'ambiente. Se era
// il selezionato, si torna all'ambiente.
void GLWidget::removeObject(int index)
{
    if (index < 0 || index >= int(m_objects.size()) || m_objects.size() <= 1) return;
    std::unique_ptr<SurfaceObject> gone = std::move(m_objects[index]);
    m_objects.erase(m_objects.begin() + index);
    if (m_obj == gone.get()) m_obj = m_objects.front().get();
    // Il riferimento del path della camera: se ne va con lui, o scorre con gli indici.
    if (m_cameraPathFrame == index) m_cameraPathFrame = 0;
    else if (m_cameraPathFrame > index) --m_cameraPathFrame;
    // E i riferimenti degli altri oggetti.
    for (const auto &obj : m_objects) {
        if (obj->frame == index) obj->frame = 0;
        else if (obj->frame > index) --obj->frame;
    }
    // Senza oggetti la scena non ha nulla da girare con l'ambiente: un oggetto
    // aggiunto dopo parte dalla scena dritta.
    if (m_objects.size() == 1) m_sceneRotation = SceneRotation();
    gone->borderProbeTimer->stop();
    // Le letture asincrone gia' chieste (sonda del bordo) arrivano nei frame
    // seguenti e scrivono nell'oggetto: lo si tiene vivo ancora qualche frame.
    m_retiredObjects.push_back({ std::move(gone), kRetiredObjectFrames });
    update();
}

// Al frame: libera gli oggetti tolti da abbastanza frame.
void GLWidget::releaseRetiredObjects()
{
    for (auto it = m_retiredObjects.begin(); it != m_retiredObjects.end();) {
        if (--it->frames > 0 || it->obj->borderProbeReading) { ++it; continue; }
        releaseObjectResources(*it->obj);
        delete it->obj->borderProbeTimer;
        it = m_retiredObjects.erase(it);
    }
}

void GLWidget::setObjectPosition(const QVector3D &p)
{
    m_obj->position = p;
    update();
}

void GLWidget::setObjectScale(float s)
{
    m_obj->scale = std::clamp(s, 0.01f, 100.0f);
    update();
}


// ==========================================================
// PROTECTED
// ==========================================================

// ==========================================================
// MULTI-MESH: gestione dell'UBO ad array
// ==========================================================

// Garantisce che l'UBO contenga almeno partCount blocchi. Ritorna true se il
// buffer e' stato (ri)creato: in quel caso i binding che lo referenziano puntano
// a memoria liberata e vanno riagganciati (stessa trappola gia' documentata per
// surfaceTexture nel render).
bool GLWidget::ensureUboCapacity(SurfaceObject &o, int partCount)
{
    if (!rhi()) return false;

    const int wanted = std::max(1, partCount);
    if (o.ubo && wanted <= o.uboBlockCapacity) return false;

    // Cresce con margine per non ricreare il buffer a ogni parte in piu'.
    const int newCap = std::max(wanted, o.uboBlockCapacity * 2);

    if (o.ubo) {
        o.ubo->destroy();
        delete o.ubo;
        o.ubo = nullptr;
    }

    o.ubo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer,
                             o.uboBlockStride * newCap);
    o.ubo->create();
    o.uboBlockCapacity = newCap;

    // Riaggancia i binding al NUOVO buffer senza distruggere l'oggetto SRB: le
    // pipeline ne tengono il puntatore, quindi un delete+new le lascerebbe con
    // un riferimento pendente. Il layout non cambia, cambia solo la risorsa.
    if (o.bindingsDyn) {
        o.bindingsDyn->setBindings({
            QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                0,
                QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
                o.ubo, sizeof(UboData)),
            QRhiShaderResourceBinding::sampledTexture(
                1, QRhiShaderResourceBinding::FragmentStage,
                o.bindingsDynTexture ? o.bindingsDynTexture : m_dummyTexture, m_sampler),
            tubeFramesBinding(o),
            borderEdgesBinding(o),
            sharedEdgesBinding(o),
            peelPrevBinding()
        });
        o.bindingsDyn->updateResources();
    }
    // ...e la passata compute dei tubi, che legge gli stessi blocchi.
    if (o.tubeFrameSrb) {
        o.tubeFrameSrb->setBindings({
            QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                0, QRhiShaderResourceBinding::ComputeStage, o.ubo, sizeof(UboData)),
            QRhiShaderResourceBinding::imageStore(1, QRhiShaderResourceBinding::ComputeStage, o.tubeFrameTex, 0),
            QRhiShaderResourceBinding::bufferLoadStore(2, QRhiShaderResourceBinding::ComputeStage, o.tubeFrameWork)
        });
        o.tubeFrameSrb->updateResources();
    }
    // ...e quella dei lati del bordo coperti.
    if (o.sharedEdgeSrb) {
        setSharedEdgeBindings(o);
        o.sharedEdgeSrb->updateResources();
    }

    // Anche i binding statici (sfondo flat, ray marching) puntavano al vecchio UBO.
    if (o.bindings) {
        o.bindings->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(
                0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, o.ubo),
            QRhiShaderResourceBinding::sampledTexture(
                1, QRhiShaderResourceBinding::FragmentStage,
                o.surfaceTexture ? o.surfaceTexture : m_dummyTexture, m_sampler),
            peelPrevBinding()
        });
        o.bindings->updateResources();
    }

    // ...e quelli delle immagini di fascia.
    rebindPartImages(o);

    return true;
}

// Binding della superficie con dynamic offset sul blocco UBO. La dimensione
// dichiarata e' sizeof(UboData) (la finestra visibile su un blocco), non lo
// stride fra blocchi.
void GLWidget::ensureDynamicBindings(SurfaceObject &o, QRhiTexture *tex)
{
    if (!rhi() || !o.ubo) return;
    if (!tex) tex = m_dummyTexture;
    if (!tex || !m_sampler) return;

    // Niente da fare se il binding esiste gia' con la stessa texture.
    if (o.bindingsDyn && o.bindingsDynTexture == tex) return;

    const bool isNew = (o.bindingsDyn == nullptr);
    if (isNew) {
        o.bindingsDyn = rhi()->newShaderResourceBindings();
    }

    o.bindingsDyn->setBindings({
        QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
            0,
            QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
            o.ubo, sizeof(UboData)),
        QRhiShaderResourceBinding::sampledTexture(
            1, QRhiShaderResourceBinding::FragmentStage, tex, m_sampler),
        tubeFramesBinding(o),
        borderEdgesBinding(o),
        sharedEdgesBinding(o),
        peelPrevBinding()
    });

    if (isNew) {
        o.bindingsDyn->create();
    } else {
        // IMPORTANTE: updateResources() e non create(). Le pipeline tengono il
        // PUNTATORE a questo oggetto: ricrearlo (delete + new) le lascerebbe con
        // un puntatore pendente e obbligherebbe a ricostruirle tutte. Qui il
        // layout non cambia (stessi tipi/binding), solo la risorsa allo slot 1.
        o.bindingsDyn->updateResources();
    }

    o.bindingsDynTexture = tex;
}

// ==========================================================
// SEZIONE TRASPORTATA DEI TUBI (vedi glwidget.h e tubeSceneFrame in surface.vert)
// ==========================================================

void GLWidget::createTubeFrameResources(SurfaceObject &o)
{
    if (o.tubeFrameTex || !rhi()) return;
    if (!rhi()->isFeatureSupported(QRhi::Compute)
        || !rhi()->isTextureFormatSupported(QRhiTexture::RGBA32F, QRhiTexture::UsedWithLoadStore))
        return;
    // Due texel per anello: sezione + u dell'anello, tangente.
    o.tubeFrameTex = rhi()->newTexture(QRhiTexture::RGBA32F, QSize(2 * kTubeFrameMaxRings, kTubeFrameMaxParts),
                                       1, QRhiTexture::UsedWithLoadStore);
    if (!o.tubeFrameTex->create()) {
        delete o.tubeFrameTex;
        o.tubeFrameTex = nullptr;
        return;
    }
    // Texel interi letti con texelFetch: niente filtro (RGBA32F non e'
    // filtrabile ovunque, e con Linear su GLES la texture risulterebbe
    // incompleta).
    o.tubeFrameSampler = rhi()->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                           QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
    o.tubeFrameSampler->create();
    const quint32 workBytes = quint32(kTubeFrameWorkVec4) * 16u;
    o.tubeFrameWork = rhi()->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer, workBytes);
    if (!o.tubeFrameWork->create()) {
        delete o.tubeFrameWork;
        o.tubeFrameWork = nullptr;
        o.tubeFrameTex->destroy();
        delete o.tubeFrameTex;
        o.tubeFrameTex = nullptr;
    }
    o.tubeFrameStateReset = true;
}

QRhiShaderResourceBinding GLWidget::tubeFramesBinding(const SurfaceObject &o) const
{
    return QRhiShaderResourceBinding::sampledTexture(
        2, QRhiShaderResourceBinding::VertexStage,
        o.tubeFrameTex ? o.tubeFrameTex : m_dummyTexture,
        o.tubeFrameSampler ? o.tubeFrameSampler : m_sampler);
}

// ==========================================================
// LATI DELLA MESH CUSTOM PER IL BORDO (vedi glwidget.h e borderRawPoint in surface.vert)
// ==========================================================

void GLWidget::createBorderEdgeResources(SurfaceObject &o)
{
    if (o.borderEdgeTex || !rhi()) return;
    if (!rhi()->isTextureFormatSupported(QRhiTexture::RGBA32F)) return;
    o.borderEdgeTex = rhi()->newTexture(QRhiTexture::RGBA32F, QSize(kBorderEdgeMaxSamples, kBorderEdgeRows));
    if (!o.borderEdgeTex->create()) {
        delete o.borderEdgeTex;
        o.borderEdgeTex = nullptr;
        return;
    }
    // Letta con texelFetch, come la texture dei tubi: niente filtro.
    o.borderEdgeSampler = rhi()->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                            QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
    o.borderEdgeSampler->create();
    o.borderEdgeDirty = !o.borderEdgeData.empty();
}

QRhiShaderResourceBinding GLWidget::borderEdgesBinding(const SurfaceObject &o) const
{
    return QRhiShaderResourceBinding::sampledTexture(
        3, QRhiShaderResourceBinding::VertexStage,
        o.borderEdgeTex ? o.borderEdgeTex : m_dummyTexture,
        o.borderEdgeSampler ? o.borderEdgeSampler : m_sampler);
}

// Distanza di p dal triangolo abc (4D): proiezione sul piano del triangolo,
// o il lato piu' vicino se cade fuori.
static float pointTriangleDistance(const QVector4D &p, const QVector4D &a, const QVector4D &b, const QVector4D &c)
{
    const QVector4D e0 = b - a, e1 = c - a, v = p - a;
    const float m00 = QVector4D::dotProduct(e0, e0), m01 = QVector4D::dotProduct(e0, e1);
    const float m11 = QVector4D::dotProduct(e1, e1);
    const float r0 = QVector4D::dotProduct(v, e0), r1 = QVector4D::dotProduct(v, e1);
    const float det = m00 * m11 - m01 * m01;
    if (std::abs(det) > 1e-30f) {
        const float s = (r0 * m11 - r1 * m01) / det;
        const float t = (r1 * m00 - r0 * m01) / det;
        if (s >= 0.0f && t >= 0.0f && s + t <= 1.0f) return (a + s * e0 + t * e1 - p).length();
    }
    auto seg = [&p](const QVector4D &x, const QVector4D &y) {
        const QVector4D d = y - x;
        const float L = QVector4D::dotProduct(d, d);
        const float u = (L < 1e-30f) ? 0.0f : std::clamp(QVector4D::dotProduct(p - x, d) / L, 0.0f, 1.0f);
        return (x + u * d - p).length();
    };
    return std::min({ seg(a, b), seg(b, c), seg(c, a) });
}

// Righe: 0 lato v = vMin (lungo u), 1 la riga accanto; 2 lato v = vMax, 3 la
// riga accanto; 4 lato u = uMin (lungo v), 5 la riga accanto; 6 lato u = uMax,
// 7 la riga accanto; 8 texel 0 = (numU, numV), texel 1 = i lati coperti, uno
// per canale (1 = non si disegna, borderEdgeShared in surface.vert).
// I LATI SONO QUELLI DELLA MESH DISEGNATA, non della griglia: setCustomMesh
// salta i quad con punti morti o congelati, e sul Kruskal (traiettorie ferme
// all'inizio e alla fine: si disegna la fascia j = 37..66) il bordo seguiva
// righe della griglia lontane dalla superficie. Per ogni traiettoria si
// prende il primo e l'ultimo punto disegnato (j0, j1); le traiettorie senza
// punti disegnati in testa e in coda si saltano (i0, i1). Un lato lungo u
// (righe 0-3) va da i0 a i1 sui punti j0 o j1; un lato lungo v (righe 4-7) e'
// la traiettoria i0 o i1, da j0 a j1. La sentinella del punto morto (0,0,0,0
// esatto) prende comunque il punto valido piu' vicino della riga.
// LATI COPERTI, come nella passata compute delle superfici
// (buildSharedEdgePipeline) ma sulla mesh vera, che qui c'e': un lato non e'
// un bordo se in ciascuno dei suoi tre punti di prova passa un altro foglio
// della mesh, lontano dal punto lungo la superficie, che vi prosegue in
// un'altra direzione (nel piano normale al lato). Sul Plucker Conoid le
// ultime traiettorie ripercorrono le prime: i lati u = uMin e u = uMax stanno
// DENTRO la superficie e si vedevano come linee che la attraversano. Le
// cuciture valgono lo stesso. Resta un bordo il lato percorso due volte
// dallo stesso foglio: le direzioni coincidono.
// "Lontano lungo la superficie": i punti della griglia raggiungibili dal
// punto di prova restando entro R non contano. Un intorno in indici non
// basta: al bordo del Plucker in H3 le geodetiche rallentano (passi di 2e-5)
// e il punto stesso, qualche passo piu' in la', sembrava un altro foglio.
void GLWidget::setBorderEdges(const QVector<QVector<QVector4D>> &grid, const std::vector<char> &drawnQuad)
{
    const int numU = grid.size() - 1;
    const int numV = grid.isEmpty() ? -1 : grid[0].size() - 1;
    if (numU < 1 || numV < 1 || numU >= kBorderEdgeMaxSamples || numV >= kBorderEdgeMaxSamples
        || drawnQuad.size() != size_t(numU) * size_t(numV)) {
        m_obj->borderEdgeData.clear();
        m_obj->borderEdgeWidth = 0;
        emit borderAvailabilityChanged();
        return;
    }
    auto at = [numV](int i, int j) { return size_t(i) * size_t(numV + 1) + size_t(j); };
    auto quadDrawn = [&](int i, int j) {
        return i >= 0 && i < numU && j >= 0 && j < numV && drawnQuad[size_t(i) * numV + j] != 0;
    };
    std::vector<char> drawn(size_t(numU + 1) * (numV + 1), 0);
    for (int i = 0; i < numU; ++i)
        for (int j = 0; j < numV; ++j)
            if (quadDrawn(i, j))
                drawn[at(i, j)] = drawn[at(i + 1, j)] = drawn[at(i, j + 1)] = drawn[at(i + 1, j + 1)] = 1;

    std::vector<int> j0(numU + 1, -1), j1(numU + 1, -1);
    for (int i = 0; i <= numU; ++i)
        for (int j = 0; j <= numV; ++j)
            if (drawn[at(i, j)]) {
                if (j0[i] < 0) j0[i] = j;
                j1[i] = j;
            }
    int i0 = 0, i1 = numU;
    while (i0 <= numU && j0[i0] < 0) ++i0;
    while (i1 >= 0 && j0[i1] < 0) --i1;
    if (i0 > i1) {
        m_obj->borderEdgeData.clear();
        m_obj->borderEdgeWidth = 0;
        emit borderAvailabilityChanged();
        return;
    }
    // Traiettorie senza punti disegnati fra i0 e i1: quelle della vicina.
    for (int i = i0; i <= i1; ++i) {
        if (j0[i] >= 0) continue;
        int k = i - 1;
        while (k > i0 && j0[k] < 0) --k;
        j0[i] = j0[k];
        j1[i] = j1[k];
    }

    // Punto del lato `side` al texel k, `depth` passi verso l'interno.
    auto lerp = [](const QVector4D &a, const QVector4D &b, float t) { return a + (b - a) * t; };
    auto alongTrajectory = [&](int i, float jf) {
        const int j = std::clamp(int(std::floor(jf)), 0, numV);
        const int jn = std::min(j + 1, numV);
        return lerp(grid[i][j], grid[i][jn], jf - float(j));
    };
    auto sidePoint = [&](int side, int k, int depth) -> QVector4D {
        if (side < 2) {
            const float x = float(i0) + float(i1 - i0) * float(k) / float(numU);
            const int i = std::clamp(int(std::floor(x)), i0, i1);
            const int in = std::min(i + 1, i1);
            auto pt = [&](int t) {
                const int j = (side == 0) ? std::min(j0[t] + depth, j1[t]) : std::max(j1[t] - depth, j0[t]);
                return grid[t][j];
            };
            return lerp(pt(i), pt(in), x - float(i));
        }
        const int t = (side == 2) ? std::min(i0 + depth, i1) : std::max(i1 - depth, i0);
        return alongTrajectory(t, float(j0[t]) + float(j1[t] - j0[t]) * float(k) / float(numV));
    };
    // Nodo della griglia piu' vicino al texel k del lato.
    auto sideNode = [&](int side, int k) -> std::pair<int, int> {
        if (side < 2) {
            const int i = std::clamp(int(std::lround(float(i0) + float(i1 - i0) * float(k) / float(numU))), i0, i1);
            return { i, (side == 0) ? j0[i] : j1[i] };
        }
        const int t = (side == 2) ? i0 : i1;
        return { t, std::clamp(int(std::lround(float(j0[t]) + float(j1[t] - j0[t]) * float(k) / float(numV))), 0, numV) };
    };

    const int width = std::max(numU, numV) + 1;
    m_obj->borderEdgeWidth = width;
    m_obj->borderEdgeData.assign(size_t(width) * kBorderEdgeRows * 4, 0.0f);
    auto fillRow = [&](int row, int count, auto pointAt) {
        std::vector<QVector4D> pts(count);
        for (int k = 0; k < count; ++k) pts[k] = pointAt(k);
        const QVector4D dead(0.0f, 0.0f, 0.0f, 0.0f);
        for (int k = 0; k < count; ++k) {
            if (pts[k] != dead) continue;
            for (int d = 1; d < count; ++d) {
                if (k - d >= 0 && pts[k - d] != dead) { pts[k] = pts[k - d]; break; }
                if (k + d < count && pts[k + d] != dead) { pts[k] = pts[k + d]; break; }
            }
        }
        float *out = m_obj->borderEdgeData.data() + size_t(row) * width * 4;
        for (int k = 0; k < count; ++k) {
            out[k * 4 + 0] = pts[k].x();
            out[k * 4 + 1] = pts[k].y();
            out[k * 4 + 2] = pts[k].z();
            out[k * 4 + 3] = pts[k].w();
        }
    };
    for (int side = 0; side < 4; ++side) {
        const int count = (side < 2 ? numU : numV) + 1;
        fillRow(2 * side, count, [&](int k) { return sidePoint(side, k, 0); });
        fillRow(2 * side + 1, count, [&](int k) { return sidePoint(side, k, 1); });
    }
    float *info = m_obj->borderEdgeData.data() + size_t(8) * width * 4;
    info[0] = float(numU);
    info[1] = float(numV);

    // --- Lati coperti ---
    float scale = 1.0f;
    for (int i = 0; i <= numU; ++i)
        for (int j = 0; j <= numV; ++j)
            if (drawn[at(i, j)]) {
                const QVector4D &q = grid[i][j];
                scale = std::max({ scale, std::abs(q.x()), std::abs(q.y()), std::abs(q.z()) });
            }
    const float tol = 1e-3f * scale;
    const float reach = 20.0f * tol;
    const size_t nodes = size_t(numU + 1) * (numV + 1);
    // Candidati a passo `stride` (circa 20000), poi i quad attorno ai migliori.
    const int stride = std::max(1, int(std::sqrt(double(nodes) / 20000.0)));
    std::vector<int> ownStamp(nodes, -1);
    int stamp = 0;
    static const float kTestAt[3] = { 0.1834f, 0.3912f, 0.8259f };
    for (int side = 0; side < 4; ++side) {
        const int n = side < 2 ? numU : numV;
        float len = 0.0f;
        for (int k = 0; k < n; ++k) len += (sidePoint(side, k + 1, 0) - sidePoint(side, k, 0)).length();
        bool covered = len < tol;   // polo
        for (int t = 0; t < 3 && !covered; ++t) {
            ++stamp;   // ogni punto di prova ha il suo intorno
            const int k = std::clamp(int(std::lround(kTestAt[t] * n)), 0, n);
            const QVector4D P = sidePoint(side, k, 0);
            QVector4D T = sidePoint(side, std::min(k + 1, n), 0) - sidePoint(side, std::max(k - 1, 0), 0);
            if (T.lengthSquared() > 1e-30f) T.normalize();
            // Verso l'interno: il primo punto oltre R sulla stessa riga di nodi.
            QVector4D inward;
            for (int depth = 1; depth <= 64; ++depth) {
                inward = sidePoint(side, k, depth) - P;
                if (inward.length() > reach) break;
            }
            inward -= QVector4D::dotProduct(inward, T) * T;
            if (inward.lengthSquared() > 1e-30f) inward.normalize();
            // Intorno del punto lungo la superficie (al piu' 50000 nodi).
            const auto [ni, nj] = sideNode(side, k);
            std::vector<std::pair<int, int>> queue{ { ni, nj } };
            ownStamp[at(ni, nj)] = stamp;
            for (size_t q = 0; q < queue.size() && queue.size() < 50000; ++q) {
                const auto [a, b] = queue[q];
                const int na[4] = { a + 1, a - 1, a, a };
                const int nb[4] = { b, b, b + 1, b - 1 };
                for (int d = 0; d < 4; ++d) {
                    if (na[d] < 0 || na[d] > numU || nb[d] < 0 || nb[d] > numV) continue;
                    if (ownStamp[at(na[d], nb[d])] == stamp) continue;
                    if ((grid[na[d]][nb[d]] - P).length() >= reach) continue;
                    ownStamp[at(na[d], nb[d])] = stamp;
                    queue.push_back({ na[d], nb[d] });
                }
            }
            auto own = [&](int i, int j) { return ownStamp[at(i, j)] == stamp; };
            // I nodi piu' vicini fuori dall'intorno. L'ultima riga e l'ultima
            // colonna ci sono sempre, anche fuori passo: nel Twisted Torus
            // Ribbon la traiettoria gemella della prima (cucitura) e' la 423,
            // e a passo 2 non si guardava mai -- il lato u = uMin restava col
            // bordo, u = uMax (gemella la 0) no.
            std::vector<std::pair<float, int>> best;
            auto next = [stride](int x, int last) { return (x < last && x + stride > last) ? last : x + stride; };
            for (int i = 0; i <= numU; i = next(i, numU))
                for (int j = 0; j <= numV; j = next(j, numV)) {
                    if (!drawn[at(i, j)] || own(i, j)) continue;
                    best.push_back({ (grid[i][j] - P).lengthSquared(), int(at(i, j)) });
                }
            const size_t keep = std::min<size_t>(8, best.size());
            std::partial_sort(best.begin(), best.begin() + keep, best.end());
            float bestDist = 1e30f;
            int bi = -1, bj = -1;
            for (size_t c = 0; c < keep; ++c) {
                const int ci = best[c].second / (numV + 1), cj = best[c].second % (numV + 1);
                for (int qi = ci - stride; qi < ci + stride; ++qi)
                    for (int qj = cj - stride; qj < cj + stride; ++qj) {
                        if (!quadDrawn(qi, qj)) continue;
                        if (own(qi, qj) || own(qi + 1, qj) || own(qi, qj + 1) || own(qi + 1, qj + 1)) continue;
                        const QVector4D &p0 = grid[qi][qj], &p1 = grid[qi + 1][qj];
                        const QVector4D &p2 = grid[qi][qj + 1], &p3 = grid[qi + 1][qj + 1];
                        const float d = std::min(pointTriangleDistance(P, p0, p1, p2),
                                                 pointTriangleDistance(P, p2, p1, p3));
                        if (d < bestDist) { bestDist = d; bi = qi; bj = qj; }
                    }
            }
            if (bestDist >= tol) break;   // un punto scoperto: e' un bordo
            // Il foglio che copre parte in un'altra direzione?
            float minCos = 2.0f;
            for (int i = std::max(0, bi - 3); i <= std::min(numU, bi + 4); ++i)
                for (int j = std::max(0, bj - 3); j <= std::min(numV, bj + 4); ++j) {
                    if (!drawn[at(i, j)] || own(i, j)) continue;
                    QVector4D w = grid[i][j] - P;
                    w -= QVector4D::dotProduct(w, T) * T;
                    const float L = w.length();
                    if (L > tol) minCos = std::min(minCos, QVector4D::dotProduct(w, inward) / L);
                }
            if (minCos >= 0.5f) break;   // stesso foglio (o percorso due volte), come nel compute
            if (t == 2) covered = true;
        }
        info[4 + side] = covered ? 1.0f : 0.0f;
    }
    m_obj->borderEdgeDirty = true;
    emit borderAvailabilityChanged();   // borderAvailability legge questi flag
}

QString GLWidget::vertexAsComputeLibrary(const QString &vertexSource, const QString &define,
                                         const QString &mainName, const QString &position)
{
    QString src = vertexSource;
    static const QRegularExpression ioRe(QStringLiteral(R"(layout\s*\(\s*location\s*=\s*\d+\s*\)\s*(in|out)\s+)"));
    src.remove(ioRe);
    static const QRegularExpression mainRe(QStringLiteral(R"(\bvoid\s+main\s*\(\s*\))"));
    src.replace(mainRe, QStringLiteral("void ") + mainName + QStringLiteral("()"));
    src.replace(QLatin1String("gl_Position"), position);
    // IL NUMERO D'ISTANZA in un compute non c'e'. Nel vertex lo legge la
    // doppia immagine di S3 (surface.vert, sphericalImage): nelle passate di
    // calcolo vale 0, l'immagine diretta. Prima in S3 queste passate non
    // compilavano (dal 2026-12-01: i lati coperti del bordo restavano al
    // test di riserva, i riferimenti dei tubi senza la loro passata).
    src.replace(QLatin1String("gl_InstanceIndex"), QLatin1String("0"));
    const int versionAt = src.indexOf(QLatin1String("#version"));
    const int eol = (versionAt < 0) ? -1 : src.indexOf(QLatin1Char('\n'), versionAt);
    if (eol < 0) return QString();
    src.insert(eol + 1, QStringLiteral("#define ") + define + QStringLiteral("\nvec4 ") + position
                            + QStringLiteral(";\n"));
    return src;
}

// ==========================================================
// LATI DEL BORDO COPERTI (vedi glwidget.h e borderEdgeShared in surface.vert)
// ==========================================================

void GLWidget::createSharedEdgeResources(SurfaceObject &o)
{
    if (o.sharedEdgeTex || !rhi()) return;
    if (!rhi()->isFeatureSupported(QRhi::Compute)
        || !rhi()->isTextureFormatSupported(QRhiTexture::RGBA8, QRhiTexture::UsedWithLoadStore))
        return;
    // Un texel per campione del lato: colonna = campione, riga = parte * 4 + lato;
    // l'ultima colonna (kSharedEdgeSamples + 1) dice se il lato e' coperto per
    // intero (quinta passata). Sorgente di copia: gli scenari e la sonda ne
    // rileggono i flag.
    o.sharedEdgeTex = rhi()->newTexture(QRhiTexture::RGBA8, QSize(kSharedEdgeSamples + 2, 4 * kSharedEdgeMaxParts),
                                        1, QRhiTexture::UsedWithLoadStore | QRhiTexture::UsedAsTransferSource);
    if (!o.sharedEdgeTex->create()) {
        delete o.sharedEdgeTex;
        o.sharedEdgeTex = nullptr;
        return;
    }
    o.sharedEdgeSampler = rhi()->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                            QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
    o.sharedEdgeSampler->create();
    // In testa (numero di parti, 0, 0, 0), poi due vec4 per parte.
    o.sharedEdgeParts = rhi()->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer,
                                         quint32(1 + 2 * kSharedEdgeMaxParts) * 16u);
    // Per parte: i campioni dei lati (punto e punto appena dentro), poi la
    // griglia dell'interno.
    o.sharedEdgeSamples = rhi()->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer,
                                           quint32(kSharedEdgeMaxParts * kSharedEdgePartVec4) * 16u
                                               + TubeCurveSampler::kReadbackTail);
    // Per parte e blocco di celle: centro e raggio della sfera che lo contiene.
    // Grezzi della terza passata, poi (seconda meta') ripuliti dalla quarta.
    o.sharedEdgeRaw = rhi()->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer,
                                       quint32(2 * kSharedEdgeMaxParts * 4 * (kSharedEdgeSamples + 1)) * 4u);
    o.sharedEdgeTiles = rhi()->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer,
                                         quint32(kSharedEdgeMaxParts * kSharedEdgeTiles * 2) * 16u);
    if (!o.sharedEdgeParts->create() || !o.sharedEdgeSamples->create() || !o.sharedEdgeTiles->create()
        || !o.sharedEdgeRaw->create()) {
        delete o.sharedEdgeParts;
        o.sharedEdgeParts = nullptr;
        delete o.sharedEdgeSamples;
        o.sharedEdgeSamples = nullptr;
        delete o.sharedEdgeTiles;
        o.sharedEdgeTiles = nullptr;
        delete o.sharedEdgeRaw;
        o.sharedEdgeRaw = nullptr;
        o.sharedEdgeTex->destroy();
        delete o.sharedEdgeTex;
        o.sharedEdgeTex = nullptr;
    }
    o.sharedEdgeTable.clear();
    o.sharedEdgeKey.clear();
}

QRhiShaderResourceBinding GLWidget::sharedEdgesBinding(const SurfaceObject &o) const
{
    // Anche il fragment: scarta i tratti coperti di un lato.
    return QRhiShaderResourceBinding::sampledTexture(
        4, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
        o.sharedEdgeTex ? o.sharedEdgeTex : m_dummyTexture,
        o.sharedEdgeSampler ? o.sharedEdgeSampler : m_sampler);
}

void GLWidget::setSharedEdgeBindings(SurfaceObject &o)
{
    o.sharedEdgeSrb->setBindings({
        QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
            0, QRhiShaderResourceBinding::ComputeStage, o.ubo, sizeof(UboData)),
        QRhiShaderResourceBinding::imageStore(1, QRhiShaderResourceBinding::ComputeStage, o.sharedEdgeTex, 0),
        QRhiShaderResourceBinding::bufferLoad(2, QRhiShaderResourceBinding::ComputeStage, o.sharedEdgeParts),
        QRhiShaderResourceBinding::bufferLoadStore(3, QRhiShaderResourceBinding::ComputeStage, o.sharedEdgeSamples),
        QRhiShaderResourceBinding::bufferLoadStore(4, QRhiShaderResourceBinding::ComputeStage, o.sharedEdgeTiles),
        QRhiShaderResourceBinding::bufferLoadStore(5, QRhiShaderResourceBinding::ComputeStage, o.sharedEdgeRaw)
    });
}

void GLWidget::releaseSharedEdgePipeline(SurfaceObject &o)
{
    if (o.sharedEdgePipeline) { o.sharedEdgePipeline->destroy(); delete o.sharedEdgePipeline; o.sharedEdgePipeline = nullptr; }
    if (o.sharedEdgeSrb) { o.sharedEdgeSrb->destroy(); delete o.sharedEdgeSrb; o.sharedEdgeSrb = nullptr; }
    o.sharedEdgeKey.clear();
}

GLWidget::BorderAvailability GLWidget::borderAvailability() const
{
    if (!m_obj->engine || m_obj->engineMode != ModeParametric || m_obj->engine->isTubeModeActive()) return BorderAvailability::Unknown;
    if (m_obj->isCustomMesh) {
        // Flusso geodetico: i lati coperti li decide la CPU (setBorderEdges).
        if (m_obj->borderEdgeWidth <= 0) return BorderAvailability::Unknown;
        const float *info = m_obj->borderEdgeData.data() + size_t(8) * m_obj->borderEdgeWidth * 4;
        for (int side = 0; side < 4; ++side)
            if (info[4 + side] < 0.5f) return BorderAvailability::Visible;
        return BorderAvailability::None;
    }
    return m_obj->borderAvailability;
}

void GLWidget::setBorderAvailability(SurfaceObject &o, BorderAvailability a)
{
    if (a == o.borderAvailability) return;
    o.borderAvailability = a;
    if (o.volume.enabled) update();   // chiusa o aperta: il gas dentro compare o sparisce
    // Il dock riallinea il radio Border dell'oggetto SELEZIONATO.
    if (&o == m_obj) emit borderAvailabilityChanged();
}

// I flag della sonda: un lato si vede se il vertex non lo nasconde per intero
// (la colonna del lato, come borderEdgeShared). Se nessun lato di nessuna
// parte si vede, il bordo non compare. Scartata se nel frattempo e' cambiata la
// superficie: arrivera' la sonda della nuova.
void GLWidget::finishBorderProbe(SurfaceObject &o)
{
    // Una chiamata per lettura: si decide quando sono arrivate tutte (piu'
    // istanti su una superficie animata).
    if (++o.borderProbeArrived < o.borderProbeInstantsRead) return;
    o.borderProbeReading = false;
    if (o.borderProbeReadSerial != o.borderProbeSerial) return;
    // Un istante: 1 se almeno un lato di una parte si vede, 0 se no, -1 se la
    // lettura non e' valida.
    auto visibleAt = [&](int i) -> int {
        const QByteArray &data = o.borderProbeResults[i].data;
        const int bpl = data.size() / (4 * kSharedEdgeMaxParts);
        if (bpl < (kSharedEdgeSamples + 2) * 4 || o.borderProbeMeshes.empty()) return -1;
        for (int mesh : o.borderProbeMeshes) {
            if (mesh < 0 || mesh >= kSharedEdgeMaxParts) continue;
            for (int side = 0; side < 4; ++side) {
                // L'ultima colonna: il lato e' coperto per intero (quinta passata).
                const int row = mesh * 4 + side;
                if (quint8(data.at(row * bpl + (kSharedEdgeSamples + 1) * 4)) <= 127) return 1;
            }
        }
        return 0;
    };
    const int count = o.borderProbeInstantsRead;
    bool visible = false, read = false;
    for (int i = 0; i < count; ++i) {
        const int v = visibleAt(i);
        if (v < 0) continue;
        read = true;
        if (v > 0) visible = true;
    }
    if (!read) {
        o.borderProbeWatch = false;
        setBorderAvailability(o, BorderAvailability::Unknown);
        return;
    }
    // SUPERFICIE ANIMATA (scelta dell'utente, 10-17): sempre chiusa -> Border
    // spento; si apre in qualche istante -> spento finche' e' chiusa, poi dalla
    // prima apertura sempre acceso, senza lampeggi. Si sa dagli istanti della
    // sonda (l'ultimo e' ora); finche' non si apre, la si sorveglia
    // (borderProbeWatch: solo l'istante corrente, ogni kBorderProbeWatchMs).
    if (count > 1) {
        const bool now = visibleAt(count - 1) > 0;
        o.borderProbeWatch = visible && !now;
        if (o.borderProbeWatch) o.borderProbeWatchClock.restart();
        setBorderAvailability(o, now ? BorderAvailability::Visible : BorderAvailability::None);
        return;
    }
    if (o.borderProbeWatch) {
        if (visible) {
            o.borderProbeWatch = false;
            setBorderAvailability(o, BorderAvailability::Visible);
        }
        return;
    }
    setBorderAvailability(o, visible ? BorderAvailability::Visible : BorderAvailability::None);
}

bool GLWidget::sharedEdgesActive(SurfaceObject &o)
{
    if (o.sharedEdgesOff || !o.sharedEdgeTex || !o.sharedEdgeParts || !o.sharedEdgeSamples || !o.sharedEdgeTiles
        || !o.sharedEdgeRaw || !o.engine
        || o.engineMode != ModeParametric || o.isCustomMesh || o.engine->isTubeModeActive())
        return false;
    const int parts = (int)o.engine->getMeshParts().size();
    if (parts < 1 || parts > kSharedEdgeMaxParts) return false;
    if (o.sharedEdgeSourceDirty) buildSharedEdgePipeline(o);
    return o.sharedEdgePipeline && o.sharedEdgeSrb;
}

// Il compute e' il vertex della superficie ridotto a libreria, come quello dei
// tubi: la superficie, i suoi vincoli e lo script sono gli stessi del disegno.
// L'indice `mesh` dello script non viene dal blocco UBO (il compute ne vede
// uno solo) ma dalla tabella delle parti: cosi' una sola invocazione valuta
// qualunque mesh. Punti NON ruotati: le rotazioni 4D conservano le distanze
// e gli angoli, il risultato non dipende dalla posa (e si riusa finche' la
// geometria non cambia, sharedEdgeKey).
//
// UN LATO NON E' UN BORDO se in ciascuno dei suoi tre punti di prova passa
// un ALTRO lato -- della stessa parte o di un'altra, anche il lato stesso
// piu' in la' -- il cui foglio parte in una direzione DIVERSA dal proprio,
// confrontando le due direzioni verso l'interno nel piano normale al lato.
// Cosi' si riconoscono con un test solo:
//  - le cuciture diritte e ritorte (toro, Moebius) e i lati in comune fra
//    mesh (Calabi-Yau): l'altro foglio prosegue dall'altra parte;
//  - i lati che si ripiegano su se' stessi (Oloid: v = 1 vale per w e per
//    -w) e quelli che avvolgono piu' volte la stessa curva (Wound Sphere:
//    v = pi/2 gira cinque volte su un cerchio, dove si incontrano cinque
//    lembi): i fogli partono con un angolo, anche stretto (gli archi
//    dell'Oloid sono uno spigolo vivo di 30 gradi);
//  - i poli: il lato e' lungo meno della tolleranza;
//  - le cuciture punto per punto, anche dove la superficie degenera in una
//    linea e non c'e' un altro foglio (Cuspid Koranyi Sphere).
// Resta un bordo il lato percorso due volte dallo STESSO foglio (una
// superficie rivestita due volte): le due direzioni coincidono. E resta un
// bordo l'orlo che ATTRAVERSA un altro foglio senza giacervi (Enneper in H3,
// Richmond): coperto e' solo il lato che giace nel foglio per un tratto.
// Il comportamento si verifica rileggendo i flag dalla GPU su tutta la
// libreria: --scenario-only border-audit (ScenarioTest::auditLoadedBorder).
// Due passate. Nella prima (blocco di una parte, u_isBorder = 0) ogni lato
// si campiona in kSharedEdgeSamples intervalli, col punto appena dentro;
// nella seconda (blocco del bordo, u_isBorder = 1) i punti di prova si
// confrontano con i campioni di tutti i lati, senza piu' valutare la
// superficie: una sola chiamata allo script in tutto il compute (Mali la
// ricopia per ogni punto di chiamata).
// I punti di prova NON stanno a frazioni tonde (1/2, 1/3...): sui domini
// simmetrici e' li' che cadono i punti singolari. Nel Calabi-Yau il mezzo del
// lato u = pi/2 e' v = 0, dove z1 = 0 e si toccano tutte le patch: cos(pi/2)
// in float vale -4e-8 e la potenza 2/n lo gonfiava a 1.3e-3, oltre la
// tolleranza. E non vicini al mezzo: il riflesso di un lato ripiegato
// cadrebbe nell'intorno escluso del punto stesso.
void GLWidget::buildSharedEdgePipeline(SurfaceObject &o)
{
    o.sharedEdgeSourceDirty = false;
    releaseSharedEdgePipeline(o);
    if (o.sharedEdgeSource.isEmpty() || !o.sharedEdgeTex || !o.sharedEdgeParts || !o.sharedEdgeSamples
        || !o.sharedEdgeTiles || !o.sharedEdgeRaw || !o.ubo)
        return;

    QString src = vertexAsComputeLibrary(o.sharedEdgeSource, QStringLiteral("SHARED_EDGE_COMPUTE"),
                                         QStringLiteral("surfaceVertexMain"), QStringLiteral("g_sharedEdgePosition"));
    if (src.isEmpty()) return;
    src.replace(QLatin1String("ubuf.u_meshIndex"), QLatin1String("g_sharedEdgeMesh"));
    const int versionAt = src.indexOf(QLatin1String("#version"));
    src.insert(src.indexOf(QLatin1Char('\n'), versionAt) + 1, QStringLiteral("float g_sharedEdgeMesh = 0.0;\n"));
    src += QStringLiteral(R"(
layout(local_size_x = 64) in;
layout(rgba8, binding = 1) writeonly uniform image2D u_sharedOut;
// In testa (numero di parti, 0, 0, 0); per parte (u_min, u_max, v_min, v_max)
// e (indice della mesh, 0, 0, 0).
layout(std430, binding = 2) readonly buffer SharedEdgeParts { vec4 p[]; } parts;
// Per parte: i campioni dei lati (punto, punto appena dentro), poi la griglia
// dell'interno.
layout(std430, binding = 3) buffer SharedEdgeSamples { vec4 s[]; } samples;
// Per parte e blocco di celle: centro (4D) e raggio della sfera che lo contiene.
layout(std430, binding = 4) buffer SharedEdgeTiles { vec4 t[]; } tiles;
// I flag grezzi della terza passata: per parte e lato, uno per campione; dopo
// RAW_HALF quelli ripuliti dalla quarta, per la quinta.
layout(std430, binding = 5) buffer SharedEdgeRaw { float r[]; } rawFlags;

const int EDGE_SAMPLES = %1;   // intervalli per lato
const int GRID = %2;           // celle per lato del dominio
const int TILE = %3;           // celle per lato di un blocco
const int RAW_HALF = %4 * 4 * (EDGE_SAMPLES + 1);   // parti massime * lati * campioni
// Un lato si nasconde per intero se coperto in ogni campione da SIDE_MARGIN a
// EDGE_SAMPLES - SIDE_MARGIN: ai capi, vicino ai poli, restano scarti innocui
// (la Toupie ha i capi scoperti fino a 12).
const int SIDE_MARGIN = 16;
const int TILES = GRID / TILE;
const int SIDE_VEC4 = 8 * (EDGE_SAMPLES + 1);
const int PART_VEC4 = SIDE_VEC4 + (GRID + 1) * (GRID + 1);
// Passo verso l'interno, in frazione del dominio.
const float EDGE_INWARD = 0.002;

int edgeSlot(int part, int side, int m) { return part * PART_VEC4 + (side * (EDGE_SAMPLES + 1) + m) * 2; }
int gridSlot(int part, int i, int j) { return part * PART_VEC4 + SIDE_VEC4 + i * (GRID + 1) + j; }

// Distanza di p dal triangolo abc (4D) e il punto piu' vicino in coordinate
// del triangolo: (distanza, s, t), punto = a + s (b - a) + t (c - a).
vec3 pointTriangle(vec4 p, vec4 a, vec4 b, vec4 c) {
    vec4 e0 = b - a, e1 = c - a, v = p - a;
    float m00 = dot(e0, e0), m01 = dot(e0, e1), m11 = dot(e1, e1);
    float r0 = dot(v, e0), r1 = dot(v, e1);
    float det = m00 * m11 - m01 * m01;
    if (abs(det) > 1.0e-30) {
        float s = (r0 * m11 - r1 * m01) / det;
        float t = (r1 * m00 - r0 * m01) / det;
        if (s >= 0.0 && t >= 0.0 && s + t <= 1.0) return vec3(length(a + s * e0 + t * e1 - p), s, t);
    }
    vec4 ab = b - a, bc = c - b, ca = a - c;
    float ta = clamp(dot(p - a, ab) / max(dot(ab, ab), 1.0e-30), 0.0, 1.0);
    float tb = clamp(dot(p - b, bc) / max(dot(bc, bc), 1.0e-30), 0.0, 1.0);
    float tc = clamp(dot(p - c, ca) / max(dot(ca, ca), 1.0e-30), 0.0, 1.0);
    vec3 best = vec3(length(a + ta * ab - p), ta, 0.0);
    float db = length(b + tb * bc - p);
    if (db < best.x) best = vec3(db, 1.0 - tb, tb);
    float dc = length(c + tc * ca - p);
    if (dc < best.x) best = vec3(dc, 0.0, 1.0 - tc);
    return best;
}

// Punto della griglia dell'interno della parte, interpolato, alla posizione g
// (in celle) e le sue derivate lungo i e lungo j.
vec4 gridAt(int part, vec2 g, out vec4 di, out vec4 dj, out float diag) {
    int gi = clamp(int(floor(g.x)), 0, GRID - 1), gj = clamp(int(floor(g.y)), 0, GRID - 1);
    vec2 t = clamp(g - vec2(float(gi), float(gj)), 0.0, 1.0);
    vec4 x00 = samples.s[gridSlot(part, gi, gj)];
    vec4 x10 = samples.s[gridSlot(part, gi + 1, gj)];
    vec4 x01 = samples.s[gridSlot(part, gi, gj + 1)];
    vec4 x11 = samples.s[gridSlot(part, gi + 1, gj + 1)];
    di = mix(x10 - x00, x11 - x01, t.y);
    dj = mix(x01 - x00, x11 - x10, t.x);
    diag = max(length(x11 - x00), length(x10 - x01));
    return mix(mix(x00, x10, t.x), mix(x01, x11, t.x), t.y);
}

// Il campione Q di un lato giace sul foglio della parte j? Si parte dal punto
// g della sua griglia (il punto piu' vicino a un campione accanto) e ci si
// avvicina a Q con Gauss-Newton, senza uscire dal dominio: il foglio segue Q
// anche dove le sue celle sono strette in una direzione (le fasce
// dell'Octahedron Bands, attraversate di sbieco da un orlo). Margine come nella
// ricerca delle celle; sulla parte di Q non conta il suo stesso intorno.
bool onSheet(int j, vec2 g, vec4 Q, float margin0, bool ownPart, vec2 ownQ) {
    float tolQ = 1.0e-3 * max(1.0, length(Q));
    for (int it = 0; it < 6; ++it) {
        vec4 di, dj;
        float diag;
        vec4 r = Q - gridAt(j, g, di, dj, diag);
        bool within = length(r) < tolQ + max(0.06 * diag, margin0);
        if (within && !(ownPart && abs(g.x - ownQ.x) < 1.5 && abs(g.y - ownQ.y) < 1.5)) return true;
        float a11 = dot(di, di), a12 = dot(di, dj), a22 = dot(dj, dj);
        float det = a11 * a22 - a12 * a12;
        if (it == 5 || det <= 1.0e-12 * max(a11 * a22, 1.0e-30)) break;
        vec2 d = vec2(a22 * dot(di, r) - a12 * dot(dj, r), a11 * dot(dj, r) - a12 * dot(di, r)) / det;
        g = clamp(g + clamp(d, vec2(-16.0), vec2(16.0)), vec2(0.0), vec2(float(GRID)));
    }
    return false;
}

// PULIZIA DEI TRATTI CORTI (quarta passata). Dove due falde si incontrano con
// un angolo vicino alla soglia, la decisione dipende da dove cade il campione
// nella cella della griglia: sulla S3 Moving Plane erano coperti i campioni sui
// nodi, uno ogni quattro, e il tubo usciva a fette -- anelli che comparivano e
// sparivano con l'animazione. Chiusura poi apertura, lungo il lato: si
// riempiono i buchi piu' corti di SMOOTH campioni fra due coperti, poi si
// tolgono i tratti coperti piu' corti di SMOOTH. Il bordo compare e sparisce a
// tratti interi.
const int SMOOTH = 6;
bool rawAt(int base, int m) { return m >= 0 && m <= EDGE_SAMPLES && rawFlags.r[base + m] > 0.5; }
bool closedAt(int base, int m) {
    if (rawAt(base, m)) return true;
    int dl = 0, dr = 0;
    for (int a = 1; a < SMOOTH && dl == 0; ++a) if (rawAt(base, m - a)) dl = a;
    for (int b = 1; b < SMOOTH && dr == 0; ++b) if (rawAt(base, m + b)) dr = b;
    return dl > 0 && dr > 0 && dl + dr <= SMOOTH;
}
bool smoothedAt(int base, int m) {
    if (!closedAt(base, m)) return false;
    int n = 1;
    for (int a = 1; a < SMOOTH && m - a >= 0 && closedAt(base, m - a); ++a) ++n;
    for (int b = 1; b < SMOOTH && m + b <= EDGE_SAMPLES && closedAt(base, m + b); ++b) ++n;
    return n >= SMOOTH;
}

// P sta sull'orlo (lato `side` della parte), cioe' sulla polilinea dei suoi
// campioni, entro tol?
bool onEdgeChain(int part, int side, vec4 P, float tol) {
    vec4 a = samples.s[edgeSlot(part, side, 0)];
    for (int k = 1; k <= EDGE_SAMPLES; ++k) {
        vec4 b = samples.s[edgeSlot(part, side, k)];
        vec4 d = b - a;
        float x = clamp(dot(P - a, d) / max(dot(d, d), 1.0e-30), 0.0, 1.0);
        if (length(a + x * d - P) < tol) return true;
        a = b;
    }
    return false;
}

// Il campione m di un lato nella griglia della sua parte, in celle.
vec2 ownCell(int side, int m) {
    float f = float(m) / float(EDGE_SAMPLES) * float(GRID);
    return (side == 0) ? vec2(f, 0.0) : (side == 1) ? vec2(f, float(GRID))
         : (side == 2) ? vec2(0.0, f) : vec2(float(GRID), f);
}

void main() {
    int count = int(parts.p[0].x + 0.5);
    int id = int(gl_GlobalInvocationID.x);
    int phase = ubuf.u_isBorder;

    if (phase == 10) {
        // PRIMA PASSATA: un campione per invocazione. Dei lati (0 v = v_min,
        // 1 v = v_max, 2 u = u_min, 3 u = u_max) col punto appena dentro,
        // o della griglia dell'interno. Una sola chiamata alla superficie.
        int perPart = 4 * (EDGE_SAMPLES + 1) + (GRID + 1) * (GRID + 1);
        int part = id / perPart;
        if (part >= count) return;
        int local = id % perPart;
        vec4 d = parts.p[1 + 2 * part];
        g_sharedEdgeMesh = parts.p[2 + 2 * part].x;
        int n = 1;
        vec2 uv[2];
        int slot[2];
        if (local < 4 * (EDGE_SAMPLES + 1)) {
            int side = local / (EDGE_SAMPLES + 1);
            int m = local % (EDGE_SAMPLES + 1);
            float f = float(m) / float(EDGE_SAMPLES);
            n = 2;
            for (int c = 0; c < 2; ++c) {
                float in_ = (c == 0) ? 0.0 : EDGE_INWARD;
                float u = (side < 2) ? mix(d.x, d.y, f) : ((side == 2) ? mix(d.x, d.y, in_) : mix(d.y, d.x, in_));
                float v = (side < 2) ? ((side == 0) ? mix(d.z, d.w, in_) : mix(d.w, d.z, in_)) : mix(d.z, d.w, f);
                uv[c] = vec2(u, v);
                slot[c] = edgeSlot(part, side, m) + c;
            }
        } else {
            int g = local - 4 * (EDGE_SAMPLES + 1);
            int i = g / (GRID + 1);
            int j = g % (GRID + 1);
            uv[0] = vec2(mix(d.x, d.y, float(i) / float(GRID)), mix(d.z, d.w, float(j) / float(GRID)));
            slot[0] = gridSlot(part, i, j);
        }
        for (int c = 0; c < n; ++c) samples.s[slot[c]] = getRawPositionAuto(uv[c].x, uv[c].y);
        return;
    }

    if (phase == 13) {
        // QUARTA PASSATA: un campione del lato per invocazione, dai flag grezzi
        // della terza ripuliti dei tratti corti (smoothedAt), nella texture.
        int part = id / (4 * (EDGE_SAMPLES + 1));
        if (part >= count) return;
        int side = (id / (EDGE_SAMPLES + 1)) % 4;
        int m = id % (EDGE_SAMPLES + 1);
        int base = (part * 4 + side) * (EDGE_SAMPLES + 1);
        int row = int(parts.p[2 + 2 * part].x + 0.5) * 4 + side;
        bool covered = smoothedAt(base, m);
        imageStore(u_sharedOut, ivec2(m, row), vec4(covered ? 1.0 : 0.0));
        rawFlags.r[RAW_HALF + base + m] = covered ? 1.0 : 0.0;
        return;
    }

    if (phase == 14) {
        // QUINTA PASSATA: un lato per invocazione. Coperto per intero (il vertex
        // lo nasconde tutto) se lo e' ogni campione ripulito fuori dai capi; se
        // no si disegna e il fragment ne scarta i tratti coperti. Con tre
        // campioni fissi (47, 100, 211) sulla S3 Moving Plane un lato scoperto
        // per il 15% spariva intero, e ricompariva di colpo quando uno dei tre
        // si scopriva.
        int part = id / 4;
        if (part >= count) return;
        int side = id % 4;
        int base = (part * 4 + side) * (EDGE_SAMPLES + 1);
        bool all = true;
        for (int m = SIDE_MARGIN; m <= EDGE_SAMPLES - SIDE_MARGIN && all; ++m)
            all = rawFlags.r[RAW_HALF + base + m] > 0.5;
        int row = int(parts.p[2 + 2 * part].x + 0.5) * 4 + side;
        imageStore(u_sharedOut, ivec2(EDGE_SAMPLES + 1, row), vec4(all ? 1.0 : 0.0));
        return;
    }

    if (phase == 11) {
        // SECONDA PASSATA: la sfera di ogni blocco di TILE x TILE celle.
        int part = id / (TILES * TILES);
        if (part >= count) return;
        int ti = (id / TILES) % TILES;
        int tj = id % TILES;
        vec4 lo = vec4(1.0e30), hi = vec4(-1.0e30);
        for (int i = ti * TILE; i <= ti * TILE + TILE; ++i)
            for (int j = tj * TILE; j <= tj * TILE + TILE; ++j) {
                vec4 x = samples.s[gridSlot(part, i, j)];
                lo = min(lo, x);
                hi = max(hi, x);
            }
        vec4 c = 0.5 * (lo + hi);
        float r = 0.0;
        for (int i = ti * TILE; i <= ti * TILE + TILE; ++i)
            for (int j = tj * TILE; j <= tj * TILE + TILE; ++j)
                r = max(r, length(samples.s[gridSlot(part, i, j)] - c));
        int slot = (part * TILES * TILES + ti * TILES + tj) * 2;
        tiles.t[slot] = c;
        tiles.t[slot + 1] = vec4(r, 0.0, 0.0, 0.0);
        return;
    }

    // TERZA PASSATA: un campione del lato per invocazione. Coperto se una
    // cella della superficie -- di un'altra parte o della stessa, lontana nel
    // dominio -- passa per il punto e il suo foglio parte in una direzione
    // diversa da quella del lato verso l'interno (nel piano normale al lato).
    int part = id / (4 * (EDGE_SAMPLES + 1));
    if (part >= count) return;
    int side = (id / (EDGE_SAMPLES + 1)) % 4;
    int m = id % (EDGE_SAMPLES + 1);
    vec4 P = samples.s[edgeSlot(part, side, m)];
    vec4 T = samples.s[edgeSlot(part, side, min(m + 1, EDGE_SAMPLES))]
           - samples.s[edgeSlot(part, side, max(m - 1, 0))];
    T = (dot(T, T) > 1.0e-30) ? normalize(T) : vec4(0.0);
    vec4 inward = samples.s[edgeSlot(part, side, m) + 1] - P;
    inward -= dot(inward, T) * T;
    inward = (dot(inward, inward) > 1.0e-30) ? normalize(inward) : vec4(0.0);
    // Tolleranza in proporzione alla distanza dall'origine: l'errore del
    // float cresce con lei.
    float tol = 1.0e-3 * max(1.0, length(P));
    // Il punto nella griglia della sua parte, per escluderne l'intorno.
    vec2 own = ownCell(side, m);
    // Campioni del lato a circa una diagonale di cella prima e dopo (vedi
    // GIACE NEL FOGLIO, sotto): passo medio del lato attorno al punto.
    int mPrev = max(m - 1, 0), mNext = min(m + 1, EDGE_SAMPLES);
    float edgeStep = max(length(samples.s[edgeSlot(part, side, mNext)] - samples.s[edgeSlot(part, side, mPrev)])
                         / float(mNext - mPrev), 1.0e-30);

    // STESSO FOGLIO DEL PUNTO. Una cella della sua parte che passa per il punto
    // non lo copre se ci si arriva restando sulla superficie vicino al punto:
    // lungo la retta del dominio dal punto al punto della cella piu' vicino
    // la superficie (dalla griglia, interpolata) non si allontana piu' di R.
    // Un intorno fisso di celle non bastava: sulla Hyperbolic Saddle, verso il
    // lato u = 8, tanh satura e la superficie e' schiacciata in diagonale nel
    // dominio (verso l'interno in u e insieme lungo v si resta quasi fermi), e
    // celle a qualche passo coprivano il lato. E non il CENTRO della cella:
    // dove cos(2v) = 0 la cella e' alta (z va come u cos 2v) e il suo centro
    // sta lontano, mentre il suo punto vicino al lato e' raggiungibile; col
    // centro l'orlo u = 8 restava tratteggiato. R e' anche tre volte il
    // margine con cui una cella si accetta (tol + 0.06 della diagonale, la
    // curvatura fra i nodi), misurato sulla cella del punto.
    int ci0 = clamp(int(floor(own.x + 0.5)), 0, GRID - 1);
    int cj0 = clamp(int(floor(own.y + 0.5)), 0, GRID - 1);
    float diagP = max(length(samples.s[gridSlot(part, ci0 + 1, cj0 + 1)] - samples.s[gridSlot(part, ci0, cj0)]),
                      length(samples.s[gridSlot(part, ci0 + 1, cj0)] - samples.s[gridSlot(part, ci0, cj0 + 1)]));
    // Piu' quanto la griglia stessa sbaglia il punto: dove il lato e' mal
    // campionato dai nodi (la punta della Kuen, z come log v: la corda fra due
    // nodi passa a 0.16 dal punto vero) la camminata usciva da R al primo passo
    // e la punta, avvolta dal giro accanto, risultava coperta.
    vec4 gdi, gdj;
    float gdiag;
    float R = max(20.0 * tol, 3.0 * (tol + 0.06 * diagP)) + length(gridAt(part, own, gdi, gdj, gdiag) - P);

    // Polo: il lato e' (quasi) un punto.
    float len = 0.0;
    for (int k = 0; k < EDGE_SAMPLES; ++k)
        len += length(samples.s[edgeSlot(part, side, k + 1)] - samples.s[edgeSlot(part, side, k)]);
    bool found = len < tol;
    // CUCITURA qui e nel campione accanto: il lato coincide col lato opposto
    // della parte, diritto (toro) o ritorto (Moebius). Le cuciture di solito
    // le copre gia' l'altro foglio, ma dove la superficie degenera in una linea
    // (Cuspid Koranyi Sphere: per meta' giro di v il raggio e' zero e i lati
    // u = 0 e u = 2 pi corrono sull'asse) non c'e' un altro foglio -- i punti
    // del giro in u coincidono, e' lo stesso -- e il tubo restava dentro la
    // superficie, sporgendo dalle cuspidi. Il campione accanto esclude i lati
    // che si toccano in un punto solo (sul Moebius la fine di v = -1 e'
    // l'inizio di v = +1).
    // Terzo caso (tw = 2): il lato ripiegato su se' stesso, il punto m
    // coincide con N - m (Oloid: lo stesso punto per w e -w). Al centro della
    // piega lo specchio e' il punto stesso e la ricerca delle celle lo prende
    // per lo stesso foglio: decide il campione accanto, che deve coincidere col
    // suo specchio (un altro campione) con l'altro foglio che parte in una
    // direzione diversa, come nella ricerca -- un orlo percorso due volte
    // dallo stesso foglio resta un orlo.
    for (int tw = 0; tw < 3 && !found; ++tw) {
        bool here = false, beside = false;
        for (int dm = -1; dm <= 1; ++dm) {
            int mm = m + dm;
            if (mm < 0 || mm > EDGE_SAMPLES) continue;
            int other = (tw == 0) ? mm : EDGE_SAMPLES - mm;
            vec4 A = samples.s[edgeSlot(part, side, mm)];
            vec4 B = samples.s[edgeSlot(part, (tw == 2) ? side : (side ^ 1), other)];
            bool on = length(A - B) < 1.0e-3 * max(1.0, length(A));
            if (dm == 0) {
                here = on;
                continue;
            }
            if (tw == 2 && on) {
                vec4 ia = samples.s[edgeSlot(part, side, mm) + 1] - A;
                vec4 ib = samples.s[edgeSlot(part, side, other) + 1] - B;
                ia -= dot(ia, T) * T;
                ib -= dot(ib, T) * T;
                on = other != mm && dot(ia, ib) < 0.5 * length(ia) * length(ib);
            }
            beside = beside || on;
        }
        found = here && beside;
    }
    // INCOLLATO ALL'ORLO OPPOSTO con uno scorrimento qualunque: il campione e
    // uno accanto stanno sulla polilinea del lato opposto. Due orli che corrono
    // uno sull'altro sono un'incollatura, qualunque sia l'angolo fra le falde.
    // Sulla S3 Moving Plane i due "poli" v = +-pi/2 sono stirati sullo stesso
    // cerchio massimo, percorso in versi opposti e con uno scorrimento che
    // dipende da t: la superficie e' chiusa, ma le falde vi si incontrano con
    // un angolo che va da 180 a 0 gradi (strozzature), e con la soglia dei 60
    // gradi ne usciva un bordo a frammenti che lampeggiava. Il campione accanto
    // esclude i contatti in un punto (un orlo che ne attraversa un altro, la
    // giunzione degli orli del Moebius).
    if (!found && onEdgeChain(part, side ^ 1, P, tol)) {
        bool beside = false;
        for (int dm = -1; dm <= 1 && !beside; dm += 2) {
            int mm = m + dm;
            if (mm < 0 || mm > EDGE_SAMPLES) continue;
            vec4 A = samples.s[edgeSlot(part, side, mm)];
            beside = onEdgeChain(part, side ^ 1, A, 1.0e-3 * max(1.0, length(A)));
        }
        found = beside;
    }
    // FORELLINO A UN POLO: il lato e' un anello chiuso piu' corto dell'1% della
    // riga piu' lunga della griglia parallela a lui (stessa famiglia di
    // anelli). Il dominio che si ferma appena prima di un polo singolare
    // lasciava un anellino: Heisenberg Sphere (u da 0.005 a pi - 0.005, 0.2%),
    // Berestovskii Sphere (v fino a 6.263, 0.3%), col bordo un puntino e il
    // radio Border acceso su una sfera. Rispetto alla famiglia e non alla
    // superficie: in un tubo sottile aperto gli anelli sono tutti uguali e le
    // estremita' restano orli. Le punte ad ago della Pseudosphere (3.7%)
    // restano col bordo. Le righe della griglia sottostimano la lunghezza:
    // l'errore va verso "non e' un polo".
    vec4 P0 = samples.s[edgeSlot(part, side, 0)];
    if (!found && length(samples.s[edgeSlot(part, side, EDGE_SAMPLES)] - P0) < 1.0e-3 * max(1.0, length(P0))) {
        bool longer = false;
        for (int l = 0; l <= GRID && !longer; ++l) {
            float run = 0.0;
            for (int k = 0; k < GRID; ++k) {
                run += (side < 2) ? length(samples.s[gridSlot(part, k + 1, l)] - samples.s[gridSlot(part, k, l)])
                                  : length(samples.s[gridSlot(part, l, k + 1)] - samples.s[gridSlot(part, l, k)]);
            }
            longer = run > 100.0 * len;
        }
        found = longer;
    }

    for (int j = 0; j < count && !found; ++j) {
        for (int tt = 0; tt < TILES * TILES && !found; ++tt) {
            int tslot = (j * TILES * TILES + tt) * 2;
            float r = tiles.t[tslot + 1].x;
            // Fra due nodi la superficie si scosta dalle celle: margine sul raggio.
            if (length(P - tiles.t[tslot]) > 1.1 * r + tol) continue;
            int ti = tt / TILES, tj = tt % TILES;
            for (int ci = ti * TILE; ci < ti * TILE + TILE && !found; ++ci) {
                for (int cj = tj * TILE; cj < tj * TILE + TILE && !found; ++cj) {
                    float du = float(ci) + 0.5 - own.x, dv = float(cj) + 0.5 - own.y;
                    if (j == part && abs(du) < 1.5 && abs(dv) < 1.5) continue;
                    vec4 x00 = samples.s[gridSlot(j, ci, cj)];
                    vec4 x10 = samples.s[gridSlot(j, ci + 1, cj)];
                    vec4 x01 = samples.s[gridSlot(j, ci, cj + 1)];
                    vec4 x11 = samples.s[gridSlot(j, ci + 1, cj + 1)];
                    float diag = max(length(x11 - x00), length(x10 - x01));
                    vec3 near0 = pointTriangle(P, x00, x10, x01);
                    vec3 near1 = pointTriangle(P, x01, x10, x11);
                    float dist = min(near0.x, near1.x);
                    // Margine: la curvatura fra i nodi (0.06 della diagonale).
                    // Sulla PROPRIA parte non oltre un quarto del passo del lato:
                    // alla punta della Dini's Surface le celle sono lunghe 0.73 (z
                    // va come log v) e il giro accanto della spirale, a 0.023 dal
                    // lato, cadeva nel margine (0.045) -- una tacca nella punta.
                    // Le cuciture e i lembi della stessa parte ci passano sopra
                    // esattamente; fra parti diverse (patch con passi diversi) no.
                    float margin = 0.06 * diag;
                    if (j == part) margin = min(margin, 0.25 * edgeStep);
                    if (dist >= tol + margin) continue;
                    // Il punto della cella piu' vicino, in celle della parte j.
                    vec2 hit = (near0.x <= near1.x) ? vec2(float(ci) + near0.y, float(cj) + near0.z)
                                                    : vec2(float(ci) + near1.y + near1.z, float(cj) + 1.0 - near1.y);
                    if (j == part) {
                        bool same = true;
                        for (int q = 1; q <= 16 && same; ++q) {
                            vec2 g = own + (hit - own) * (float(q) / 16.0);
                            int gi = clamp(int(floor(g.x)), 0, GRID - 1), gj = clamp(int(floor(g.y)), 0, GRID - 1);
                            vec2 t = clamp(g - vec2(float(gi), float(gj)), 0.0, 1.0);
                            vec4 x = mix(mix(samples.s[gridSlot(part, gi, gj)], samples.s[gridSlot(part, gi + 1, gj)], t.x),
                                         mix(samples.s[gridSlot(part, gi, gj + 1)], samples.s[gridSlot(part, gi + 1, gj + 1)], t.x),
                                         t.y);
                            same = length(x - P) < R;
                        }
                        if (same) continue;
                    }
                    // Direzioni dei vertici della cella nel piano normale al
                    // lato, tranne quelli che vi cadono quasi sopra (i vertici
                    // lungo il lato stesso, dove la direzione e' rumore). La
                    // soglia e' relativa al piu' lontano dei quattro, non alla
                    // diagonale: nei tori di Hopf v entra come v + u, la cella
                    // e' inclinata lungo la fibra e la sua parte normale al
                    // lato e' piccola rispetto alla diagonale -- con un quarto
                    // della diagonale si scartavano tutti e quattro e la
                    // cucitura restava col bordo.
                    // Il foglio deve partire ad almeno 60 gradi dalla direzione
                    // verso l'interno: con una soglia stretta (0.995) bastava
                    // la curvatura dell'orlo a far "coprire" il lato dalla riga
                    // di celle subito dentro (le fasce strette dell'Octahedron
                    // Bands, righe a 0.005: tutto il bordo spariva). Cuciture,
                    // giunture e pieghe stanno ben oltre (coseno da -1 a -0.2),
                    // i cinque lembi della Wound Sphere a 72 e 144 gradi.
                    vec4 w4[4];
                    float L4[4];
                    float Lmax = 0.0;
                    for (int c = 0; c < 4; ++c) {
                        vec4 w = ((c == 0) ? x00 : (c == 1) ? x10 : (c == 2) ? x01 : x11) - P;
                        w -= dot(w, T) * T;
                        w4[c] = w;
                        L4[c] = length(w);
                        Lmax = max(Lmax, L4[c]);
                    }
                    bool apart = false;
                    for (int c = 0; c < 4 && !apart; ++c)
                        apart = L4[c] > max(0.25 * Lmax, tol) && dot(w4[c], inward) < 0.5 * L4[c];
                    if (!apart) continue;
                    // GIACE NEL FOGLIO. Un orlo che ATTRAVERSA un altro foglio
                    // resta un orlo: coperto e' solo il lato che vi giace, almeno
                    // da una parte del punto. Si guarda il campione del lato a
                    // circa una diagonale di cella prima e dopo: deve stare sul
                    // foglio della cella (onSheet). Attraversandolo con un angolo
                    // a, a quella distanza se ne scosta di diag sin a, oltre il
                    // margine gia' da 4-5 gradi; giacendovi, ne dista quanto la
                    // curvatura fra i nodi, dentro il margine. Senza, ogni
                    // incrocio lasciava una tacca nel tubo (Enneper in H3, dove
                    // l'orlo passa a 10 gradi dentro l'altra falda; Richmond),
                    // tanto piu' lunga quanto piu' l'incrocio era radente.
                    // Vicino a un capo del lato il campione si ferma al capo; se
                    // ne resta meno di mezzo k, non dice nulla: il capo puo'
                    // essere un punto singolare per cui passano piu' fogli (i due
                    // poli della Spiral Shell, entrambi nell'origine), e giudicato
                    // da li' copriva i primi campioni (una tacca nell'angolo).
                    int k = clamp(int(ceil(diag / edgeStep)), 1, 32);
                    for (int q = 0; q < 2 && !found; ++q) {
                        int mq = (q == 0) ? max(m - k, 0) : min(m + k, EDGE_SAMPLES);
                        if (2 * abs(mq - m) < k) continue;
                        found = onSheet(j, hit, samples.s[edgeSlot(part, side, mq)], 0.06 * diag,
                                        j == part, ownCell(side, mq));
                    }
                }
            }
        }
    }
    // Grezzo: la quarta passata lo ripulisce e scrive la texture.
    rawFlags.r[(part * 4 + side) * (EDGE_SAMPLES + 1) + m] = found ? 1.0 : 0.0;
}
)").arg(kSharedEdgeSamples).arg(kSharedEdgeGrid).arg(kSharedEdgeTileCells).arg(kSharedEdgeMaxParts);

    QShader shader;
    QString error;
    if (!TubeCurveSampler::bakeCompute(rhi(), src, &shader, &error)) {
        qWarning() << "Bordo: passata dei lati coperti non compilata, resta il test del vertex:" << error;
        return;
    }
    o.sharedEdgeSrb = rhi()->newShaderResourceBindings();
    setSharedEdgeBindings(o);
    o.sharedEdgePipeline = rhi()->newComputePipeline();
    o.sharedEdgePipeline->setShaderResourceBindings(o.sharedEdgeSrb);
    o.sharedEdgePipeline->setShaderStage(QRhiShaderStage(QRhiShaderStage::Compute, shader));
    if (!o.sharedEdgeSrb->create() || !o.sharedEdgePipeline->create()) {
        qWarning() << "Bordo: pipeline dei lati coperti non creata, resta il test del vertex.";
        releaseSharedEdgePipeline(o);
    }
}

bool GLWidget::tubeFramesActive(const SurfaceObject &o) const
{
    return o.tubeFramePipeline && o.tubeFrameSrb && o.tubeFrameWork && o.engine && o.engineMode == ModeParametric
           && drawsAsTube(o);
}

void GLWidget::releaseTubeFramePipeline(SurfaceObject &o)
{
    if (o.tubeFramePipeline) { o.tubeFramePipeline->destroy(); delete o.tubeFramePipeline; o.tubeFramePipeline = nullptr; }
    if (o.tubeFrameSrb) { o.tubeFrameSrb->destroy(); delete o.tubeFrameSrb; o.tubeFrameSrb = nullptr; }
}

// Il compute e' il vertex del tubo ridotto a libreria: ingressi e uscite
// diventano variabili globali, main e gl_Position spariscono, e in coda va il
// main che trasporta la sezione. Cosi' curva, rotazioni 4D e proiezione sono
// LE STESSE del disegno, senza una seconda copia da tenere allineata.
void GLWidget::buildTubeFramePipeline(SurfaceObject &o, const QString &vertexSource)
{
    releaseTubeFramePipeline(o);
    if (!o.tubeFrameTex || !o.tubeFrameWork || !o.ubo
        || !vertexSource.contains(QLatin1String("#define IS_TUBE"))) return;

    QString src = vertexAsComputeLibrary(vertexSource, QStringLiteral("TUBE_FRAME_COMPUTE"),
                                         QStringLiteral("tubeVertexMain"), QStringLiteral("g_tubeFramePosition"));
    if (src.isEmpty()) return;

    // Un workgroup per tubo.
    // ANELLI DOVE SERVONO. A passo uniforme in u, vicino a una cuspide della
    // curva proiettata (Lissajous Layers Wave, mentre la fase corre) la
    // tangente girava fino a 150 gradi fra due anelli: i quadrilateri fra i
    // due tagliavano la punta, piatta e con una tacca. Infittire non basta:
    // a una cuspide vera la svolta sta tutta in un tratto piccolo a piacere.
    // Percio' la curva si campiona fitta e ogni intervallo pesa quanto il
    // massimo fra la sua parte di passo uniforme e la sua svolta divisa per
    // TUBE_TURN_STEP; gli anelli vanno a pesi uguali. Dove la curva e'
    // tranquilla la distribuzione resta uniforme in u (identica a prima); dove
    // la tangente gira in fretta gli anelli si addensano, e dentro un
    // intervallo la tangente dell'anello e' interpolata sulla sfera fra i due
    // campioni: alla cuspide il centro quasi non si muove, gli anelli ruotano
    // attorno alla punta e la chiudono con una calotta tonda.
    // Poi, in parallelo, per ogni anello la direzione locale (con la sua
    // affidabilita'); un thread solo porta la sezione da un anello al
    // successivo (proiezione sul piano normale: nessuna rotazione attorno alla
    // tangente).
    // CONTINUITA' NEL TEMPO, dallo stato dei frame precedenti (nel buffer di
    // lavoro, azzerato quando cambiano curva o anelli). Gli scatti che restano
    // col solo trasporto vengono dalla curva PROIETTATA: dove forma o scioglie
    // una cuspide (svolte di 100-140 gradi fra due anelli) il trasporto che la
    // attraversa cambia di colpo, e lo scarto di chiusura lo ripartisce su
    // lunghi tratti del tubo. E' una proprieta' della curva, non un errore di
    // calcolo, quindi si toglie dalla vista:
    //  - ogni anello si avvicina alla sezione calcolata di una frazione per
    //    frame (u_tubeFrameBlend, costante di tempo 0.1 s): un salto di 20 gradi
    //    diventa una rotazione fluida di un terzo di secondo. Un limite fisso di
    //    gradi per frame non bastava: nel moto normale la sezione ruota gia' di
    //    6-8 gradi per tick (misurato), quanto i salti piu' piccoli. Il prezzo
    //    e' un piccolo ritardo della texture nel moto, senza artefatti;
    //  - l'ANGOLO DI CHIUSURA prosegue quello di prima invece di essere ripreso
    //    fra -180 e +180 gradi (scatta solo oltre un giro e mezzo): senza, al
    //    passaggio per 180 meta' tubo ruoterebbe in un verso e meta' nell'altro;
    //  - la PARTENZA e' quella di prima riportata sul piano normale di adesso,
    //    avvicinata a poco a poco alla direzione locale quando questa e'
    //    affidabile.
    src += QStringLiteral(R"(
layout(local_size_x = 64) in;
layout(rgba32f, binding = 1) writeonly uniform image2D u_frameOut;
// Per tubo 3 vec4 per anello (tangente + affidabilita', direzione locale + u
// dell'anello, sezione mostrata al frame prima + valida), poi 2 vec4 di stato
// per tubo (partenza + valida, angolo di chiusura + valido), in coda i
// campioni fitti di ogni tubo (tangente + svolta cumulata).
layout(std430, binding = 2) coherent buffer TubeFrameWork { vec4 w[]; } work;
const int TUBE_MAX_RINGS = %1;
const int TUBE_MAX_PARTS = %2;
const int TUBE_MAX_SAMPLES = %3;
const float TUBE_TWO_PI = 6.28318530718;
// Svolta massima di un anello sul successivo, dove gli anelli bastano.
const float TUBE_TURN_STEP = 0.2618;   // 15 gradi
shared vec3 s_first;
shared vec3 s_last;
shared float s_chunk[64];

int tubeRingSlot(int row, int i) { return (row * TUBE_MAX_RINGS + i) * 3; }
int tubeStateSlot(int row) { return TUBE_MAX_PARTS * TUBE_MAX_RINGS * 3 + row * 2; }
int tubeSampleSlot(int row, int j) { return TUBE_MAX_PARTS * (TUBE_MAX_RINGS * 3 + 2) + row * TUBE_MAX_SAMPLES + j; }

vec3 tubeCarry(vec3 r, vec3 T) {
    vec3 q = r - dot(r, T) * T;
    return (dot(q, q) > 1.0e-12) ? normalize(q) : r;
}
vec3 tubeTurn(vec3 r, vec3 T, float a) { return cos(a) * r + sin(a) * cross(T, r); }
float tubeAngle(vec3 from, vec3 to, vec3 T) { return atan(dot(cross(from, to), T), dot(from, to)); }
float tubeSpread(vec3 a, vec3 b) { return atan(length(cross(a, b)), dot(a, b)); }

// Da a verso b sulla sfera, frazione f. Opposte (cuspide vera): un asse
// qualunque perpendicolare, l'anello che gira attorno descrive la stessa sfera.
vec3 tubeSlerp(vec3 a, vec3 b, float f) {
    vec3 k = cross(a, b);
    float s = length(k);
    float ang = atan(s, dot(a, b));
    if (ang < 1.0e-4) return normalize(mix(a, b, f));
    if (s > 1.0e-6) {
        k /= s;
    } else {
        vec3 alt = (abs(a.x) < 0.9) ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
        k = normalize(cross(a, alt));
    }
    return cos(f * ang) * a + sin(f * ang) * cross(k, a);
}

void main() {
    int n = int(ubuf.u_tubeRings + 0.5);
    int row = int(ubuf.u_meshIndex + 0.5);
    if (ubuf.u_tubeFramesOn < 0.5 || n < 2 || n > TUBE_MAX_RINGS || row < 0 || row >= TUBE_MAX_PARTS) return;
    float span = ubuf.u_max - ubuf.u_min;
    uint lid = gl_LocalInvocationID.x;

    // 0a. Campioni fitti: sub intervalli per anello, al piu' TUBE_MAX_SAMPLES - 1.
    int sub = clamp((TUBE_MAX_SAMPLES - 1) / (n - 1), 2, 16);
    int m = sub * (n - 1);
    for (int j = int(lid); j <= m; j += 64) {
        vec4 T4;
        work.w[tubeSampleSlot(row, j)] = vec4(tubeProjectedTangent(ubuf.u_min + span * float(j) / float(m), T4), 0.0);
    }
    memoryBarrierBuffer();
    barrier();

    // 0b. Peso cumulato (in .w del campione dopo): blocchi consecutivi per
    //     thread, poi le basi dei blocchi da un thread solo.
    int len = (m + 63) / 64;
    int j0 = int(lid) * len;
    int j1 = min(j0 + len, m);
    float acc = 0.0;
    vec3 ta = (j0 < j1) ? work.w[tubeSampleSlot(row, j0)].xyz : vec3(0.0);
    for (int j = j0; j < j1; ++j) {
        vec3 tb = work.w[tubeSampleSlot(row, j + 1)].xyz;
        acc += max(1.0 / float(sub), tubeSpread(ta, tb) / TUBE_TURN_STEP);
        ta = tb;
    }
    s_chunk[lid] = acc;
    memoryBarrierShared();
    barrier();
    if (lid == 0u) {
        float base = 0.0;
        for (int k = 0; k < 64; ++k) { float c = s_chunk[k]; s_chunk[k] = base; base += c; }
    }
    memoryBarrierShared();
    barrier();
    acc = s_chunk[lid];
    ta = (j0 < j1) ? work.w[tubeSampleSlot(row, j0)].xyz : vec3(0.0);
    for (int j = j0; j < j1; ++j) {
        vec3 tb = work.w[tubeSampleSlot(row, j + 1)].xyz;
        acc += max(1.0 / float(sub), tubeSpread(ta, tb) / TUBE_TURN_STEP);
        ta = tb;
        work.w[tubeSampleSlot(row, j + 1)].w = acc;
    }
    memoryBarrierBuffer();
    barrier();

    // 0c. Anelli a pesi uguali: u e tangente di ognuno, poi la direzione
    //     locale riportata sul piano normale a quella tangente.
    float total = work.w[tubeSampleSlot(row, m)].w;
    for (int i = int(lid); i < n; i += 64) {
        float target = total * float(i) / float(n - 1);
        int lo = 0, hi = m - 1;
        while (lo < hi) {
            int mid = (lo + hi + 1) / 2;
            if (work.w[tubeSampleSlot(row, mid)].w <= target) lo = mid; else hi = mid - 1;
        }
        vec4 a = work.w[tubeSampleSlot(row, lo)];
        vec4 b = work.w[tubeSampleSlot(row, lo + 1)];
        float f = (b.w > a.w) ? clamp((target - a.w) / (b.w - a.w), 0.0, 1.0) : 0.0;
        float u = (i == 0) ? ubuf.u_min
                : (i == n - 1) ? ubuf.u_max
                : ubuf.u_min + span * (float(lo) + f) / float(m);
        vec3 T = tubeSlerp(a.xyz, b.xyz, f);
        vec3 C, Tn, E1;
        vec4 C4, T4;
        float trust;
        tubeLocalFrame(u, C, Tn, E1, C4, T4, trust);
        E1 = tubeNormalTo(E1, T);
        work.w[tubeRingSlot(row, i)] = vec4(T, trust);
        work.w[tubeRingSlot(row, i) + 1] = vec4(E1, u);
        if (i == 0) s_first = C;
        if (i == n - 1) s_last = C;
    }
    memoryBarrierBuffer();
    memoryBarrierShared();
    barrier();
    if (lid != 0u) return;

    // 1. Partenza continua nel tempo.
    vec4 t0 = work.w[tubeRingSlot(row, 0)];
    vec3 T0 = t0.xyz;
    vec3 local0 = work.w[tubeRingSlot(row, 0) + 1].xyz;
    vec4 st = work.w[tubeStateSlot(row)];
    vec3 start = local0;
    if (st.w > 0.5) {
        vec3 prev = tubeCarry(st.xyz, T0);
        float pull = 0.15 * smoothstep(0.02, 0.25, t0.w);
        start = normalize(tubeTurn(prev, T0, pull * tubeAngle(prev, local0, T0)));
    }
    work.w[tubeStateSlot(row)] = vec4(start, 1.0);

    // 2. Giro di prova: dove arriva la sezione, e quanto manca per richiudersi.
    vec3 r = start;
    for (int i = 1; i < n; ++i) r = tubeCarry(r, work.w[tubeRingSlot(row, i)].xyz);
    vec4 sp = work.w[tubeStateSlot(row) + 1];
    float phi = 0.0;
    if (length(s_last - s_first) < 1.0e-4 * (1.0 + length(s_first))) {
        float p = tubeAngle(r, start, T0);
        phi = p;
        if (sp.y > 0.5) {
            float c = p + TUBE_TWO_PI * round((sp.x - p) / TUBE_TWO_PI);
            if (abs(c) <= 1.5 * TUBE_TWO_PI) phi = c;
        }
    }
    work.w[tubeStateSlot(row) + 1] = vec4(phi, 1.0, 0.0, 0.0);

    // 3. Giro vero, con lo scarto ripartito lungo la curva; ogni anello si
    //    avvicina alla sezione calcolata di u_tubeFrameBlend.
    r = start;
    for (int i = 0; i < n; ++i) {
        vec3 T = work.w[tubeRingSlot(row, i)].xyz;
        if (i > 0) r = tubeCarry(r, T);
        vec3 target = tubeTurn(r, T, phi * float(i) / float(n - 1));
        vec4 last = work.w[tubeRingSlot(row, i) + 2];
        vec3 shown = target;
        if (last.w > 0.5) {
            vec3 before = tubeCarry(last.xyz, T);
            shown = tubeTurn(before, T, ubuf.u_tubeFrameBlend * tubeAngle(before, target, T));
        }
        work.w[tubeRingSlot(row, i) + 2] = vec4(shown, 1.0);
        imageStore(u_frameOut, ivec2(2 * i, row), vec4(shown, work.w[tubeRingSlot(row, i) + 1].w));
        imageStore(u_frameOut, ivec2(2 * i + 1, row), vec4(T, 0.0));
    }
}
)").arg(kTubeFrameMaxRings).arg(kTubeFrameMaxParts).arg(kTubeFrameMaxSamples);

    QShader shader;
    QString error;
    if (!TubeCurveSampler::bakeCompute(rhi(), src, &shader, &error)) {
        qWarning() << "Tubi: passata della sezione non compilata, resta l'orientamento locale:" << error;
        return;
    }
    o.tubeFrameSrb = rhi()->newShaderResourceBindings();
    o.tubeFrameSrb->setBindings({
        QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
            0, QRhiShaderResourceBinding::ComputeStage, o.ubo, sizeof(UboData)),
        QRhiShaderResourceBinding::imageStore(1, QRhiShaderResourceBinding::ComputeStage, o.tubeFrameTex, 0),
        QRhiShaderResourceBinding::bufferLoadStore(2, QRhiShaderResourceBinding::ComputeStage, o.tubeFrameWork)
    });
    // Curva nuova: lo stato dei frame precedenti non le appartiene.
    o.tubeFrameStateReset = true;
    o.tubeFramePipeline = rhi()->newComputePipeline();
    o.tubeFramePipeline->setShaderResourceBindings(o.tubeFrameSrb);
    o.tubeFramePipeline->setShaderStage(QRhiShaderStage(QRhiShaderStage::Compute, shader));
    if (!o.tubeFrameSrb->create() || !o.tubeFramePipeline->create()) {
        qWarning() << "Tubi: pipeline della sezione non creata, resta l'orientamento locale.";
        releaseTubeFramePipeline(o);
    }
}

// ==========================================================
// IMMAGINI PROPRIE DELLE FASCE
// ==========================================================

QString GLWidget::imagePathInTextureCode(const QString &code)
{
    static const QRegularExpression imgRe(R"(^\s*//IMG:\s*(.*)$)",
                                          QRegularExpression::MultilineOption);
    const QRegularExpressionMatch m = imgRe.match(code);
    return m.hasMatch() ? m.captured(1).trimmed() : QString();
}

const GLWidget::PartImage *GLWidget::partImageFor(const SurfaceObject &o, const MeshPart &p) const
{
    // In ambito "All" l'aspetto per-fascia e' sospeso: vale la superficie.
    if (o.meshAppearanceUniform || !p.hasCustomTexture) return nullptr;
    const QString path = imagePathInTextureCode(p.textureCode);
    if (path.isEmpty()) return nullptr;
    const auto it = o.partImages.constFind(path);
    return (it != o.partImages.constEnd() && it->tex && it->srb) ? &it.value() : nullptr;
}

// La fascia attiva ha un'immagine da campionare? La sua (nominata e non
// risultata illeggibile) oppure, in mancanza, quella della superficie. Serve al
// DISPLAY dei picker Colore: senza immagine gli script che campionano iChannel0
// mostrano la scacchiera di ripiego, che e' fatta di u_col1/u_col2.
bool GLWidget::activeMeshSamplesImage() const
{
    if (!m_obj->surfaceImagePath.isEmpty()) return true;
    if (m_obj->activeMeshPart < 0 || !m_obj->engine) return false;
    const std::vector<MeshPart> &parts = m_obj->engine->getMeshParts();
    if (m_obj->activeMeshPart >= (int)parts.size()) return false;
    const MeshPart &p = parts[m_obj->activeMeshPart];
    if (!p.hasCustomTexture) return false;
    const QString path = imagePathInTextureCode(p.textureCode);
    if (path.isEmpty()) return false;
    const auto it = m_obj->partImages.constFind(path);
    // Non ancora caricata (lo fa il prossimo frame) conta come presente.
    return it == m_obj->partImages.constEnd() || !it->failed;
}

// L'immagine propria della fascia `index` ("" se non ne ha una caricata): per
// i test, che verificano cio' che la GPU ha davvero in mano.
QString GLWidget::meshPartLoadedImagePath(int index) const
{
    if (!m_obj->engine) return QString();
    const std::vector<MeshPart> &parts = m_obj->engine->getMeshParts();
    if (index < 0 || index >= (int)parts.size()) return QString();
    return partImageFor(*m_obj, parts[index]) ? imagePathInTextureCode(parts[index].textureCode)
                                      : QString();
}

QRhiShaderResourceBindings *GLWidget::bindingsForPart(const SurfaceObject &o, const MeshPart &p) const
{
    if (const PartImage *img = partImageFor(o, p)) return img->srb;
    return o.bindingsDyn ? o.bindingsDyn : o.bindings;
}

// Allinea le texture GPU alle immagini nominate dalle fasce: carica quelle
// nuove, distrugge quelle che nessuna fascia nomina piu'. Nel frame, dove le
// risorse RHI si possono creare e distruggere.
void GLWidget::syncPartImages(SurfaceObject &o, QRhiResourceUpdateBatch *resourceUpdates)
{
    if (!rhi() || !o.engine || !o.ubo || !m_sampler) return;

    // Le immagini in uso. Contano anche le fasce con la texture SPENTA: lo
    // script (e il suo tag) restano, e riaccendendola l'immagine e' gia' li'.
    // STESSO FILE DELLA SUPERFICIE: non si carica due volte. La fascia disegna
    // coi binding della superficie, che allo slot 1 hanno gia' quell'immagine
    // (e' il caso dei record salvati prima di questa feature, dove il tag della
    // fascia ripeteva quello della superficie). Se la superficie cambia
    // immagine i percorsi non coincidono piu' e la fascia carica la propria.
    QSet<QString> used;
    for (const MeshPart &p : o.engine->getMeshParts()) {
        if (!p.hasCustomTexture) continue;
        const QString path = imagePathInTextureCode(p.textureCode);
        if (!path.isEmpty() && path != o.surfaceImagePath) used.insert(path);
    }
    // L'immagine della texture del BORDO vive nella stessa cache: stessi
    // binding, e una sola copia se coincide con quella di una fascia.
    if (o.borderRadius > 0.0f) {
        const QString path = imagePathInTextureCode(o.borderTexCode);
        if (!path.isEmpty() && path != o.surfaceImagePath) used.insert(path);
    }

    for (auto it = o.partImages.begin(); it != o.partImages.end(); ) {
        if (used.contains(it.key())) { ++it; continue; }
        if (it->srb) { it->srb->destroy(); delete it->srb; }
        if (it->tex) { it->tex->destroy(); delete it->tex; }
        it = o.partImages.erase(it);
    }

    for (const QString &path : used) {
        if (o.partImages.contains(path)) continue;
        PartImage entry;
        QString reason;
        QImage img = readTextureImage(path, &reason);
        if (img.isNull()) {
            // Immagine non caricabile: la fascia ricade su quella della
            // SUPERFICIE (o sulla scacchiera, se non c'e' nemmeno quella), come
            // prima che le fasce potessero averne una propria. Si prova una
            // volta sola, finche' il tag non cambia.
            // Il file MANCA (record aperto su un altro dispositivo): in
            // silenzio. Il file c'e' ma non e' un'immagine: si avvisa, come
            // loadTextureFromFile.
            qWarning() << "GLWidget: immagine della fascia non caricabile:" << path << reason;
            entry.failed = true;
            o.partImages.insert(path, entry);
            if (QFileInfo::exists(path)) emit textureImageLoadFailed(path, reason);
            continue;
        }
        // Stesso formato, colori e verso dell'immagine di superficie
        // (loadTextureFromImage).
        img = textureImage(img).flipped(Qt::Orientations(Qt::Vertical));
        fitToGpuTextureLimit(rhi(), img);
        entry.tex = rhi()->newTexture(QRhiTexture::RGBA8, img.size(), 1);
        entry.tex->create();
        QRhiTextureSubresourceUploadDescription subresDesc(img.constBits(), img.sizeInBytes());
        resourceUpdates->uploadTexture(entry.tex,
                                       QRhiTextureUploadDescription({ QRhiTextureUploadEntry(0, 0, subresDesc) }));

        // Stesso LAYOUT di bindingsDyn (UBO con dynamic offset allo slot 0,
        // texture allo slot 1): le pipeline costruite su quello accettano
        // questi binding al draw.
        entry.srb = rhi()->newShaderResourceBindings();
        entry.srb->setBindings({
            QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                0,
                QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
                o.ubo, sizeof(UboData)),
            QRhiShaderResourceBinding::sampledTexture(
                1, QRhiShaderResourceBinding::FragmentStage, entry.tex, m_sampler),
            tubeFramesBinding(o),
            borderEdgesBinding(o),
            sharedEdgesBinding(o),
            peelPrevBinding()
        });
        entry.srb->create();
        o.partImages.insert(path, entry);
    }
}

// L'UBO e' stato ricreato: i binding delle immagini di fascia puntavano al
// vecchio buffer (stessa trappola di bindingsDyn in ensureUboCapacity).
void GLWidget::rebindPartImages(SurfaceObject &o)
{
    for (auto it = o.partImages.begin(); it != o.partImages.end(); ++it) {
        if (!it->srb || !it->tex) continue;
        it->srb->setBindings({
            QRhiShaderResourceBinding::uniformBufferWithDynamicOffset(
                0,
                QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
                o.ubo, sizeof(UboData)),
            QRhiShaderResourceBinding::sampledTexture(
                1, QRhiShaderResourceBinding::FragmentStage, it->tex, m_sampler),
            tubeFramesBinding(o),
            borderEdgesBinding(o),
            sharedEdgesBinding(o),
            peelPrevBinding()
        });
        it->srb->updateResources();
    }
}

void GLWidget::releasePartImages(SurfaceObject &o)
{
    for (auto it = o.partImages.begin(); it != o.partImages.end(); ++it) {
        if (it->srb) { it->srb->destroy(); delete it->srb; }
        if (it->tex) { it->tex->destroy(); delete it->tex; }
    }
    o.partImages.clear();
}

void GLWidget::initialize(QRhiCommandBuffer *cb)
{
    if (m_obj->ubo) {
        return;
    }

    // Della VISTA: la texture "tappabuchi" (scacchiera: serve il cb per
    // l'upload) e il suo sampler, prima delle risorse degli oggetti, i cui
    // binding la referenziano.
    createDummyTexture(cb);
    for (const auto &obj : m_objects) initObjectResources(*obj);
}

// Le risorse GPU di UN oggetto: UBO a blocchi, buffer di mesh, wireframe e
// bordo, risorse dei compute (tubi, lati), binding, prima pipeline.
void GLWidget::initObjectResources(SurfaceObject &o)
{
    // --- 1. CREAZIONE UBO (Uniform Buffer Object) ---
    // MULTI-MESH: l'UBO non contiene piu' un blocco solo ma un ARRAY di blocchi,
    // uno per parte di mesh (i limiti u_min/u_max/v_min/v_max e u_meshIndex sono
    // per-parte). Ogni draw call seleziona il suo blocco con un dynamic offset.
    // Lo stride e' allineato secondo l'API grafica: ubufAlignment() vale 256 su
    // Metal/Vulkan, quindi NON si puo' usare sizeof(UboData) come passo.
    o.uboBlockStride = rhi()->ubufAlignment();
    while (o.uboBlockStride < sizeof(UboData)) {
        o.uboBlockStride += rhi()->ubufAlignment();
    }
    ensureUboCapacity(o, kInitialUboBlocks);

    // --- 2. CREAZIONE VBO E IBO ---
    // In RHI è meglio pre-allocare un buffer grande per evitare di ricrearlo a ogni frame.
    // 500.000 vertici sono un limite di sicurezza abbondante per la tua griglia.
    int maxVertexSize = 500000 * sizeof(Vertex);
    int maxIndexSize = 1000000 * sizeof(unsigned int);

    o.vbo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, maxVertexSize);
    o.vbo->create();

    o.ibo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::IndexBuffer, maxIndexSize);
    o.ibo->create();

    o.wireframeIbo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::IndexBuffer, maxIndexSize);
    o.wireframeIbo->create();

    // Bordo: piccolo, cresce al primo upload che non ci sta.
    o.borderVbo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, 65536 * sizeof(Vertex));
    o.borderVbo->create();
    o.borderIbo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::IndexBuffer, 262144 * sizeof(unsigned int));
    o.borderIbo->create();
    o.borderWireIbo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::IndexBuffer, 65536 * sizeof(unsigned int));
    o.borderWireIbo->create();
    o.borderUploaded = false;

    // --- 3. CREAZIONE TEXTURE E BINDINGS ---
    // A. La texture "tappabuchi" (m_dummyTexture) e' della vista: c'e' gia'.
    // Prima dei binding della superficie, che le referenziano agli slot 2-4.
    createTubeFrameResources(o);
    createBorderEdgeResources(o);
    createSharedEdgeResources(o);

    // B. Colleghiamo l'UBO al binding 0 e la TEXTURE al binding 1
    o.bindings = rhi()->newShaderResourceBindings();
    o.bindings->setBindings({
        QRhiShaderResourceBinding::uniformBuffer(0,
                                                 QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage,
                                                 o.ubo),
        QRhiShaderResourceBinding::sampledTexture(1,
                                                  QRhiShaderResourceBinding::FragmentStage,
                                                  m_dummyTexture, m_sampler),
        peelPrevBinding()
    });
    o.bindings->create();

    // C. Binding della superficie con dynamic offset (multi-mesh). Va creato
    // PRIMA di buildPipeline(): le pipeline parametriche si costruiscono su
    // questo layout, e il layout dichiarato dalla pipeline deve combaciare con
    // quello passato a setShaderResources al draw.
    ensureDynamicBindings(o, m_dummyTexture);

    // Inizializzazioni di base dell'engine che avevi prima
    if (o.eqX.isEmpty()) {
        o.eqX = "sin(u)"; o.eqY = "cos(u)"; o.eqZ = "v"; o.eqW = "0";
        o.engine->setEquations(o.eqX, o.eqY, o.eqZ, o.eqW);
    }

    // Un oggetto aggiunto alla scena arriva qui al primo frame, gia' caricato: in
    // Ray Marching lo script e' una SDF su 'p', che nel vertex a mesh non compila.
    // Se poi diventa parametrico la costruisce prepareObjectGeometry.
    if (o.engineMode != ModeImplicit) buildPipeline(o);
}

void GLWidget::render(QRhiCommandBuffer *cb)
{
    // GLI OGGETTI: quelli tolti da abbastanza frame si liberano, quelli
    // aggiunti dopo initialize hanno le risorse GPU al loro primo frame.
    // L'oggetto 0 e' l'ambiente: lo sfondo prende i suoi uniform.
    releaseRetiredObjects();
    for (const auto &obj : m_objects)
        if (!obj->ubo) initObjectResources(*obj);
    SurfaceObject &env = *m_objects.front();
    const bool anySurfaceAnimating = std::any_of(m_objects.begin(), m_objects.end(),
        [](const std::unique_ptr<SurfaceObject> &obj) { return obj->surfaceAnimating; });
    const bool anyImplicit = std::any_of(m_objects.begin(), m_objects.end(),
        [](const std::unique_ptr<SurfaceObject> &obj) { return obj->engineMode == ModeImplicit; });

    // ==========================================================
    // WATCHDOG DI PERFORMANCE (avviso da rallentamento)
    // ==========================================================
    // Misuriamo l'intervallo tra frame consecutivi: quando un'animazione e'
    // attiva ma il throughput resta sotto ~13 fps abbastanza a lungo, il carico
    // GPU e' eccessivo e avvisiamo l'utente (una sola volta). Non modifichiamo la
    // qualita' (l'adaptive su raySteps fu provata e rimossa perche' peggiorava):
    // qui solo avviso. Si misura SOLO con animazione attiva, altrimenti gli
    // intervalli non rappresentano un throughput continuo.
    {
        // Durante l'esportazione video il rendering e' frame-by-frame (cattura +
        // scrittura su disco tra i frame): gli intervalli sono lentissimi per
        // costruzione, non per carico GPU. Saltiamo il watchdog per non dare un
        // falso avviso "il rendering rallenta" durante la registrazione.
        const bool animating = !m_isRecording &&
                               (anyObjectRotating() || anySurfaceAnimating || m_pathAnimating
                                || anyObjectPathRunning());
        if (animating) {
            // Il PRIMO frame dopo l'avvio (o ri-avvio) dell'animazione non e' una
            // misura valida: l'intervallo dal frame precedente include il tempo da
            // FERMI (click di start, pausa UI), non il costo GPU. Misurarlo dava un
            // dtMs enorme che inquinava l'EMA e faceva scattare un FALSO avviso
            // proprio allo start/stop di preset scorrevoli. Lo saltiamo.
            const bool justResumed = !m_wasAnimating;
            // Finestra di grazia post-export: entro kPerfGraceMs dal ritorno live
            // (m_perfGraceClock avviato in setRecordingActive(false)) scartiamo le
            // misure — il transitorio di ripristino puo' durare piu' frame lenti
            // su mobile e NON e' carico GPU. Scaduta la finestra, la fermiamo
            // (invalidate) cosi' non ricade mai piu' in questo ramo.
            constexpr qint64 kPerfGraceMs = 500;
            const bool inGrace = m_perfGraceClock.isValid() &&
                                 m_perfGraceClock.elapsed() < kPerfGraceMs;
            if (!inGrace && m_perfGraceClock.isValid()) m_perfGraceClock.invalidate();
            if (m_frameClock.isValid() && !justResumed && !inGrace) {
                float dtMs = (float)m_frameClock.nsecsElapsed() / 1.0e6f;

                // Soglia per piattaforma: su Android il watchdog del driver GPU
                // puo' uccidere l'app prima dell'avviso, quindi avvisiamo PRIMA
                // (2 fps); su desktop, dove non c'e' kill, scendiamo a ~1.5 fps.
#if defined(Q_OS_ANDROID)
                constexpr float kSlowFrameMs = 500.0f;  // ~2 fps
#else
                constexpr float kSlowFrameMs = 667.0f;  // ~1.5 fps
#endif
                constexpr float kSlowDwellMs = 600.0f;  // sostenuto per >0.6 s
                constexpr int   kSlowRunToWarn = 2;     // campioni lenti consecutivi minimi
                                                        // per avvisare: e' il guard che
                                                        // conserva l'immunita' ai picchi
                                                        // isolati con l'EMA asimmetrica
                // Oltre questo, un dtMs NON e' piu' classificabile come frame lento
                // vs. buco da inattivita' guardando il solo valore: serve il contesto
                // (isolato vs. sequenza). Vedi ramo "frame enorme" sotto.
                constexpr float kHugeFrameMs   = 2000.0f;
                constexpr int   kHugeRunToWarn = 3;      // N frame enormi consecutivi
                                                         // = collasso reale, non un buco.
                                                         // 3 (non 2): il ritorno da
                                                         // app-in-background produce 1-2
                                                         // frame enormi (ricompilazione/
                                                         // riscaldamento), non 3+ di fila.

                if (dtMs <= kHugeFrameMs) {
                    m_hugeFrameRun = 0;  // frame "normale": interrompe una sequenza enorme
                    m_slowFrameRun = (dtMs > kSlowFrameMs) ? m_slowFrameRun + 1 : 0;

                    // EMA ASIMMETRICA: in salita (campione sopra soglia) peso 0.35,
                    // cosi' un rallentamento vero viene agganciato in 2-3 frame e
                    // l'avviso precede (o quasi) gli artefatti da budget GPU
                    // (magenta/tremolii), invece di arrivare dopo ~5 s di media
                    // pigra; in discesa resta 0.15 (recupero morbido). ATTENZIONE:
                    // con 0.35 un SINGOLO picco fin quasi a 2 s porta l'EMA oltre
                    // soglia da solo (0.35*2000 = 700 > kSlowFrameMs): l'immunita'
                    // ai picchi isolati non la da' piu' l'aritmetica dell'EMA
                    // (0.15*2000 = 300 la garantiva), la da' m_slowFrameRun nella
                    // condizione di avviso (>= kSlowRunToWarn campioni lenti DI FILA).
                    const float emaW = (dtMs > kSlowFrameMs) ? 0.35f : 0.15f;
                    m_avgFrameMs = (1.0f - emaW) * m_avgFrameMs + emaW * dtMs;

                    if (m_avgFrameMs > kSlowFrameMs) {
                        m_slowAccumMs += dtMs;
                        // UN SOLO avviso per scena: dopo il primo, m_perfWarnDismissed
                        // (settato dal connect via acknowledgePerformanceWarning) zittisce
                        // TUTTO — anche un ulteriore peggioramento — finche' non cambiano
                        // le impostazioni. Il riarmo avviene SOLO al reale cambio
                        // scena/effetti, in rebuildShader() (azzera dismissed e level).
                        // Ne' lo stop/riavvio dei moti ne' l'oscillazione attorno alla
                        // soglia riarmano: e' cio' che elimina il vecchio popup "random".
                        // firstTime resta la condizione del PRIMO avviso di una scena.
                        const bool firstTime = (m_perfWarnLevelMs <= 0.0f);
                        if (!m_perfWarnDismissed && m_slowAccumMs >= kSlowDwellMs
                            && m_slowFrameRun >= kSlowRunToWarn && firstTime) {
                            m_perfWarnLevelMs = m_avgFrameMs;  // livello mostrato
                            emit performanceWarning();
                        }
                    } else {
                        // Tornati sopra soglia (fluidi): svuotiamo solo l'accumulo
                        // di dwell. NON azzeriamo m_perfWarnLevelMs qui: una scena
                        // che OSCILLA intorno alla soglia (fluida->lenta->fluida)
                        // non deve riavvisare a ogni ricaduta. Il guard
                        // !m_perfWarnDismissed sopra gia' zittisce dopo il primo
                        // avviso; il livello si riarma solo al reale cambio scena
                        // (rebuildShader azzera level e dismissed insieme).
                        m_slowAccumMs = 0.0f;
                    }
                } else {
                    // dtMs ENORME (> 2 s). Un frame isolato di questa entita' e' un
                    // buco da inattivita' (timer in pausa, finestra nascosta) e va
                    // scartato — NON inquiniamo l'EMA con 5000 ms. MA una SEQUENZA di
                    // frame enormi consecutivi NON e' inattivita': e' un collasso GPU
                    // reale (caso iPad: RM + trasparenza a ~0.2 fps, ogni frame ~5 s).
                    // Su desktop lo stesso record rende frame < 2 s e cade nel ramo
                    // sopra, quindi li' l'avviso scattava gia'; su iPad TUTTI i frame
                    // sforavano i 2 s e venivano scartati -> il watchdog restava muto.
                    // Contiamo i consecutivi: al kHugeRunToWarn-esimo, e' collasso.
                    // Un frame enorme e' comunque un campione LENTO: alimenta anche
                    // m_slowFrameRun, cosi' le sequenze miste (1.8 s, 2.5 s, 1.8 s...)
                    // non azzerano l'evidenza del ramo EMA a ogni sforamento dei 2 s.
                    ++m_slowFrameRun;
                    if (++m_hugeFrameRun >= kHugeRunToWarn) {
                        const bool firstTime = (m_perfWarnLevelMs <= 0.0f);
                        if (!m_perfWarnDismissed && firstTime) {
                            m_perfWarnLevelMs = dtMs;  // livello indicativo (frame enorme)
                            emit performanceWarning();
                        }
                    }
                } // chiude: if (dtMs <= kHugeFrameMs) / else
            }
            m_wasAnimating = true;
        } else {
            // Animazione ferma: azzeriamo SOLO gli accumulatori di misura, cosi'
            // la prossima animazione riparte da uno stato pulito. NON riarmiamo
            // m_perfWarnDismissed: fermare/riavviare la STESSA scena (o l'export
            // che ferma+riavvia i timer) non deve far ricomparire il popup. Il
            // riarmo avviene solo su reale cambio scena/effetti, in
            // rebuildShader(). ("Un avviso per scena finche' non cambiano le
            // impostazioni.")
            m_slowAccumMs = 0.0f;
            m_avgFrameMs = 16.0f;
            m_perfWarnLevelMs = 0.0f;
            m_slowFrameRun = 0;
            m_hugeFrameRun = 0;
            m_wasAnimating = false;
        }
        m_frameClock.restart();
    }

    // ==========================================================
    // PARTE COMUNE (SEMPRE IN ESECUZIONE)
    // ==========================================================
    QRhiResourceUpdateBatch *resourceUpdates = rhi()->nextResourceUpdateBatch();

    // --- CALCOLO MATRICI E TELECAMERA ---
    QSize outputSize = renderTarget()->pixelSize();
    float aspect = (float)outputSize.width() / (float)(outputSize.height() > 0 ? outputSize.height() : 1);

    if (m_isFlatView) {
        m_projection.setToIdentity();
        m_view.setToIdentity();
    } else {
        m_projection.setToIdentity();
        // Piani near/far scalati con la distanza della camera. Un far fisso a
        // 100 tagliava la parte lontana di oggetti grandi quando si rimpicciolisce
        // (la camera arretra oltre i 100). Scalando NEAR e FAR insieme il rapporto
        // far/near resta costante (~10000, come l'originale 0.01:100), quindi la
        // precisione del depth buffer non peggiora (niente z-fighting/appiattimento)
        // e a camDist=4 si riottengono esattamente i valori storici.
        float camDist = m_cameraPos.length();
        if (camDist < 0.1f) camDist = 4.0f;
        float nearPlane = camDist * 0.0025f;
        float farPlane  = camDist * 25.0f;
        // LA CAMERA DELLA GUIDA LIBERA va dappertutto, centro della scena
        // compreso: li' il far qui sopra si stringeva a poche unita' e tagliava
        // gli oggetti intorno. Il far copre la scena da qualunque punto
        // (distanza dal centro piu' 4, la camera d'apertura), il near resta
        // quello storico a 4 unita', piu' fine vicino al centro.
        if (m_driveCamera) {
            nearPlane = 0.0025f * std::clamp(camDist, 1.0f, 4.0f);
            farPlane = (camDist + 4.0f) * 25.0f;
        }
        if (projectionMode == Ortho4D) {
            float halfHeight = camDist * std::tan(effectiveCameraFov() * 0.5f * M_PI / 180.0f);
            float halfWidth = halfHeight * aspect;
            // NEAR SIMMETRICO IN ORTOGONALE (-far invece di nearPlane).
            // In prospettiva la camera e' un punto e il cono si stringe verso di
            // lei: cio' che sta prima del near e' poco o fuori campo. In
            // ortogonale i raggi sono PARALLELI e il volume e' un box a sezione
            // costante: tutto cio' che sta prima del near viene tagliato in
            // pieno. Con una camera vicina alla superficie (i record di path la
            // salvano DENTRO l'oggetto: Klein3D Racing a distanza 1.06) meta'
            // figura ha z negativo e spariva, mentre lo stesso preset caricato
            // dal ramo Surface (camera a 4.0) si vedeva intero.
            // Estendendo il box all'indietro fino a -farPlane la camera si
            // comporta come una lastra: nessun taglio, da qualunque distanza.
            //
            // COSTO SUL DEPTH BUFFER: in ortogonale z_ndc e' LINEARE in z_eye,
            // quindi conta solo l'AMPIEZZA (far-near), non il rapporto far/near
            // che governa il caso prospettico citato qui sopra. Raddoppiando
            // l'ampiezza la risoluzione si dimezza: a camDist=4 si passa da
            // 6.0e-06 a 1.2e-05 unita' per livello su depth a 24 bit. Margine
            // ampio; il ramo prospettico resta invariato.
            // COL VOLUME DELLA SCENA si taglia al piano della camera, come in
            // prospettiva (scelta dell'utente, 2026-12-05): il gas parte da li', e
            // cio' che stava dietro -- gli spigoli del reticolo -- restava senza
            // velo, righe nette sopra le nubi (glwidget_volume.cpp).
            m_projection.ortho(-halfWidth, halfWidth, -halfHeight, halfHeight, anyVolumeShown() ? 0.0f : -farPlane, farPlane);
        } else {
            m_projection.perspective(effectiveCameraFov(), aspect, nearPlane, farPlane);
        }
        // In H3 gli oggetti arrivano nella carta di Klein attorno alla camera
        // (vertex shader, HYPERBOLIC): tutto lo spazio sta nella palla di
        // raggio 1, quindi il far e' il bordo all'infinito, un soffio oltre 1:
        // lontano la profondita' di Klein tende a 1 piu' in fretta della
        // precisione del float (1 - tanh d ~ 2e^-2d), e con far = 1 esatto i
        // punti oltre ~9 raggi sparivano a caso per arrotondamento. near come in
        // euclideo, scalato con la distanza D della camera dal centro della
        // scena (in raggi; vicino al centro sono quasi le coordinate di Klein):
        // col raggio di curvatura grande la scena e' piccola in raggi, e un near
        // fisso tagliava gli oggetti vicini.
        // ORTOGONALE: la vista da fuori (hyperbolicOutsideView). Gli oggetti
        // arrivano nella palla di Poincare' centrata nel centro della scena
        // (x / (1 + w), vertex shader), e la camera euclidea la guarda in
        // parallelo: finestra e spostamento laterale in curvedOrthoHalfHeight
        // e curvedOutsideOffset; in profondita' tutta la palla, da -1 a 1.
        // IN S3 la profondita' e' la distanza lungo il raggio, da 0 a 2 pi
        // (surface.vert, sphericalClip, la passa dalla proiezione come un punto
        // a quella profondita'): il far un soffio oltre 2 pi, il near come in H3.
        // Le viste da fuori di S3 (curvedOutsideView): la carta stereografica
        // (Stereographic) arriva lontano, fino a 50 (2 atan 50 = 177.7 gradi
        // dal centro; oltre, l'antipodo del centro e' il punto all'infinito);
        // la carta ortogonale (Orthogonal) sono le due palle di raggio 1,
        // nella finestra che le contiene (sphericalChartHalfHeight), col suo
        // zoom e il suo centro (zoomSphericalChart, panSphericalChart).
        if (curvedSpace()) {
            m_projection.setToIdentity();
            const auto outside = [&](float halfH, QVector2D q, float farPlane) {
                m_projection.ortho(q.x() - halfH * aspect, q.x() + halfH * aspect, q.y() - halfH, q.y() + halfH,
                                   -farPlane, farPlane);
            };
            switch (curvedView()) {
            case CurvedView::None:
            case CurvedView::Inside:
                m_projection.perspective(effectiveCameraFov(), aspect, float(curvedNearPlane()),
                                         m_spherical ? float(kS3DepthFar) : 1.001f);
                break;
            case CurvedView::OutsideBall:
                outside(curvedOrthoHalfHeight(), curvedOutsideOffset(), m_spherical ? 50.0f : 1.001f);
                break;
            case CurvedView::TwoBalls:
                outside(sphericalChartHalfHeight(aspect), m_s3ChartCentre, 1.001f);
                break;
            case CurvedView::HalfSpace:
                m_projection = halfSpaceProjection(aspect);
                break;
            }
        }
        // IL RIQUADRO SPOSTATO di una cattura d'immagine (setCaptureShift): la
        // stessa proiezione, traslata nel clip space. A zero niente cambia.
        if (!m_captureShift.isNull()) {
            QMatrix4x4 shift;
            shift(0, 3) = m_captureShift.x();
            shift(1, 3) = m_captureShift.y();
            m_projection = shift * m_projection;
        }

        updateViewMatrix();
    }

    // OROLOGI della scena: prima degli UBO, che leggono il tempo.
    // 1. CALCOLO DEL DELTA TIME (dt) GLOBALE
    float currentRealTime = (float)m_surfaceTimer.elapsed() / 1000.0f;
    float dt = currentRealTime - m_lastRealTime;
    if (dt < 0) dt = 0; // Protezione al riavvio del timer
    m_lastRealTime = currentRealTime;

    // 2. OROLOGI: in uso normale avanzano qui, col dt reale. In registrazione
    // li avanza il loop del recorder (advanceClocksBy col dt del frame): il
    // frame i mostra cio' che lo schermo mostrerebbe al tempo equivalente, e
    // un modulo fermo resta fermo in entrambi i casi, senza congelamenti.
    // m_lastRealTime si aggiorna comunque (sopra): a fine REC il primo dt
    // live e' quello di un frame, non la durata della registrazione.
    if (!m_clocksDrivenByRecorder) advanceClocksBy(dt);

    // LA CAMERA NEL RIFERIMENTO DI UN OGGETTO MOBILE (cameraPathFrame): dopo gli
    // orologi, che muovono l'oggetto, la posa del path si riporta nel suo
    // riferimento com'e' ora, e la vista si rifa' (refreshFramedCamera).
    if (!m_isFlatView && refreshFramedCamera()) updateViewMatrix();

    // L'OGGETTO: uniform (posa, parti, bordo) e texture.
    // GLI OGGETTI, prima parte: uniform (posa, parti, bordo) e texture. Gli
    // uniform di ciascuno restano da parte: le fasi seguenti li rileggono da
    // m_uboData, e lo sfondo copia quelli dell'ambiente.
    std::vector<UboData> objectUbos;
    objectUbos.reserve(m_objects.size());
    for (const auto &obj : m_objects) {
        prepareObjectUniforms(*obj, resourceUpdates);
        prepareObjectTexture(*obj, resourceUpdates);
        objectUbos.push_back(m_uboData);
    }
    m_uboData = objectUbos.front();
    const ClockTimes clocks = clockTimes(env);

    // =========================================================================
    // GESTIONE COMUNE SFONDO 2D (Texture Upload, UBO, VBO)
    // Questo serve sia alla Parametrica che al Ray Marching!
    // =========================================================================
    if (m_backgroundTextureNeedsUpload && !m_pendingBackgroundImage.isNull()) {
        if (!m_bgBindings) initBackgroundShader();

        if (m_backgroundTexture) {
            m_backgroundTexture->destroy();
            delete m_backgroundTexture;
        }

        fitToGpuTextureLimit(rhi(), m_pendingBackgroundImage);
        m_backgroundTexture = rhi()->newTexture(QRhiTexture::RGBA8, m_pendingBackgroundImage.size(), 1);
        m_backgroundTexture->create();

        QRhiTextureSubresourceUploadDescription bgSubresDesc(m_pendingBackgroundImage.constBits(), m_pendingBackgroundImage.sizeInBytes());
        QRhiTextureUploadEntry bgEntry(0, 0, bgSubresDesc);
        QRhiTextureUploadDescription bgUploadDesc({ bgEntry });
        resourceUpdates->uploadTexture(m_backgroundTexture, bgUploadDesc);

        m_bgBindings->setBindings({
            QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, m_bgUbo),
            QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, m_backgroundTexture, m_sampler)
        });
        m_bgBindings->create();

        m_backgroundTextureNeedsUpload = false;
    }

    if (m_useBackgroundTexture || m_isFlatView || anyImplicit) {
        if (!m_bgBindings) initBackgroundShader();

        if (m_bgUbo) {
            UboData bgUboData = m_uboData;
            bgUboData.time = clocks.bg;
            // Lo sfondo è sempre opaco: lo slider trasparenza del renderer agisce
            // sulla superficie (m_uboData.alpha), non deve sbiadire la texture di
            // background fondendola col clearColor (pipeline bg con blend SrcAlpha).
            bgUboData.alpha = 1.0f;

            if (m_bgTexColorsSet) {
                bgUboData.col1 = m_bgTexCol1;
                bgUboData.col2 = m_bgTexCol2;
            }

            bgUboData.zoom = m_bgZoom;
            bgUboData.center = m_bgPan;
            bgUboData.rotation = m_bgRotation;

            // SFONDO SOLIDALE: la matrice che porta un pixel dello schermo alla
            // DIREZIONE del mondo in cui guarda, letta da bgBaseUV() nello shader.
            //
            // Viaggia in u_mvpMatrix di QUESTA copia dell'UBO, che lo sfondo non
            // usava: il vertex shader dello sfondo non dichiara nemmeno il blocco
            // (rebuildBackgroundShader), e nessun ramo del fragment la legge. Un
            // campo NUOVO avrebbe invece toccato SceneUBO, che va tenuto identico
            // fra gli stadi (su Adreno una discordanza = schermo vuoto, vedi
            // CLAUDE.md). La copia e' dello sfondo soltanto: la superficie ha il
            // suo buffer e non ne risente.
            // Oltre al 3x3 della direzione, due celle della colonna 3 (fuori dal
            // mat3 che lo shader estrae):
            //   (3,3) = la MODALITA' (BgSkyMode: 0 fisso, 1 sfera, 2 cilindro,
            //           3 cubo, 4 palla di Poincare') -- in GLSL u_mvpMatrix[3][3];
            //   (1,3) = le proporzioni dell'immagine, larghezza/altezza, che il
            //           cilindro usa per non deformarla -- in GLSL [3][1]. 1 per
            //           gli script: non hanno proporzioni proprie.
            // La matrice si scrive SEMPRE, anche a zero: la copia arriva con la
            // mvp della scena, le cui celle possono valere qualunque cosa.
            //
            // Solo la ROTAZIONE di m_view: niente modello (girare l'oggetto non
            // deve trascinare il cielo), niente traslazione (un cielo
            // all'infinito non ha parallasse). E un campo visivo "virtuale" preso
            // da m_cameraFov invece della proiezione vera: in ortogonale i raggi
            // sono paralleli, e ricavando la direzione dalla proiezione ogni pixel
            // guarderebbe nello stesso punto -- sfondo di un colore solo.
            // Vista piatta 2D: si edita la texture a schermo, quindi fisso.
            //
            // IL MONDO GIRATO DALL'AMBIENTE (scene euclidee, richiesta
            // dell'utente 2026-11-24): le rotazioni dell'ambiente girano tutta la
            // scena attorno al centro (m_sceneRotation), oggetti e reticolo, e
            // con loro il cielo, come in H3 (curvedSkyRotation). Il pixel
            // guarda nel mondo girato: la sua direzione si riporta indietro con la
            // rotazione della scena. Prima il cielo euclideo restava fermo, unico
            // pezzo del mondo a non girare. Con la superficie sola la rotazione
            // della scena e' l'identita' (sceneFollowsEnvironment): li' si gira
            // l'oggetto, e il cielo resta.
            const QQuaternion skyTurnBack = curvedSpace() ? QQuaternion() : m_sceneRotation.rotation.conjugated();
            QMatrix4x4 skyRay;
            skyRay.fill(0.0f);
            if (effectiveBackgroundSkyMode() != BgFixed && !m_isFlatView) {
                // In H3 la camera e' m_h3Camera, e il cielo e' il bordo all'infinito
                // del mondo: l'orientamento trasportato nel centro della scena.
                // (In S3 lo sfondo non si dipinge: backgroundTextureDrawable.)
                QMatrix4x4 viewRotInv;
                viewRotInv.rotate(skyTurnBack);
                QMatrix4x4 viewRot = m_view;
                viewRot.setColumn(3, QVector4D(0.0f, 0.0f, 0.0f, 1.0f));
                viewRotInv = viewRotInv * viewRot.transposed();   // rotazione: inversa = trasposta
                if (curvedSpace()) viewRotInv = curvedSkyRotation();
                const float tanHalf = std::tan(effectiveCameraFov() * 0.5f * float(M_PI) / 180.0f);
                QMatrix4x4 eyeFromNdc;                  // pixel (ndc.x, ndc.y, 1) -> raggio in camera
                eyeFromNdc.setToIdentity();
                eyeFromNdc(0, 0) = tanHalf * aspect;
                eyeFromNdc(1, 1) = tanHalf;
                eyeFromNdc(2, 2) = -1.0f;               // la camera guarda verso -Z
                // Il riquadro spostato (setCaptureShift): il pixel guarda dove
                // guarderebbe ndc - spostamento senza la traslazione.
                if (!m_captureShift.isNull()) {
                    eyeFromNdc(0, 2) = -tanHalf * aspect * m_captureShift.x();
                    eyeFromNdc(1, 2) = -tanHalf * m_captureShift.y();
                }
                skyRay = viewRotInv * eyeFromNdc;
                // PANORAMA (panoramaView): la direzione non e' lineare nel
                // pixel, la calcola lo shader (bgBaseUV, panoramaShaderCode), che qui
                // riceve la sola rotazione; la finestra della sfera viaggia in
                // u_cameraPos4D (qui sotto).
                if (panoramaView()) skyRay = viewRotInv;
                // ORTOGONALE IN H3 (vista da fuori): il pixel e' un punto (kx, ky)
                // della palla di Poincare' vista in parallelo (la finestra della
                // proiezione), e il cielo e' l'emisfero di fondo della palla,
                // dietro gli oggetti: (kx, ky, -sqrt(1 - k^2)) nel riferimento
                // della vista, il punto all'infinito che il centro vede in
                // quella direzione. L'emisfero davanti non si dipinge: la palla
                // e' trasparente. Non e' lineare nel pixel: lo calcola lo shader
                // (bgBaseUV, HYPERBOLIC_SKY), che qui riceve la sola rotazione,
                // la mezza altezza in (0,3), le proporzioni della finestra in
                // (2,3) e lo spostamento laterale nella riga 3 (qui sotto).
                // Fuori dalla palla non c'e' niente: colore di fondo.
                if (hyperbolicOutsideView()) {
                    skyRay = viewRotInv;
                    skyRay(0, 3) = curvedOrthoHalfHeight();
                    skyRay(2, 3) = aspect;
                }
                // IL SEMISPAZIO (hyperbolicHalfSpaceView): il cielo e' il
                // pavimento t = 0, il bordo dello spazio. Il raggio parallelo del
                // pixel parte dal piano dello schermo per il centro della finestra
                // (halfSpaceWindow), (A + ex, ., .) con ex, ey il pixel per la
                // mezza altezza, e scende lungo la vista fino al pavimento, che
                // tocca in u = A + ex, v = -(B + ey) / sin a, B = t del centro per
                // cos a: lo shader ne fa la direzione del bordo della palla
                // (halfSpaceBoundaryDirection). Qui la mezza altezza col segno
                // meno in (0,3) (il segnale), A e B nella riga 3 (meno lo
                // spostamento di una cattura) e sin a in (3,2).
                if (hyperbolicHalfSpaceView()) {
                    const HalfSpaceWindow win = halfSpaceWindow();
                    const double a = kHalfSpaceTilt * M_PI / 180.0;
                    skyRay(0, 3) = -float(win.half);
                    skyRay(3, 0) = float(double(win.centre.x()) - m_captureShift.x() * win.half * aspect);
                    skyRay(3, 1) = float(double(win.centre.y()) * std::cos(a) - m_captureShift.y() * win.half);
                    skyRay(3, 2) = float(std::sin(a));
                }
                skyRay(3, 3) = float(effectiveBackgroundSkyMode());
                const bool isImage = !m_bgIsScript && m_backgroundTexture
                                     && m_backgroundTexture->pixelSize().height() > 0;
                skyRay(1, 3) = isImage
                             ? float(m_backgroundTexture->pixelSize().width())
                               / float(m_backgroundTexture->pixelSize().height())
                             : 1.0f;
            }
            // PALLA DI POINCARE': stesse direzioni della sfera, piu' la posizione
            // dell'OSSERVATORE nella palla (raggio 1), nella riga 3 (celle
            // libere, fuori dal mat3 e da [3][1]): in GLSL u_mvpMatrix[0..2][3].
            // La palla e' il mondo dell'ambiente: centro nella sua posizione,
            // raggio la sua scala, e NON gira col suo modello (l'oggetto ruota
            // dentro la palla, il cielo resta, come in Sphere). In una scena gira
            // invece col mondo (skyTurnBack, come le direzioni): l'osservatore
            // nella palla girata. env.model e' gia' quello del frame:
            // prepareObjectUniforms e' girata qui sopra.
            // Camera FUORI dalla palla: si usa il punto speculare dentro
            // (inversione nella sfera, p / |p|^2), continuo attraversando il
            // bordo; da lontano tende al centro, cioe' alla sfera. Il raggio si
            // ferma a kMaxBallRadius: sul bordo la mappa degenera (tutto il cielo
            // in un punto) e lo shader dividerebbe 0 per 0.
            // In H3 la palla e' lo spazio stesso e l'osservatore e' la camera
            // iperbolica: le stesse traslazioni (Moebius) che il test del nucleo
            // confronta con questo shader (hyperbolic-test).
            // Nella vista da fuori l'osservatore e' il centro, e la riga 3 porta
            // invece lo spostamento laterale della camera euclidea.
            if (hyperbolicHalfSpaceView() && !m_isFlatView) {
                // gia' scritta sopra (il pavimento)
            } else if (hyperbolicOutsideView() && !m_isFlatView) {
                // Col riquadro spostato (setCaptureShift) il pixel e' il punto
                // della palla di ndc - spostamento: la finestra si sposta con lui.
                const QVector2D q = curvedOutsideOffset()
                                  - m_captureShift * curvedOrthoHalfHeight() * QVector2D(aspect, 1.0f);
                skyRay(3, 0) = q.x();
                skyRay(3, 1) = q.y();
                skyRay(3, 2) = 0.0f;
            } else if (effectiveBackgroundSkyMode() == BgPoincare && !m_isFlatView) {
                constexpr float kMaxBallRadius = 0.999f;
                const QVector3D eye = m_view.inverted().map(QVector3D());
                const float ballRadius = env.scale > 0.0f ? env.scale : 1.0f;
                QVector3D observer = m_hyperbolic ? hyperbolicCameraInBall()
                                   : skyTurnBack.rotatedVector((eye - env.model.map(QVector3D())) / ballRadius);
                const float r = observer.length();
                if (r > 1.0f) observer /= r * r;
                if (observer.length() > kMaxBallRadius)
                    observer *= kMaxBallRadius / observer.length();
                skyRay(3, 0) = observer.x();
                skyRay(3, 1) = observer.y();
                skyRay(3, 2) = observer.z();
            }
            // MODALITA' FISSA (e vista piatta 2D, che mostra lo sfondo fisso):
            // il 3x3 della direzione non serve, e (0,0) -- in GLSL
            // u_mvpMatrix[0][0] -- porta la LARGHEZZA del dominio della texture
            // sulla vista, alto 1 (bgBaseUV). Un'immagine si stira sulla vista:
            // 1. Uno script ha le proporzioni della vista intera (a dock chiusi,
            // setFullViewAspect), quindi coi dock aperti si stringe come
            // l'immagine. Lo script che disegna con la sua void main() legge
            // v_texCoord da se' e resta com'era.
            // Nelle catture, la parte della vista che entra nell'immagine
            // (captureViewWindow): k in (0,1)/(1,1), lo spostamento in
            // (0,2)/(1,2) -- in GLSL [1][0], [1][1], [2][0], [2][1]. Senza,
            // un'immagine col rapporto diverso dalla vista mostrava lo sfondo
            // intero stirato su di se', e non seguiva il riquadro trascinato.
            if (effectiveBackgroundSkyMode() == BgFixed || m_isFlatView) {
                skyRay(0, 0) = m_bgIsScript ? fullViewTextureWidth() : 1.0f;
                const QVector4D win = captureViewWindow();
                skyRay(0, 1) = win.x();
                skyRay(1, 1) = win.y();
                skyRay(0, 2) = win.z();
                skyRay(1, 2) = win.w();
            }
            memcpy(bgUboData.mvpMatrix, skyRay.constData(), 64);
            // LA FINESTRA DEL PANORAMA per il cielo: in u_cameraPos4D di questa
            // copia, che lo sfondo non usava (la camera 4D e' della superficie;
            // un campo nuovo toccherebbe SceneUBO, vedi sopra): i radianti per
            // unita' NDC in x e in y, e lo spostamento di una cattura
            // (setCaptureShift), che il pixel toglie prima. x > 0 = Panorama.
            // Si scrive SEMPRE: la copia arriva con la camera 4D vera.
            bgUboData.cameraPos4D = QVector4D();
            if (panoramaView() && effectiveBackgroundSkyMode() != BgFixed) {
                const float ky = std::tan(effectiveCameraFov() * 0.5f * float(M_PI) / 180.0f);
                bgUboData.cameraPos4D = QVector4D(ky * aspect, ky, m_captureShift.x(), m_captureShift.y());
            }

            resourceUpdates->updateDynamicBuffer(m_bgUbo, 0, sizeof(UboData), &bgUboData);
        }

        if (!m_bgVboUploaded && m_bgVbo) {
            Vertex quadVertices[6] = {
                { QVector4D(-1.0f, -1.0f, 0.99f, 1.0f), QVector4D(), QVector2D(0.0f, 1.0f) },
                { QVector4D( 1.0f, -1.0f, 0.99f, 1.0f), QVector4D(), QVector2D(1.0f, 1.0f) },
                { QVector4D(-1.0f,  1.0f, 0.99f, 1.0f), QVector4D(), QVector2D(0.0f, 0.0f) },
                { QVector4D(-1.0f,  1.0f, 0.99f, 1.0f), QVector4D(), QVector2D(0.0f, 0.0f) },
                { QVector4D( 1.0f, -1.0f, 0.99f, 1.0f), QVector4D(), QVector2D(1.0f, 1.0f) },
                { QVector4D( 1.0f,  1.0f, 0.99f, 1.0f), QVector4D(), QVector2D(1.0f, 0.0f) }
            };
            resourceUpdates->updateDynamicBuffer(m_bgVbo, 0, sizeof(quadVertices), quadVertices);
            m_bgVboUploaded = true;
        }
    }

    // L'OGGETTO: pipeline e buffer, poi i compute (fuori dal render pass).
    // GLI OGGETTI, seconda parte: pipeline e buffer, poi i compute fuori dal
    // render pass (che possono consumare il batch: se ne apre un altro).
    for (size_t k = 0; k < m_objects.size(); ++k) {
        SurfaceObject &o = *m_objects[k];
        m_uboData = objectUbos[k];
        if (!resourceUpdates) resourceUpdates = rhi()->nextResourceUpdateBatch();
        prepareObjectGeometry(o, resourceUpdates);
        resourceUpdates = runObjectCompute(o, cb, resourceUpdates);
        resourceUpdates = runDriveProbe(o, cb, resourceUpdates);   // gli urti della guida libera
    }

    // IL RETICOLO DELLA SCENA (H3, S3, 4D o R3): cella della camera, istanze e
    // uniform. Solo col reticolo acceso: altrimenti il percorso del fotogramma
    // resta quello di sempre.
    if (sceneLatticeShown() && !m_isFlatView) {
        if (!resourceUpdates) resourceUpdates = rhi()->nextResourceUpdateBatch();
        if (m_hyperbolic) prepareHyperbolicLattice(resourceUpdates, outputSize);
        else if (m_spherical) prepareSphericalLattice(resourceUpdates, outputSize);
        else if (m_scene4D) prepareHyperLattice(resourceUpdates, outputSize);
        else prepareFlatLattice(resourceUpdates, outputSize);
    }

    // DEPTH PEELING: con due o piu' trasparenti gli strati si disegnano
    // PRIMA del main pass (render target propri); il main pass li fonde sopra gli
    // opachi. Altrimenti, o se le risorse non si creano, vale il disegno a due passate.
    bool usePeel = false;
    {
        const std::vector<SurfaceObject *> peelObjs = transparentObjectsOnStage();
        const int layers = peelLayersFor(outputSize);
        if (peelObjs.size() >= 2 && layers > 0)
            usePeel = renderPeelLayers(cb, outputSize, layers, peelObjs, resourceUpdates);
        else if (m_peelLayers > 0) {
            // Non servono piu': decine di byte a pixel, si restituiscono.
            releasePeelResources(false);
            refreshSurfaceBindings();
        }
    }

    // IL VOLUME DELLA SCENA (glwidget_volume.cpp): la griglia del gas, e il
    // main pass nel render target con la profondita' leggibile.
    if (!m_isFlatView) resourceUpdates = runVolumeInsideProbes(cb, resourceUpdates, objectUbos);
    const bool volumePass = !m_isFlatView && renderVolumeGrid(cb, outputSize, resourceUpdates, objectUbos);

    // --- RENDER PASS ---
    QColor clearColor = QColor::fromRgbF(m_bgColor.x(), m_bgColor.y(), m_bgColor.z());
    cb->beginPass(volumePass ? m_vol.rtScene : renderTarget(), clearColor, { 1.0f, 0 }, resourceUpdates);

    if (m_isFlatView) {
        if (m_flatViewTarget == 1 && m_bgPipeline && m_bgVbo) {
            cb->setGraphicsPipeline(m_bgPipeline);
            cb->setViewport(QRhiViewport(0, 0, outputSize.width(), outputSize.height()));
            cb->setShaderResources(m_bgBindings);
            const QRhiCommandBuffer::VertexInput vbufBinding(m_bgVbo, 0);
            cb->setVertexInput(0, 1, &vbufBinding);
            cb->draw(6);
        } else {
            // La vista 2D edita la texture dell'oggetto selezionato.
            drawFlatObject(*m_obj, cb, outputSize);
        }
    } else {
        // IN S3 LO SFONDO A TEXTURE NON SI DIPINGE (backgroundTextureDrawable):
        // da dentro non c'e' un infinito, ogni raggio torna alla camera e si
        // perde nella nebbia (surface.frag, sphericalFog), che ha il colore di
        // fondo, quello del clear qui sopra; la stereografica copre tutto lo
        // spazio, e la carta ortogonale resta vuota come la vista da fuori di H3.
        if (m_useBackgroundTexture && backgroundTextureDrawable()) {
            if (!m_bgPipeline) rebuildBackgroundShader(!m_bgIsScript, m_bgScriptCode);
            if (m_bgPipeline && m_bgVbo) {
                cb->setGraphicsPipeline(m_bgPipeline);
                cb->setViewport(QRhiViewport(0, 0, outputSize.width(), outputSize.height()));
                cb->setShaderResources(m_bgBindings);
                const QRhiCommandBuffer::VertexInput vbufBinding(m_bgVbo, 0);
                cb->setVertexInput(0, 1, &vbufBinding);
                cb->draw(6);
            }
        }

        // Prima gli opachi di tutti gli oggetti (scrivono la profondita'),
        // poi i trasparenti dal piu' lontano al piu' vicino (centro
        // dell'oggetto in vista: due oggetti compenetrati restano
        // approssimati), infine le linee, che non devono nascondere i
        // trasparenti. Con un oggetto solo e' l'ordine di sempre.
        // Solo gli oggetti IN SCENA (finestre della timeline).
        for (const auto &obj : m_objects)
            if (isOnStage(*obj)) drawObject(*obj, cb, outputSize, DrawPhase::Opaque);
        // Il reticolo della scena, dopo gli opachi: scrive la profondita' come loro,
        // e i tubi lontani, allargati e trasparenti, si fondono su cio' che
        // hanno dietro (gli oggetti compresi) invece di bucarlo.
        drawSceneLattice(cb, outputSize);
        // Il gas sopra cio' che e' opaco; poi il passo riprende per il resto.
        if (volumePass) composeVolume(cb, outputSize);
        std::vector<SurfaceObject *> byDepth;
        for (const auto &obj : m_objects)
            if (isOnStage(*obj)) byDepth.push_back(obj.get());
        if (byDepth.size() > 1) {
            auto depthOf = [this](const SurfaceObject *s) { return (m_view * s->model).map(QVector3D()).z(); };
            std::stable_sort(byDepth.begin(), byDepth.end(),
                             [&](const SurfaceObject *a, const SurfaceObject *b) { return depthOf(a) < depthOf(b); });
        }
        // Un solo trasparente: tutto in una volta, com'era. Due o piu': due
        // passate su tutti (facce posteriori, poi anteriori), ciascuna dal piu'
        // lontano al piu' vicino.
        int transparentCount = 0;
        for (const SurfaceObject *obj : byDepth)
            if (hasTransparentPart(*obj)) ++transparentCount;
        if (usePeel) {
            drawPeelComposite(cb, outputSize);
        } else if (transparentCount >= 2) {
            // Dal piu' lontano al piu' vicino, ma per la SUPERFICIE e non per il
            // centro: nelle facce posteriori conta la piu' lontana dell'oggetto,
            // nelle anteriori la piu' vicina. Due solidi con lo stesso centro (o
            // quasi) si ordinano cosi' per grandezza: la faccia anteriore del
            // piccolo sta dietro quella del grande, la posteriore davanti.
            struct Ext { SurfaceObject *obj; float front, back; };
            std::vector<Ext> ext;
            for (SurfaceObject *obj : byDepth) {
                Ext e{obj, 0.0f, 0.0f};
                objectDepthExtent(*obj, e.front, e.back);
                ext.push_back(e);
            }
            std::stable_sort(ext.begin(), ext.end(), [](const Ext &a, const Ext &b) { return a.back < b.back; });
            for (const Ext &e : ext) drawObject(*e.obj, cb, outputSize, DrawPhase::TransparentBack);
            std::stable_sort(ext.begin(), ext.end(), [](const Ext &a, const Ext &b) { return a.front < b.front; });
            for (const Ext &e : ext) drawObject(*e.obj, cb, outputSize, DrawPhase::TransparentFront);
        } else {
            for (SurfaceObject *obj : byDepth) drawObject(*obj, cb, outputSize, DrawPhase::Transparent);
        }
        // Le strisce del wireframe (catture): la profondita' di tutte, poi il colore.
        if (m_captureLineWidth > 1)
            for (const auto &obj : m_objects)
                if (isOnStage(*obj)) drawObject(*obj, cb, outputSize, DrawPhase::LinesDepth);
        for (const auto &obj : m_objects)
            if (isOnStage(*obj)) drawObject(*obj, cb, outputSize, DrawPhase::Lines);
    }

    cb->endPass();
}

void GLWidget::releaseResources()
{
    releasePeelResources(true);
    releaseVolumeResources();
    releaseSceneLattice();
    for (const auto &obj : m_objects) releaseObjectResources(*obj);
    for (RetiredObject &r : m_retiredObjects) {
        releaseObjectResources(*r.obj);
        delete r.obj->borderProbeTimer;
    }
    m_retiredObjects.clear();
    if (m_dummyTexture) {
        m_dummyTexture->destroy();
        delete m_dummyTexture;
        m_dummyTexture = nullptr;
    }
    if (m_sampler) {
        m_sampler->destroy();
        delete m_sampler;
        m_sampler = nullptr;
    }
    if (m_bgVbo) {
        delete m_bgVbo;
        m_bgVbo = nullptr;
    }
    if (m_bgPipeline) {
        delete m_bgPipeline;
        m_bgPipeline = nullptr;
    }
    if (m_bgBindings) {
        delete m_bgBindings;
        m_bgBindings = nullptr;
    }
    if (m_backgroundTexture) {
        m_backgroundTexture->destroy();
        delete m_backgroundTexture;
        m_backgroundTexture = nullptr;
    }
    if (m_bgUbo) {
        delete m_bgUbo;
        m_bgUbo = nullptr;
    }
}

// Le risorse GPU di UN oggetto (vedi initObjectResources).
void GLWidget::releaseObjectResources(SurfaceObject &o)
{
    releaseTubeFramePipeline(o);
    releaseSharedEdgePipeline(o);
    releaseDriveProbe(o);
    releaseObjectVolume(o);
    releaseVolumeInside(o);
    if (o.sharedEdgeTex) {
        o.sharedEdgeTex->destroy();
        delete o.sharedEdgeTex;
        o.sharedEdgeTex = nullptr;
    }
    if (o.sharedEdgeSampler) {
        o.sharedEdgeSampler->destroy();
        delete o.sharedEdgeSampler;
        o.sharedEdgeSampler = nullptr;
    }
    if (o.sharedEdgeParts) {
        o.sharedEdgeParts->destroy();
        delete o.sharedEdgeParts;
        o.sharedEdgeParts = nullptr;
    }
    if (o.sharedEdgeSamples) {
        o.sharedEdgeSamples->destroy();
        delete o.sharedEdgeSamples;
        o.sharedEdgeSamples = nullptr;
    }
    if (o.sharedEdgeRaw) {
        o.sharedEdgeRaw->destroy();
        delete o.sharedEdgeRaw;
        o.sharedEdgeRaw = nullptr;
    }
    if (o.sharedEdgeTiles) {
        o.sharedEdgeTiles->destroy();
        delete o.sharedEdgeTiles;
        o.sharedEdgeTiles = nullptr;
    }
    o.sharedEdgeTable.clear();
    o.sharedEdgeSourceDirty = !o.sharedEdgeSource.isEmpty();
    if (o.tubeFrameTex) {
        o.tubeFrameTex->destroy();
        delete o.tubeFrameTex;
        o.tubeFrameTex = nullptr;
    }
    if (o.tubeFrameSampler) {
        o.tubeFrameSampler->destroy();
        delete o.tubeFrameSampler;
        o.tubeFrameSampler = nullptr;
    }
    if (o.tubeFrameWork) {
        o.tubeFrameWork->destroy();
        delete o.tubeFrameWork;
        o.tubeFrameWork = nullptr;
    }
    if (o.borderEdgeTex) {
        o.borderEdgeTex->destroy();
        delete o.borderEdgeTex;
        o.borderEdgeTex = nullptr;
    }
    if (o.borderEdgeSampler) {
        o.borderEdgeSampler->destroy();
        delete o.borderEdgeSampler;
        o.borderEdgeSampler = nullptr;
    }
    if (o.bindings) {
        delete o.bindings;
        o.bindings = nullptr;
    }
    if (o.bindingsDyn) {
        delete o.bindingsDyn;
        o.bindingsDyn = nullptr;
        o.bindingsDynTexture = nullptr;
    }
    if (o.ubo) {
        delete o.ubo;
        o.ubo = nullptr;
        o.uboBlockCapacity = 0;
    }
    if (o.vbo) {
        delete o.vbo;
        o.vbo = nullptr;
    }
    if (o.ibo) {
        delete o.ibo;
        o.ibo = nullptr;
    }
    if (o.wireframeIbo) {
        delete o.wireframeIbo;
        o.wireframeIbo = nullptr;
    }
    if (o.borderVbo) {
        delete o.borderVbo;
        o.borderVbo = nullptr;
    }
    if (o.borderIbo) {
        delete o.borderIbo;
        o.borderIbo = nullptr;
    }
    if (o.borderWireIbo) {
        delete o.borderWireIbo;
        o.borderWireIbo = nullptr;
    }
    o.borderUploaded = false;
    if (o.wireframePipeline) {
        delete o.wireframePipeline;
        o.wireframePipeline = nullptr;
    }
    if (o.wireQuadPipeline) {
        delete o.wireQuadPipeline;
        o.wireQuadPipeline = nullptr;
    }
    delete o.wireQuadDepthPipeline;
    o.wireQuadDepthPipeline = nullptr;
    if (o.wireQuadVbo) {
        delete o.wireQuadVbo;
        o.wireQuadVbo = nullptr;
    }
    o.wireQuadSerial = -1;
    if (o.surfaceTexture) {
        o.surfaceTexture->destroy();
        delete o.surfaceTexture;
        o.surfaceTexture = nullptr;
    }
    releasePartImages(o);
    if (o.pipelineOpaque) {
        delete o.pipelineOpaque;
        o.pipelineOpaque = nullptr;
    }
    if (o.pipelineTranspBack) {
        delete o.pipelineTranspBack;
        o.pipelineTranspBack = nullptr;
    }
    if (o.pipelineTranspFront) {
        delete o.pipelineTranspFront;
        o.pipelineTranspFront = nullptr;
    }
    if (o.pipelinePeel) {
        delete o.pipelinePeel;
        o.pipelinePeel = nullptr;
    }
    if (o.borderPipelineOpaque) {
        delete o.borderPipelineOpaque;
        o.borderPipelineOpaque = nullptr;
    }
    if (o.borderPipelineWire) {
        delete o.borderPipelineWire;
        o.borderPipelineWire = nullptr;
    }
    if (o.pipelineImplicit) {
        delete o.pipelineImplicit;
        o.pipelineImplicit = nullptr;
    }
    if (o.pipelineImplicitSeeThrough) {
        delete o.pipelineImplicitSeeThrough;
        o.pipelineImplicitSeeThrough = nullptr;
    }
    delete o.pipelineSplitFront;
    o.pipelineSplitFront = nullptr;
    delete o.pipelineSplitRest;
    o.pipelineSplitRest = nullptr;
    if (o.bindingsImplicit) {
        delete o.bindingsImplicit;
        o.bindingsImplicit = nullptr;
    }
}

void GLWidget::mousePressEvent(QMouseEvent *event) {
    m_inputHandler->handleMousePress(event);
}

void GLWidget::mouseMoveEvent(QMouseEvent *event) {
    m_inputHandler->handleMouseMove(event);
}

void GLWidget::wheelEvent(QWheelEvent *event)
{
    const bool zoomed = m_inputHandler && m_inputHandler->handleWheel(event);

    event->accept();

    // Zoom col mouse: e' l'utente che cambia la vista. Solo se lo zoom e'
    // avvenuto davvero: prima il segnale partiva per QUALUNQUE evento di
    // rotellina, e il trackpad ne manda anche a delta verticale nullo (scroll
    // orizzontale, fine del gesto) -- passarci sopra col puntatore sporcava la
    // scena senza toccarla, e alla chiusura del preset usciva "vuoi salvare?".
    // Idem durante un path, dove lo zoom 3D e' bloccato.
    if (zoomed) emit userMovedView();

    update();
}

bool GLWidget::event(QEvent *e)
{
    // INIZIO DI UN TOCCO: lo si segnala PRIMA di handleTouch, che consuma
    // l'evento e ritorna true -- da li' in poi nessun evento di mouse viene
    // sintetizzato, quindi su iOS un eventFilter non vedrebbe mai il tocco.
    // Chi ascolta decide se il punto lo riguarda (vedi il messaggio in
    // sovrimpressione in MainWindow); il gesto prosegue comunque normalmente,
    // cosi' rotazione e pinch restano quelli di sempre.
    if (e->type() == QEvent::TouchBegin) {
        auto *te = static_cast<QTouchEvent *>(e);
        if (!te->points().isEmpty())
            emit scenePressedAt(te->points().first().position().toPoint());
    }

    if (m_inputHandler && m_inputHandler->handleTouch(e)) {
        // Touch: e' l'utente che cambia la vista, esattamente come la rotellina
        // e il trascinamento col mouse qui sopra. Il tocco non ha un "release"
        // da cui dedurlo (il pinch non ne ha affatto), quindi e' l'handler a
        // dire se la vista si e' davvero mossa -- il tap secco e il tocco sotto
        // la deadzone non contano. Senza questo, su mobile ne' la rotazione ne'
        // lo zoom sporcavano la scena: nessun avviso "vuoi salvare?".
        if (m_inputHandler->takeTouchMovedView()) emit userMovedView();
        return true;
    }

    // Usiamo QRhiWidget invece di QOpenGLWidget
    return QRhiWidget::event(e);
}

void GLWidget::setGamepad(Gamepad *pad)
{
    if (m_gamepad) disconnect(m_gamepad, nullptr, this, nullptr);
    m_gamepad = pad;
    if (pad) connect(pad, &Gamepad::stepped, this, &GLWidget::applyGamepadStep);
}

void GLWidget::applyGamepadStep(float dt)
{
    // Durante il REC il pad non gira la vista, ma la guida libera si pilota.
    if (!m_gamepad || !m_inputHandler || (m_isRecording && !driveActive()) || QApplication::activeModalWidget()) return;
    // Come il tocco: il passo che ha mosso la vista lo dice subito (scena da salvare).
    if (m_inputHandler->handleGamepad(m_gamepad->state(), dt)) emit userMovedView();
}

void GLWidget::mouseReleaseEvent(QMouseEvent *event) {
    if (m_inputHandler) {
        m_inputHandler->handleMouseRelease(event);
    }

    // Trascinamento vero (non un clic secco, non un release orfano): l'utente
    // ha ruotato/spostato la vista a mano in un gesto iniziato qui.
    if (m_inputHandler && m_inputHandler->takeMouseMovedView()) emit userMovedView();

    // Usiamo QRhiWidget invece di QOpenGLWidget
    return QRhiWidget::mouseReleaseEvent(event);
}

void GLWidget::keyPressEvent(QKeyEvent *event)
{
    if (m_inputHandler && m_inputHandler->handleKey(event, true)) {
        event->accept();
        return;
    }
    QRhiWidget::keyPressEvent(event);
}

void GLWidget::keyReleaseEvent(QKeyEvent *event)
{
    if (m_inputHandler && m_inputHandler->handleKey(event, false)) {
        event->accept();
        return;
    }
    QRhiWidget::keyReleaseEvent(event);
}

void GLWidget::focusOutEvent(QFocusEvent *event)
{
    if (m_driveControls) m_driveControls->releaseAll();
    QRhiWidget::focusOutEvent(event);
}


//===========================================================
// PUBLIC SLOTS
//===========================================================

void GLWidget::rebuildBackgroundShader(bool isTextureMode, const QString &customCode) {
    if (!m_bgVbo) initBackgroundShader();

    if (m_bgPipeline) {
        delete m_bgPipeline;
        m_bgPipeline = nullptr;
    }

    m_bgPipeline = rhi()->newGraphicsPipeline();
    m_bgPipeline->setTopology(QRhiGraphicsPipeline::Triangles);

    QRhiVertexInputLayout inputLayout;
    inputLayout.setBindings({ { sizeof(Vertex) } });
    inputLayout.setAttributes({
        { 0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, position) },
        { 0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, normal) },
        { 0, 2, QRhiVertexInputAttribute::Float2, offsetof(Vertex, texCoord) }
    });
    m_bgPipeline->setVertexInputLayout(inputLayout);

    QString header = "#version 450\n";

    QString vsSource = header +
                       "layout(location=0) in vec3 position;\n"
                       "layout(location=1) in vec4 normal;\n"
                       "layout(location=2) in vec2 texCoord;\n"
                       "layout(location=0) out vec2 v_texCoord;\n"
                       "void main() {\n"
                       "  v_texCoord = vec2(texCoord.x, 1.0 - texCoord.y);\n"
                       "  gl_Position = vec4(position.xy, 0.999, 1.0);\n"
                       "}\n";


    QString fsSource = createBackgroundFragmentShader(isTextureMode, customCode);

    QShader vs = bakeShader(vsSource.toUtf8(), QShader::VertexStage);
    QShader fs = bakeShader(fsSource.toUtf8(), QShader::FragmentStage);

    m_bgPipeline->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
    m_bgPipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    m_bgPipeline->setSampleCount(renderTarget()->sampleCount());
    m_bgPipeline->setDepthTest(false);
    m_bgPipeline->setDepthWrite(false);
    m_bgPipeline->setCullMode(QRhiGraphicsPipeline::None);

    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    m_bgPipeline->setTargetBlends({ blend });
    m_bgPipeline->setShaderResourceBindings(m_bgBindings);
    m_bgPipeline->create();
}

// ==========================================================
// PRIVATE SLOTS
// ==========================================================

void GLWidget::updateRotation() {
    // Clock esterno attivo (registrazione): il tick live e' un no-op, ad
    // avanzare le rotazioni e' il loop del recorder (advanceRotationsBy col
    // dt virtuale del frame). Il timer resta attivo apposta: e' lo STATO.
    if (m_externalClockActive) return;

    advanceRotationsBy(kRotationTickMs / 1000.0f);

    // NB: la rotazione 4D NON cambia i dati CPU della mesh: la rotazione XW/YW/ZW
    // e la proiezione 4D->3D avvengono nel VERTEX SHADER leggendo omega/phi/psi
    // dall'UBO, che render() ricarica a OGNI frame (updateDynamicBuffer(ubo)).
    // Settare meshNeedsUpdate qui forzava un re-upload INTEGRALE di VBO+IBO a ogni
    // frame con dati IDENTICI: spreco puro che su iOS/Metal (memoria stretta +
    // watchdog jetsam) accumula buffer transitori e fa killare l'app dopo qualche
    // decina di secondi, specie su superfici dense (steps alti) in wireframe.
    // Basta l'update() qui sotto: ridisegna col nuovo omega senza toccare la mesh.

    emit rotationChanged();
    update();
}

void GLWidget::captureEnvironmentRotationBase()
{
    if (m_objects.empty()) return;
    const SurfaceObject &env = *m_objects.front();
    m_envRotationBase.valid = true;
    m_envRotationBase.rotation = env.rotationQuat;
    m_envRotationBase.omega = env.omega;
    m_envRotationBase.phi = env.phi;
    m_envRotationBase.psi = env.psi;
    m_envRotationBase.scene = m_sceneRotation;
    m_envRotationBase.time = m_sceneTime;
    m_envRotationEndT = m_sceneTime;
}

bool GLWidget::environmentRotationBaseStale() const
{
    return !m_envRotationBase.valid || m_sceneTime <= 0.0f
           || std::abs(m_sceneTime - m_envRotationEndT) > 1e-3f;
}

void GLWidget::seekEnvironmentRotations(float target)
{
    if (m_objects.empty()) return;
    target = std::max(0.0f, target);
    SurfaceObject &env = *m_objects.front();
    if (target < m_sceneTime) {
        // Indietro: la posa di base (quella da cui le rotazioni sono partite). Sotto
        // il suo T il tempo era di un altro moto (il path) e l'ambiente non
        // ruotava: la posa e' la stessa, e la base scende al T voluto, come se le
        // rotazioni fossero partite da li'.
        if (environmentRotationBaseStale()) return;
        env.rotationQuat = m_envRotationBase.rotation;
        env.omega = m_envRotationBase.omega;
        env.phi = m_envRotationBase.phi;
        env.psi = m_envRotationBase.psi;
        m_sceneRotation = m_envRotationBase.scene;
        m_envRotationBase.time = std::min(m_envRotationBase.time, target);
        m_sceneTime = m_envRotationBase.time;
    } else if (environmentRotationBaseStale()) {
        captureEnvironmentRotationBase();
    }
    // Un tick alla volta (come dal vivo), poi il resto: l'arrivo non dipende
    // dalla partenza. I segnali di rotazione si danno una volta sola.
    const float tick = kRotationTickMs / 1000.0f;
    float remaining = target - m_sceneTime;
    {
        const QSignalBlocker block(this);
        for (; remaining >= tick; remaining -= tick) advanceRotationsBy(tick, true);
        if (remaining > 1e-4f) advanceRotationsBy(remaining, true);
    }
    m_sceneTime = target;   // esatto, senza gli arrotondamenti dei tick
    m_envRotationEndT = target;
    emit rotationChanged();
    update();
}

void GLWidget::advanceRotationsBy(float dtSeconds, bool seekEnvironment) {
    // L'unita' di avanzamento e' il tick live di rotationTimer: le velocita'
    // dei dock sono tarate su quello. Convertire dtSeconds in tick
    // equivalenti garantisce che il recorder, passando il dt del suo frame
    // virtuale (1/fps), avanzi esattamente alla velocita' vista a schermo.
    float ticks = dtSeconds / (kRotationTickMs / 1000.0f);

    float speedMult3D = 2.0f * ticks;
    float speedMult4D = 0.05f * ticks;

    // Ogni oggetto col suo GO, alle sue velocita'; fuori dalla sua finestra
    // della timeline resta fermo.
    for (const auto &obj : m_objects) {
        SurfaceObject &o = *obj;
        if (seekEnvironment) {
            if (!isEnvironment(o)) continue;
        } else if (!o.rotating || !isOnStage(o)) {
            continue;
        }
        // Il GO dell'AMBIENTE e' il moto della camera quando il path e' fermo
        // (i due si escludono): T corre con lui, come col path. Da T = 0 si
        // ricorda la posa, per il cursore T.
        if (isEnvironment(o)) {
            if (!seekEnvironment && environmentRotationBaseStale()) captureEnvironmentRotationBase();
            advanceSceneTime(dtSeconds);
            if (!seekEnvironment) m_envRotationEndT = m_sceneTime;
        }

        float dPrec = o.precessionSpeed * speedMult3D;
        float dNut  = o.nutationSpeed   * speedMult3D;
        float dSpin = o.spinSpeed       * speedMult3D;

        if (std::abs(dPrec) > 0.0001f || std::abs(dNut) > 0.0001f || std::abs(dSpin) > 0.0001f) {
            addObjectRotation(o, dPrec, dNut, dSpin);
        }

        // ------------- Rotazioni 4D -----------
        const float dOmega = o.omegaSpeed * speedMult4D;
        const float dPhi   = o.phiSpeed   * speedMult4D;
        const float dPsi   = o.psiSpeed   * speedMult4D;
        o.omega += dOmega;
        o.phi   += dPhi;
        o.psi   += dPsi;
        // Il GO dell'ambiente gira tutta la scena (sceneRotation).
        if (sceneFollowsEnvironment(o)) m_sceneRotation.angles4D += QVector3D(dOmega, dPhi, dPsi);
    }
}


// ==========================================================
// ENGINE MODES
// ==========================================================

void GLWidget::setEngineMode(EngineMode mode)
{
    if (m_obj->engineMode == mode) return;

    // IN UNA SCENA la camera e la vista 2D sono della scena: il "banco di
    // lavoro" per modalita' qui sotto e' della superficie sola. Un oggetto in
    // ray marching caricato in una scena (Add to Scene, apertura di una scena)
    // portava la camera della scena a quella vuota della modalita' RM, (0, 0,
    // 4): la posa d'apertura nasceva li' e il RESET la "ingrandiva"
    // (segnalato dall'utente, 2026-10-21). Si cambia solo la modalita'.
    if (m_objects.size() > 1) {
        m_obj->engineMode = mode;
        update();
        return;
    }

    // 1. SALVA lo stato del "Banco di Lavoro" nello slot che stiamo abbandonando
    int oldIndex = (m_obj->engineMode == ModeParametric) ? 0 : 1;
    m_viewStates[oldIndex].cameraPos    = m_cameraPos;
    m_viewStates[oldIndex].cameraYaw    = m_cameraYaw;
    m_viewStates[oldIndex].cameraPitch  = m_cameraPitch;
    m_viewStates[oldIndex].cameraRoll   = m_cameraRoll;
    m_viewStates[oldIndex].rotationQuat = m_obj->rotationQuat;
    m_viewStates[oldIndex].flatZoom     = m_flatZoom;
    m_viewStates[oldIndex].flatPan      = m_flatPan;
    m_viewStates[oldIndex].flatRotation = m_flatRotation;
    m_viewStates[oldIndex].globalTexZoom     = m_obj->globalTexZoom;
    m_viewStates[oldIndex].globalTexPan      = m_obj->globalTexPan;
    m_viewStates[oldIndex].globalTexRotation = m_obj->globalTexRotation;

    // 2. Cambia la modalità attiva
    m_obj->engineMode = mode;

    // 3. RIPRISTINA i dati nel "Banco di Lavoro" dallo slot in cui stiamo entrando
    int newIndex = (m_obj->engineMode == ModeParametric) ? 0 : 1;
    m_cameraPos    = m_viewStates[newIndex].cameraPos;
    m_cameraYaw    = m_viewStates[newIndex].cameraYaw;
    m_cameraPitch  = m_viewStates[newIndex].cameraPitch;
    m_cameraRoll   = m_viewStates[newIndex].cameraRoll;
    m_obj->rotationQuat = m_viewStates[newIndex].rotationQuat;
    m_flatZoom     = m_viewStates[newIndex].flatZoom;
    m_flatPan      = m_viewStates[newIndex].flatPan;
    m_flatRotation = m_viewStates[newIndex].flatRotation;
    m_obj->globalTexZoom     = m_viewStates[newIndex].globalTexZoom;
    m_obj->globalTexPan      = m_viewStates[newIndex].globalTexPan;
    m_obj->globalTexRotation = m_viewStates[newIndex].globalTexRotation;

    update();
}


// ==========================================================
// EQUATIONS & MATHEMATICS
// ==========================================================

bool GLWidget::setParametricEquations(const QString &xEq, const QString &yEq,
                                      const QString &zEq, const QString &wEq)
{
    m_obj->isCustomMesh = false;
    QString oldX = m_obj->eqX, oldY = m_obj->eqY, oldZ = m_obj->eqZ, oldW = m_obj->eqW;

    // Le equazioni sostituiscono un eventuale tubo: la prova si fa senza.
    const bool oldTube = m_obj->engine->isTubeModeActive();
    m_obj->engine->setTubeMode(false);

    // 1. DRY RUN del vertex con le NUOVE equazioni prima di toccare lo stato
    QString vsSource = createVertexShaderSource(*m_obj, xEq, yEq, zEq, wEq);
    QShaderBaker baker;
    baker.setSourceString(vsSource.toUtf8(), QShader::VertexStage);
    baker.setGeneratedShaderVariants({QShader::StandardShader});
    baker.setGeneratedShaders({ {QShader::SpirvShader, QShaderVersion(100)} });
    QShader shader = baker.bake();
    if (!shader.isValid()) {
        m_lastCompilationError = "VERTEX (parametric): " + baker.errorMessage();
        m_obj->engine->setTubeMode(oldTube);
        return false;  // Non tocchiamo nulla, l'UI riceve false e mostra il popup
    }

    // 2. Solo ora applichiamo
    m_obj->eqX = xEq; m_obj->eqY = yEq; m_obj->eqZ = zEq; m_obj->eqW = wEq;
    m_obj->engine->setEquations(xEq, yEq, zEq, wEq);
    rebuildShader();
    m_obj->meshNeedsUpdate = true;
    update();
    return true;
}

// Gli offset di UboData devono combaciare col blocco SceneUBO degli shader
// (verificati con qsb --dump, vedi CLAUDE.md): un campo spostato qui non da'
// errori su desktop e su Adreno fa fallire tutte le pipeline.
static_assert(offsetof(UboData, u_min) == 372, "UboData: u_min fuori posto");
static_assert(offsetof(UboData, z_max) == 416, "UboData: z_max fuori posto");
static_assert(offsetof(UboData, u_meshIndex) == 420, "UboData: u_meshIndex fuori posto");
static_assert(offsetof(UboData, u_noImage) == 424, "UboData: u_noImage fuori posto");
static_assert(offsetof(UboData, u_marcherMode) == 436, "UboData: u_marcherMode fuori posto");
static_assert(offsetof(UboData, u_tubeRadius) == 440, "UboData: u_tubeRadius fuori posto");
static_assert(offsetof(UboData, u_borderRadius) == 444, "UboData: u_borderRadius fuori posto");
static_assert(offsetof(UboData, u_isBorder) == 448, "UboData: u_isBorder fuori posto");
static_assert(offsetof(UboData, u_tubeRefX) == 452, "UboData: u_tubeRefX fuori posto");
static_assert(offsetof(UboData, u_tubeRefZ) == 460, "UboData: u_tubeRefZ fuori posto");
static_assert(offsetof(UboData, u_meshCount) == 464, "UboData: u_meshCount fuori posto");
static_assert(offsetof(UboData, u_tubeRings) == 468, "UboData: u_tubeRings fuori posto");
static_assert(offsetof(UboData, u_tubeFramesOn) == 472, "UboData: u_tubeFramesOn fuori posto");
static_assert(offsetof(UboData, u_tubeFrameBlend) == 476, "UboData: u_tubeFrameBlend fuori posto");
static_assert(offsetof(UboData, u_sharedEdgesOn) == 480, "UboData: u_sharedEdgesOn fuori posto");
static_assert(offsetof(UboData, u_globalTexture) == 484, "UboData: u_globalTexture fuori posto");
static_assert(offsetof(UboData, u_wireHalfWidth) == 488, "UboData: u_wireHalfWidth fuori posto");
static_assert(offsetof(UboData, u_captureVerticalScale) == 500, "UboData: u_captureVerticalScale fuori posto");
static_assert(offsetof(UboData, u_rayNear) == 504, "UboData: u_rayNear fuori posto");
static_assert(offsetof(UboData, u_lightStyle) == 508, "UboData: u_lightStyle fuori posto");
static_assert(offsetof(UboData, u_fog) == 512, "UboData: u_fog fuori posto");
static_assert(sizeof(UboData) == 528, "UboData: dopo u_globalTexture, i tre campi del wireframe, la fascia della cattura, il near del ray marching, la luce dell'oggetto e la nebbia di S3 il blocco e' di 528 byte");
static_assert(sizeof(UboData) % 16 == 0, "UboData: dimensione non multipla di 16 (std140)");

bool GLWidget::setTubeCurve(const QString &xEq, const QString &yEq, const QString &zEq, const QString &wEq,
                            const std::vector<SurfaceEngine::TubeCopy> &copies)
{
    return applyTubeSource([&] { m_obj->engine->setTubeCurve(xEq, yEq, zEq, wEq); }, copies);
}

bool GLWidget::setTubeScript(const QString &glslBody, const std::vector<SurfaceEngine::TubeCopy> &copies)
{
    return applyTubeSource([&] { m_obj->engine->setTubeScriptBody(glslBody); }, copies);
}

bool GLWidget::applyTubeSource(const std::function<void()> &setCurve,
                               const std::vector<SurfaceEngine::TubeCopy> &copies)
{
    m_obj->isCustomMesh = false;
    // Stato di prima, per tornarci se la prova fallisce.
    const bool oldTube = m_obj->engine->isTubeModeActive();
    const bool oldScript = m_obj->engine->isScriptModeActive();
    const QString oldX = m_obj->engine->tubeX(), oldY = m_obj->engine->tubeY(), oldZ = m_obj->engine->tubeZ(), oldP = m_obj->engine->tubeP();
    const QString oldBody = m_obj->engine->tubeScriptBody();
    const std::vector<SurfaceEngine::TubeCopy> oldCopies = m_obj->engine->tubeCopies();

    setCurve();
    m_obj->engine->setTubeCopies(copies);
    m_obj->engine->setTubeMode(true);
    m_obj->engine->setScriptMode(false);

    // DRY RUN del vertex, come setParametricEquations.
    QString vsSource = createVertexShaderSource(*m_obj, "0", "0", "0", "0");
    QShaderBaker baker;
    baker.setSourceString(vsSource.toUtf8(), QShader::VertexStage);
    baker.setGeneratedShaderVariants({QShader::StandardShader});
    baker.setGeneratedShaders({ {QShader::SpirvShader, QShaderVersion(100)} });
    QShader shader = baker.bake();
    if (!shader.isValid()) {
        m_lastCompilationError = "VERTEX (tube): " + baker.errorMessage();
        if (!oldBody.isEmpty()) m_obj->engine->setTubeScriptBody(oldBody);
        else m_obj->engine->setTubeCurve(oldX, oldY, oldZ, oldP);
        m_obj->engine->setTubeCopies(oldCopies);
        m_obj->engine->setTubeMode(oldTube);
        m_obj->engine->setScriptMode(oldScript);
        return false;
    }

    rebuildShader();
    m_obj->meshNeedsUpdate = true;
    update();
    return true;
}

void GLWidget::setTubeCopies(const std::vector<SurfaceEngine::TubeCopy> &copies)
{
    m_obj->engine->setTubeCopies(copies);
    // La chiusura in u e' delle parti: si rigenerano.
    m_obj->meshNeedsUpdate = true;
    update();
}

QString GLWidget::tubeCurveFunction(const QString &xEq, const QString &yEq, const QString &zEq,
                                    const QString &wEq, const QString &scriptBody)
{
    QString body;
    if (!scriptBody.trimmed().isEmpty()) {
        // SCRIPT: come quelli della superficie, interi in float e variabili di
        // supporto (costanti, t, mesh) iniettate se lo script non le dichiara.
        QString code = scriptBody;
        static const QRegularExpression regInt("(?<=[^a-zA-Z0-9_.]|^)([0-9]+)(?=[^a-zA-Z0-9_.]|$)");
        code.replace(regInt, "\\1.0");
        body = generateGlslHelperVars(code) + code;
    } else {
        // EQUAZIONI: come quelle della superficie (traduzione, vuoto = 0).
        auto eq = [](const QString &s) {
            const QString translated = GlslTranslator::translateEquation(s);
            if (translated.trimmed().isEmpty()) return QString("0.0");
            return "float(" + translated + ")";
        };
        body = "    float A = ubuf.u_mathParams.x;\n"
               "    float B = ubuf.u_mathParams.y;\n"
               "    float C = ubuf.u_mathParams.z;\n"
               "    float D = ubuf.u_mathParams2.x;\n"
               "    float E = ubuf.u_mathParams2.y;\n"
               "    float F = ubuf.u_mathParams2.z;\n"
               "    float s = ubuf.u_mathParams.w;\n"
               "    float t = ubuf.u_time;\n"
               "    float mesh = ubuf.u_meshIndex;\n"
               "    float meshes = ubuf.u_meshCount;\n"
               "    return vec4(" + eq(xEq) + ", " + eq(yEq) + ", " + eq(zEq) + ", " + eq(wEq) + ");\n";
    }
    return "vec4 tubeCurve(float u, float v, float w) {\n" + body + "\n}\n";
}

void GLWidget::useImplicit3DBranch()
{
    if (!m_obj->implicitUsesCrossSection) return;
    m_obj->implicitUsesCrossSection = false;
    // Lo shader implicito va rifatto: includeva la rotazione della sezione.
    if (m_obj->engineMode == ModeImplicit) rebuildShader();
}

void GLWidget::setImplicitEquation(const QString &eqF)
{
    // L'equazione qui e' quella del sotto-tab 3D (3 variabili): impostarla
    // significa che il ramo attivo torna a essere il 3D. Senza questa riga
    // implicitUsesCrossSection restava APPICCICATO a true dopo una visita al
    // Cross Section, e createImplicitFragmentShader continuava a leggere
    // eqCrossSectionF: ogni superficie RM caricata da qui veniva disegnata con
    // l'equazione 4D della sessione precedente -- "quasi tutte rotte" finche' non
    // si riavviava l'app (che e' l'unica cosa che azzerava il flag).
    // NB: sta PRIMA del confronto qui sotto. Se l'equazione coincide con quella
    // 3D gia' in memoria la funzione esce subito, ma il ramo da riportare al 3D
    // va corretto lo stesso -- anzi, e' proprio il caso in cui serve di piu':
    // caricare due volte la stessa superficie 3D dopo il Cross Section.
    const bool branchChanged = m_obj->implicitUsesCrossSection;
    m_obj->implicitUsesCrossSection = false;

    if (m_obj->eqImplicitF == eqF && !branchChanged) return;

    m_obj->eqImplicitF = eqF;
    detectImplicitConditioning(eqF);

    if (m_obj->pipelineImplicit) {
        delete m_obj->pipelineImplicit;
        m_obj->pipelineImplicit = nullptr;
    }
    update();
}

// Rileva EMPIRICAMENTE se il campo implicito e' "mal condizionato" (prodotto di
// piu' fattori, es. preset "Chain"). Non e' un'euristica sulla stringa: valuta il
// campo su una griglia CPU (exprtk) e misura il RANGE DINAMICO *SULLA SUPERFICIE*.
//
// La chiave e' misurare |f| SOLO vicino a f=0 (celle adiacenti a un cambio di segno),
// NON su tutto il box. Un polinomio a espressione singola di grado alto (es. "Filament
// Cube", grado ~12) esplode nel vuoto lontano dalle sue radici (~1e12) pur restando
// SANO sulla superficie (~1): misurando il max globale sarebbe un FALSO POSITIVO. Un
// prodotto di piu' fattori (es. "Chain", 6 tori) invece resta enorme ANCHE vicino ai
// suoi crossing (~1e8), perche' ogni crossing porta con se' il prodotto degli altri
// fattori grandi. La banda near-surface separa i due con ~6 ordini di margine.
//
// Se max|f| near-surface sfonda la soglia -> il ramo trasparente aggancerebbe crossing
// FANTASMA (cambi di segno per parita' del prodotto, con salti di scala enormi) e la
// superficie sparirebbe con alpha<1: settiamo implicitIllConditioned = true cosi' il
// render forza alpha=1.0 e la UI disabilita lo slider. Vedi implicitIllConditioned in
// glwidget.h per il razionale completo.
void GLWidget::detectImplicitConditioning(const QString &eqF)
{
    m_obj->implicitIllConditioned = false;
    m_obj->implicitTransparencyWarn = false;   // SOLO Android; ricalcolato sotto
    m_obj->boundKnown = false;
    if (eqF.trimmed().isEmpty()) return;

    // I chiamanti passano l'equazione in due forme: gia' sottratta "(LHS) - (RHS)"
    // oppure grezza "LHS = RHS". exprtk NON compila l'uguaglianza come espressione di
    // valore, quindi normalizziamo "A = B" -> "(A) - (B)" (altrimenti compile fallisce
    // e usciremmo con un falso negativo proprio sul "Chain").
    QString expr = eqF.trimmed();
    int eqPos = expr.indexOf('=');
    if (eqPos >= 0) {
        QString lhs = expr.left(eqPos).trimmed();
        QString rhs = expr.mid(eqPos + 1).trimmed();
        if (rhs.isEmpty()) rhs = "0.0";
        expr = QString("(%1) - (%2)").arg(lhs, rhs);
    }

    // Coordinate e costanti collegate per riferimento (exprtk richiede lvalue vivi).
    double x = 0.0, y = 0.0, z = 0.0, tVar = 0.0;
    double A = m_obj->mathParams.x(), B = m_obj->mathParams.y();
    double C = m_obj->mathParams.z(), S = m_obj->mathParams.w();
    double D = m_obj->mathParams2.x(), E = m_obj->mathParams2.y();
    double F = m_obj->mathParams2.z();

    ExpressionParser parser;
    // Il campo implicito e' in x,y,z (+ eventuale t e costanti A..F,S). Aggiungiamo
    // solo questi simboli: setupConstants collega A..F,S e crea la symbol_table.
    parser.setupConstants(A, B, C, D, E, F, S);
    parser.addCustomVariable("x", x);
    parser.addCustomVariable("y", y);
    parser.addCustomVariable("z", z);
    parser.addCustomVariable("t", tVar);
    if (!parser.compile(expr)) {
        // se non compila lato CPU non blocchiamo nulla: lo shader la gestisce a modo suo
        return;
    }

    // Campioniamo dentro un box RAGIONEVOLE dove vive la geometria: intersezione tra
    // il bounding box UI e [-10,10]^3 (i clip box di default sono +/-1000, campionarli
    // tutti misurerebbe solo il vuoto lontano).
    const float clampR = 10.0f;
    float bxMin = std::max(m_obj->xMin, -clampR), bxMax = std::min(m_obj->xMax, clampR);
    float byMin = std::max(m_obj->yMin, -clampR), byMax = std::min(m_obj->yMax, clampR);
    float bzMin = std::max(m_obj->zMin, -clampR), bzMax = std::min(m_obj->zMax, clampR);
    if (bxMax <= bxMin) { bxMin = -clampR; bxMax = clampR; }
    if (byMax <= byMin) { byMin = -clampR; byMax = clampR; }
    if (bzMax <= bzMin) { bzMin = -clampR; bzMax = clampR; }

    // Griglia FITTA (40^3): i tubi dei tori sono sottili (raggio ~sqrt(0.4)~0.63);
    // una griglia grossa (12^3) li mancherebbe e non troverebbe i crossing. 40^3 = 64k
    // valutazioni exprtk: eseguito UNA volta per cambio-equazione, costo trascurabile.
    // Materializziamo l'intero campo in un buffer per poter confrontare i VICINI.
    const int N = 40;
    std::vector<double> vals(static_cast<size_t>(N) * N * N);
    auto idx = [N](int i, int j, int k) {
        return (static_cast<size_t>(i) * N + j) * N + k;
    };
    for (int i = 0; i < N; ++i) {
        x = bxMin + (bxMax - bxMin) * (i + 0.5) / N;
        for (int j = 0; j < N; ++j) {
            y = byMin + (byMax - byMin) * (j + 0.5) / N;
            for (int k = 0; k < N; ++k) {
                z = bzMin + (bzMax - bzMin) * (k + 0.5) / N;
                double v = parser.value();
                vals[idx(i, j, k)] = std::isfinite(v) ? v : std::numeric_limits<double>::quiet_NaN();
            }
        }
    }

    // Misuriamo max|f| SOLO nella banda near-surface: celle che hanno almeno un vicino
    // (6-connesso) di segno opposto. E' qui che il ramo trasparente aggancia i crossing;
    // e' qui che un campo a prodotto tradisce la sua scala enorme, mentre un polinomio
    // grado-alto sano (che esplode solo nel vuoto lontano) resta O(1).
    double maxNear = 0.0;
    auto opposite = [](double a, double b) {
        return std::isfinite(a) && std::isfinite(b) && ((a < 0.0) != (b < 0.0)) && a != 0.0 && b != 0.0;
    };
    for (int i = 0; i < N; ++i)
        for (int j = 0; j < N; ++j)
            for (int k = 0; k < N; ++k) {
                double v = vals[idx(i, j, k)];
                if (!std::isfinite(v)) continue;
                bool onSurface =
                    (i + 1 < N && opposite(v, vals[idx(i + 1, j, k)])) ||
                    (i - 1 >= 0 && opposite(v, vals[idx(i - 1, j, k)])) ||
                    (j + 1 < N && opposite(v, vals[idx(i, j + 1, k)])) ||
                    (j - 1 >= 0 && opposite(v, vals[idx(i, j - 1, k)])) ||
                    (k + 1 < N && opposite(v, vals[idx(i, j, k + 1)])) ||
                    (k - 1 >= 0 && opposite(v, vals[idx(i, j, k - 1)]));
                if (onSurface) {
                    double av = std::abs(v);
                    if (av > maxNear) maxNear = av;
                }
            }

    // INGOMBRO: il centro e il raggio della sfera che contiene la superficie, per
    // l'ordine dei trasparenti (le facce piu' vicine/lontane, non il centro). Due
    // giri: la griglia grossa trova dove sta la superficie, una fitta dentro quel
    // box ne misura l'estensione (celle ~0.5 su [-10,10] sbaglierebbero di meta' un
    // raggio unitario).
    {
        auto surfaceCellBounds = [&](double x0, double x1, double y0, double y1, double z0, double z1, int n,
                                     QVector3D &lo, QVector3D &hi, std::vector<QVector3D> *cells) {
            std::vector<double> g(static_cast<size_t>(n) * n * n);
            auto at = [n](int i, int j, int k) { return (static_cast<size_t>(i) * n + j) * n + k; };
            for (int i = 0; i < n; ++i) {
                x = x0 + (x1 - x0) * (i + 0.5) / n;
                for (int j = 0; j < n; ++j) {
                    y = y0 + (y1 - y0) * (j + 0.5) / n;
                    for (int k = 0; k < n; ++k) {
                        z = z0 + (z1 - z0) * (k + 0.5) / n;
                        const double v = parser.value();
                        g[at(i, j, k)] = std::isfinite(v) ? v : std::numeric_limits<double>::quiet_NaN();
                    }
                }
            }
            bool any = false;
            lo = QVector3D(1e30f, 1e30f, 1e30f);
            hi = QVector3D(-1e30f, -1e30f, -1e30f);
            for (int i = 0; i < n; ++i)
                for (int j = 0; j < n; ++j)
                    for (int k = 0; k < n; ++k) {
                        const double v = g[at(i, j, k)];
                        if (!std::isfinite(v)) continue;
                        const bool on = (i + 1 < n && opposite(v, g[at(i + 1, j, k)]))
                                     || (j + 1 < n && opposite(v, g[at(i, j + 1, k)]))
                                     || (k + 1 < n && opposite(v, g[at(i, j, k + 1)]));
                        if (!on) continue;
                        const QVector3D c(float(x0 + (x1 - x0) * (i + 0.5) / n), float(y0 + (y1 - y0) * (j + 0.5) / n),
                                          float(z0 + (z1 - z0) * (k + 0.5) / n));
                        lo = QVector3D(std::min(lo.x(), c.x()), std::min(lo.y(), c.y()), std::min(lo.z(), c.z()));
                        hi = QVector3D(std::max(hi.x(), c.x()), std::max(hi.y(), c.y()), std::max(hi.z(), c.z()));
                        if (cells) cells->push_back(c);
                        any = true;
                    }
            return any;
        };
        QVector3D lo, hi;
        const double cell = (bxMax - bxMin) / N;
        if (surfaceCellBounds(bxMin, bxMax, byMin, byMax, bzMin, bzMax, N, lo, hi, nullptr)) {
            const float pad = float(cell);
            const double fx0 = lo.x() - pad, fx1 = hi.x() + pad, fy0 = lo.y() - pad, fy1 = hi.y() + pad,
                         fz0 = lo.z() - pad, fz1 = hi.z() + pad;
            std::vector<QVector3D> cells;
            QVector3D flo, fhi;
            if (surfaceCellBounds(fx0, fx1, fy0, fy1, fz0, fz1, 48, flo, fhi, &cells) && !cells.empty()) {
                const QVector3D c = (flo + fhi) * 0.5f;
                float r = 0.0f;
                for (const QVector3D &p : cells) r = std::max(r, (p - c).length());
                m_obj->boundCenter = c;
                m_obj->boundRadius = r;
                m_obj->boundKnown = true;
            }
        }
    }

    // Soglia empirica sul RANGE DINAMICO del campo NEAR-SURFACE. Verificato valutando
    // TUTTI i preset impliciti Ray Marching su griglia 40^3: il "Chain" (prodotto di 6
    // tori) resta a ~1e8 anche sui suoi crossing, mentre OGNI superficie a espressione
    // singola sta sotto ~20 (peggiori: KleinIso ~21, DuplinCyclides ~14) — incluso il
    // "Filament Cube" grado ~12 che vale ~1 sulla superficie pur esplodendo a ~1e12 nel
    // vuoto lontano (era il falso positivo della vecchia soglia globale 1e10). La soglia
    // 1e5 lascia ~3.7 ordini di margine su ENTRAMBI i lati (sopra il peggior legittimo,
    // sotto il "Chain"): separazione netta e robusta.
    const double ILL_THRESHOLD = 1.0e5;
    m_obj->implicitIllConditioned = (maxNear > ILL_THRESHOLD);

    if (m_obj->implicitIllConditioned) {
        qDebug() << "[implicit] campo mal condizionato (prodotto): max|f| near-surface ="
                 << maxNear << "-> trasparenza disabilitata (fallback opaco)";
    }

#if defined(Q_OS_ANDROID)
    // TROPPE FACCE PER RAGGIO — SOLO ANDROID (desktop/iOS: questo blocco non esiste
    // nemmeno, #if compilato via). Il ramo trasparente RM compone al massimo MAX_FACES
    // gusci per pixel; su Android MAX_FACES/MAX_LAYER_STEPS sono ridotti (4/600 vs
    // 8/2000 desktop) come rete anti-timeout-GPU. Le superfici triplamente periodiche
    // (Gyroid, Lidinoid, Holes...) attraversano MOLTE facce lungo un raggio e sforano
    // quel budget: con alpha<1 su Android la superficie si TAGLIA (facce oltre MAX_FACES
    // non composte). Non potendo alzare i limiti senza reintrodurre il fault GPU,
    // AVVISIAMO l'utente: alziamo implicitTransparencyWarn -> lo slider resta USABILE
    // (nessun blocco, nessun fallback opaco) e la UI mostra un popup di avviso al primo
    // tocco dell'alpha. Diverso dal "Chain" (implicitIllConditioned), che invece
    // sparisce del tutto e resta bloccato+opaco su tutte le piattaforme.
    //
    // STIMA DELLE FACCE: contiamo i cambi di segno del campo lungo 7 raggi che
    // attraversano il CENTRO del box (3 assi + 4 diagonali dello spazio), a passo fine
    // 0.05 come il marcher. La griglia 40^3 sopra e' troppo grossa (celle ~0.5) per
    // contare le facce di un campo con periodo ~2*PI, e i raggi assiali sottostimano
    // (i raggi reali della camera lontana tagliano in diagonale): i raggi centrali
    // colgono il caso peggiore. Taratura su tutti i preset impliciti RM: le periodiche
    // problematiche danno 13-26 crossing, tutte le legittime <=6 (Chmutov 6, Blobs 4,
    // sfere/tori/quadriche <=4). Soglia 8 (= 2 * MAX_FACES Android) nel mezzo, con
    // margine su entrambi i lati. Solo per superfici a EQUAZIONE (parser CPU); gli
    // script RM sono avvisati preventivamente altrove (non valutabili su CPU).
    if (!m_obj->implicitIllConditioned) {
        const int    ANDROID_MAX_FACES = 4;                 // deve combaciare col %MAX_FACES% Android
        const int    CROSSINGS_LIMIT   = 2 * ANDROID_MAX_FACES;
        const double rayStep = 0.05;
        const double cx = 0.5 * (bxMin + bxMax);
        const double cy = 0.5 * (byMin + byMax);
        const double cz = 0.5 * (bzMin + bzMax);
        const double hx = 0.5 * (bxMax - bxMin);
        const double hy = 0.5 * (byMax - byMin);
        const double hz = 0.5 * (bzMax - bzMin);
        const double dirs[7][3] = {
            {1,0,0}, {0,1,0}, {0,0,1},
            {1,1,1}, {1,-1,1}, {1,1,-1}, {-1,1,1}
        };
        int maxCrossings = 0;
        for (int r = 0; r < 7 && maxCrossings <= CROSSINGS_LIMIT; ++r) {
            double dx = dirs[r][0], dy = dirs[r][1], dz = dirs[r][2];
            double dlen = std::sqrt(dx*dx + dy*dy + dz*dz);
            dx /= dlen; dy /= dlen; dz /= dlen;
            // Estensione del raggio: mezza-diagonale del box, in entrambi i versi.
            double L = std::sqrt(hx*hx + hy*hy + hz*hz);
            int crossings = 0;
            double prev = 0.0; bool havePrev = false;
            for (double s = -L; s <= L; s += rayStep) {
                x = cx + dx * s; y = cy + dy * s; z = cz + dz * s;
                if (std::abs(x - cx) > hx || std::abs(y - cy) > hy || std::abs(z - cz) > hz)
                    continue; // fuori dal box di taglio
                double v = parser.value();
                if (!std::isfinite(v)) { havePrev = false; continue; }
                if (havePrev && ((prev < 0.0) != (v < 0.0)) && prev != 0.0 && v != 0.0)
                    ++crossings;
                prev = v; havePrev = true;
            }
            if (crossings > maxCrossings) maxCrossings = crossings;
        }
        if (maxCrossings > CROSSINGS_LIMIT) {
            m_obj->implicitTransparencyWarn = true;
            qDebug() << "[implicit] Android: troppe facce per raggio (crossings ="
                     << maxCrossings << "> " << CROSSINGS_LIMIT
                     << ") -> avviso trasparenza (slider resta usabile)";
        }
    }
#endif
}

void GLWidget::setEquationConstants(float a, float b, float c, float d, float e, float f, float s) {
    m_obj->engine->setConstants(a, b, c, d, e, f, s);
    // Salviamo nel pacchetto UBO!
    m_obj->mathParams = QVector4D(a, b, c, s);
    m_obj->mathParams2 = QVector4D(d, e, f, 0.0f);
    m_obj->meshNeedsUpdate = true;

    m_obj->constants.clear();
    m_obj->constants["A"] = a;
    m_obj->constants["B"] = b;
    m_obj->constants["C"] = c;
    m_obj->constants["D"] = d;
    m_obj->constants["E"] = e;
    m_obj->constants["F"] = f;
    m_obj->constants["S"] = s;

    update();
}

void GLWidget::setRangeU(float min, float max) {
    if (m_obj->engine) m_obj->engine->setRangeU(min, max);
    m_obj->uMin = min;
    m_obj->uMax = max;
    m_obj->meshNeedsUpdate = true;
}

void GLWidget::setRangeV(float min, float max) {
    if (m_obj->engine) m_obj->engine->setRangeV(min, max);
    m_obj->vMin = min;
    m_obj->vMax = max;
    m_obj->meshNeedsUpdate = true;
}

void GLWidget::setRangeW(float min, float max)
{
    if (m_obj->engine) m_obj->engine->setRangeW(min, max);
    m_obj->meshNeedsUpdate = true;
}

void GLWidget::setRangeX(float min, float max) {
    m_obj->xMin = min;
    m_obj->xMax = max;
    m_obj->meshNeedsUpdate = true;
    update();
}

void GLWidget::setRangeY(float min, float max) {
    m_obj->yMin = min;
    m_obj->yMax = max;
    m_obj->meshNeedsUpdate = true;
    update();
}

void GLWidget::setRangeZ(float min, float max) {
    m_obj->zMin = min;
    m_obj->zMax = max;
    m_obj->meshNeedsUpdate = true;
    update();
}

void GLWidget::setResolution(int n) {

    m_obj->engine->setResolution(n, n);
    m_obj->meshNeedsUpdate = true;
}

void GLWidget::setRaySteps(int steps) {
    m_obj->raySteps = std::clamp(steps, 1, kRayStepsMax);   // il tetto del ciclo nello shader
    update();           // Richiede un nuovo fotogramma
}

bool GLWidget::setCustomMesh(const QVector<QVector<QVector4D>>& grid, bool tolerateTruncated,
                             float uMin, float uMax, float vMin, float vMax)
{
    return setCustomMesh(*m_obj, grid, tolerateTruncated, uMin, uMax, vMin, vMax);
}

bool GLWidget::setObjectCustomMesh(int index, const QVector<QVector<QVector4D>>& grid, bool tolerateTruncated,
                                   float uMin, float uMax, float vMin, float vMax)
{
    if (index < 0 || index >= int(m_objects.size())) return false;
    return setCustomMesh(*m_objects[index], grid, tolerateTruncated, uMin, uMax, vMin, vMax);
}

bool GLWidget::setCustomMesh(SurfaceObject &o, const QVector<QVector<QVector4D>>& grid, bool tolerateTruncated,
                             float uMin, float uMax, float vMin, float vMax)
{
    bool wasCustom = o.isCustomMesh; // Salviamo lo stato precedente
    o.isCustomMesh = true;

    if (grid.isEmpty() || grid[0].isEmpty()) return false;

    int numU = grid.size() - 1;
    int numV = grid[0].size() - 1;

    // =====================================================================
    // 1. CONTROLLO MATEMATICO GENERALE (Anticipazione Errori e Artefatti)
    // =====================================================================
    int deadTrajectories = 0;

    // Soglia coerente con safeLim in GeodesicCalculator, scalata in base alla scena.
    const float limitThreshold = 999.0f * o.surfaceScale / 2.0f;

    // NUOVO: Limite di salto. Se un singolo step schizza oltre 20 unità,
    // l'equazione differenziale sta esplodendo generando artefatti.
    const float jumpThreshold = 20.0f;

    for (int i = 0; i <= numU; ++i) {
        bool isDead = false;

        // A. Punto "nato morto" (il calcolatore ha intercettato un NaN al primo step)
        if (grid[i][0].lengthSquared() < 1e-8f && grid[i][1].lengthSquared() < 1e-8f) {
            isDead = true;
        } else {
            for (int j = 0; j <= numV; ++j) {
                // B. Controllo sul limite spaziale assoluto (Anticipato a 250)
                if (std::abs(grid[i][j].x()) > limitThreshold ||
                    std::abs(grid[i][j].y()) > limitThreshold ||
                    std::abs(grid[i][j].z()) > limitThreshold) {
                    isDead = true;
                    break;
                }

                // C. NUOVO: Controllo sull'esplosione della derivata (Jump Check)
                if (j > 0) {
                    float distSq = (grid[i][j] - grid[i][j-1]).lengthSquared();
                    if (distSq > (jumpThreshold * jumpThreshold)) {
                        isDead = true;
                        break;
                    }
                }
            }
        }
        if (isDead) deadTrajectories++;
    }

    // Blocca la mesh se più del 5% delle traiettorie sono collassate.
    // Con la metrica da script (tolerateTruncated) i troncamenti sono
    // fisiologici (singolarità, blow-up di coordinate): si rigetta solo se
    // sono collassate tutte le traiettorie, come nel GeodesicCalculator.
    if (tolerateTruncated ? (deadTrajectories > numU)
                          : (deadTrajectories > (numU * 0.05f))) {
        return false;
    }

    // =====================================================================
    // 1.5 MARCATURA DEI VERTICI "CONGELATI" (tail di truncate del calculator)
    // =====================================================================
    // Il GeodesicCalculator congela una traiettoria sull'ultimo punto valido
    // quando incontra un NaN. Quei punti hanno (grid[i][j] == grid[i][j-1])
    // esatto. Vanno esclusi dal rendering per non generare quad degeneri.
    //
    // Inoltre il calculator usa QVector4D(0,0,0,0) ESATTO come sentinella per un
    // punto "nato morto" (traiettoria che crasha al primo step, prima di avere un
    // ultimo-punto-buono a cui ripiegare: vedi scanDirection in
    // geodesiccalculator.cpp). Su alcune GPU (Mali) una singola traiettoria può
    // crashare così mentre su altre (Adreno) no: il vertice resta a (0,0,0,0),
    // NON è uguale al suo vicino (quindi sfugge al test di "congelato" sopra) e
    // viene triangolato verso i vicini sani, generando la scheggia che attraversa
    // la superficie (confermato: triangolo grid[0][0]=(0,0,0) -> grid[1][0],
    // grid[0][1], lato 2.17 vs mediana 0.04). Un vertice geodetico legittimo non
    // cade mai esattamente su tutte e 4 le coordinate nulle, quindi possiamo
    // trattare (0,0,0,0) esatto come la sentinella che è ed escluderlo dai quad.
    std::vector<bool> isFrozen((numU + 1) * (numV + 1), false);
    std::vector<bool> isDeadOrigin((numU + 1) * (numV + 1), false);
    for (int i = 0; i <= numU; ++i) {
        for (int j = 0; j <= numV; ++j) {
            const int idx = i * (numV + 1) + j;
            if (grid[i][j] == QVector4D(0.0f, 0.0f, 0.0f, 0.0f)) {
                isDeadOrigin[idx] = true;        // sentinella punto-morto: SEMPRE da escludere
                continue;
            }
            if (j >= 1 && (grid[i][j] - grid[i][j-1]).lengthSquared() < 1e-12f) {
                isFrozen[idx] = true;            // coda congelata di un troncamento
            }
        }
    }

#if GEO_DIAG_TRIANGLE
    // Quante sentinelle punto-morto sono state intercettate. Il fenomeno è
    // INTERMITTENTE (la stessa traiettoria su Mali a volte crasha a volte no, anche
    // a parità di binario): se questo numero oscilla tra 0 e >0 tra un caricamento
    // e l'altro è la conferma del non-determinismo a monte — e che la rete a valle
    // scatta quando serve. A regime (assenza di artefatto) il triangolo NON dipende
    // più da questo valore: con sentinella i quad sono esclusi, senza non ci sono.
    {
        int deadCount = 0;
        for (bool b : isDeadOrigin) if (b) deadCount++;
        qWarning("[GEO_TRI] dead-origin sentinels intercepted=%d", deadCount);
    }
#endif

    // =====================================================================
    // 2. COSTRUZIONE GEOMETRIA
    // =====================================================================
    std::vector<Vertex> vertices;
    std::vector<unsigned int> indices;

    // Il chiamante ha passato un dominio utilizzabile? (NaN = non passato, e un
    // intervallo degenere non darebbe una scala sensata.)
    const bool domainUV = !std::isnan(uMin) && !std::isnan(uMax)
                       && !std::isnan(vMin) && !std::isnan(vMax)
                       && (uMax - uMin) != 0.0f && (vMax - vMin) != 0.0f;

    // Primo calcolo dopo un load/reset: e' questo intervallo a definire la
    // scala della texture, e da qui in poi resta fermo. Cosi' il preset si apre
    // con l'aspetto con cui e' stato salvato (texCoord 0..1 esatte, come prima
    // di questa modifica) e sono le MODIFICHE SUCCESSIVE dell'intervallo a
    // tagliare la texture invece di comprimerla.
    if (domainUV && !o.uvRefValid) {
        o.uvRefUMin  = uMin;
        o.uvRefUSpan = uMax - uMin;
        o.uvRefVMin  = vMin;
        o.uvRefVSpan = vMax - vMin;
        o.uvRefValid = true;
    }

    // Costruzione Vertici e Normali
    for (int i = 0; i <= numU; ++i) {
        for (int j = 0; j <= numV; ++j) {
            Vertex v;
            v.position = grid[i][j];

            auto p = [&](int x, int y) { return grid[x][y].toVector3D(); };
            QVector3D du, dv;

            if (i > 0 && i < numU) {
                du = grid[i+1][j].toVector3D() - grid[i-1][j].toVector3D();
            } else {
                if ((grid[numU][j] - grid[0][j]).lengthSquared() < 1e-5f) {
                    du = grid[1][j].toVector3D() - grid[numU-1][j].toVector3D();
                } else {
                    if (i == 0) du = grid[1][j].toVector3D() - grid[0][j].toVector3D();
                    else        du = grid[numU][j].toVector3D() - grid[numU-1][j].toVector3D();
                }
            }

            if (j > 0 && j < numV) {
                dv = grid[i][j+1].toVector3D() - grid[i][j-1].toVector3D();
            } else {
                if ((grid[i][numV] - grid[i][0]).lengthSquared() < 1e-5f) {
                    dv = grid[i][1].toVector3D() - grid[i][numV-1].toVector3D();
                } else {
                    if (j == 0) dv = grid[i][1].toVector3D() - grid[i][0].toVector3D();
                    else        dv = grid[i][numV].toVector3D() - grid[i][numV-1].toVector3D();
                }
            }

            // Normalizza i vettori in modo sicuro prima del prodotto vettoriale
            QVector3D safeDu = du.normalized();
            QVector3D safeDv = dv.normalized();

            // Calcola la normale (la sua lunghezza ora dipenderà solo dall'angolo tra du e dv)
            QVector3D normal = QVector3D::crossProduct(safeDu, safeDv);

            // Threshold per vertici degeneri / singolarità matematiche
            if (normal.lengthSquared() < 1e-5f) {
                if (j > 0) {
                    normal = vertices.back().normal.toVector3D();
                } else {
                    normal = QVector3D(0.0f, 0.0f, 1.0f);
                }
            } else {
                normal.normalize();
            }

            if (j > 0) {
                QVector3D prevNormal = vertices.back().normal.toVector3D();
                if (QVector3D::dotProduct(normal, prevNormal) < 0.0f) {
                    normal = -normal;
                }
            }

            v.normal = QVector4D(normal, 0.0f);

            // COORDINATE TEXTURE ANCORATE AL DOMINIO, non agli indici di
            // griglia. Con (i/numU, j/numV) la texture si ri-STIRA ogni volta
            // che cambia l'intervallo: numU/numV vengono dallo slider Steps e
            // restano gli stessi, cosi' la stessa immagine finiva spalmata su
            // un arco piu' corto, a frequenza spaziale piu' alta. Su una
            // texture molto dettagliata la compressione porta il pattern sotto
            // il passo di campionamento dei pixel e la superficie collassa
            // verso il nero (aliasing) -- il "dimezzo l'intervallo e cambia
            // l'aspetto della texture".
            //
            // Ancorandole al dominio, l'unita' di texture corrisponde a
            // un'unita' del parametro: restringendo l'intervallo la texture
            // resta alla stessa scala e si vede la porzione corrispondente,
            // cioe' viene TAGLIATA invece che compressa.
            //
            // NB per il flusso geodetico: v non e' una coordinata della
            // superficie ma il parametro affine lungo la geodetica, e vMin/vMax
            // sono la lunghezza d'arco percorsa. Ancorare li' e' proprio cio'
            // che rende la texture solidale alla geometria mentre l'arco si
            // accorcia.
            //
            // Senza limiti validi (chiamante che non li passa) si ricade sulle
            // UV normalizzate storiche: nessun preset cambia aspetto.
            if (domainUV && o.uvRefValid) {
                // Frazione del dominio di RIFERIMENTO, non dell'intervallo
                // corrente: la texture resta ancorata alla geometria e
                // restringendo l'intervallo se ne vede la porzione
                // corrispondente. La convenzione "in_uv sta in [0,1]" e'
                // preservata sul dominio di riferimento -- rotazione, zoom e
                // pan della trasformazione 2D continuano a girare attorno a
                // 0.5 come sempre, e il cutout (che ricostruisce u,v con
                // mix(u_min,u_max,texCoord)) resta coerente.
                v.texCoord = QVector2D((uMin + (float)i / numU * (uMax - uMin) - o.uvRefUMin) / o.uvRefUSpan,
                                       (vMin + (float)j / numV * (vMax - vMin) - o.uvRefVMin) / o.uvRefVSpan);
            } else {
                v.texCoord = QVector2D((float)i / numU, (float)j / numV);
            }
            vertices.push_back(v);
        }
    }

    // Costruzione Indici (Triangoli). drawnQuad: i quad disegnati, per il bordo.
    std::vector<char> drawnQuad(size_t(numU) * numV, 0);
    for (int i = 0; i < numU; ++i) {
        for (int j = 0; j < numV; ++j) {
            int p0 = i * (numV + 1) + j;
            int p1 = (i + 1) * (numV + 1) + j;
            int p2 = i * (numV + 1) + (j + 1);
            int p3 = (i + 1) * (numV + 1) + (j + 1);

            // Sentinella punto-morto (0,0,0,0): basta UN vertice del quad per
            // saltarlo. È un punto inventato (traiettoria crashata al primo step),
            // non un vertice reale: triangolarlo verso i vicini sani produce la
            // scheggia che attraversa la superficie. Soglia >=1 (a differenza dei
            // frozen) perché qui NON c'è il rischio di bucare la mesh su un
            // artefatto di arrotondamento: o il punto è la sentinella esatta, o no.
            if (isDeadOrigin[p0] || isDeadOrigin[p1] || isDeadOrigin[p2] || isDeadOrigin[p3])
                continue;

            // Salta il quad se almeno 2 dei 4 vertici sono "frozen".
            // Tollerare 1 frozen evita di bucare la mesh per artefatti
            // di arrotondamento isolati; saltare a >=2 elimina i quad
            // dentro la coda congelata e sul confine con essa.
            int frozenCount = (isFrozen[p0] ? 1 : 0) +
                              (isFrozen[p1] ? 1 : 0) +
                              (isFrozen[p2] ? 1 : 0) +
                              (isFrozen[p3] ? 1 : 0);
            if (frozenCount >= 2) continue;

            drawnQuad[size_t(i) * numV + j] = 1;
            indices.push_back(p0);
            indices.push_back(p1);
            indices.push_back(p2);

            indices.push_back(p2);
            indices.push_back(p1);
            indices.push_back(p3);
        }
    }

    // RILEVAMENTO TOPOLOGICO DELLA CHIUSURA (Cilindro o Möbius)
    bool isUClosed = true;
    bool isVClosed = true;
    float threshold = 1e-4f; // Tolleranza per l'errore del calcolo geodetico numerico

    // Controllo Chiusura su U
    for (int j = 0; j <= numV; ++j) {
        float distNormal = (grid[0][j] - grid[numU][j]).lengthSquared();
        float distTwisted = (grid[0][j] - grid[numU][numV - j]).lengthSquared();

        if (distNormal > threshold && distTwisted > threshold) {
            isUClosed = false;
            break;
        }
    }

    // Controllo Chiusura su V
    for (int i = 0; i <= numU; ++i) {
        float distNormal = (grid[i][0] - grid[i][numV]).lengthSquared();
        float distTwisted = (grid[i][0] - grid[numU - i][numV]).lengthSquared();

        if (distNormal > threshold && distTwisted > threshold) {
            isVClosed = false;
            break;
        }
    }

#if GEO_DIAG_TRIANGLE
    // --- Diagnostica triangolo-artefatto sulla MESH FINALE --------------------
    // Esamina i triangoli realmente inviati alla GPU. Un artefatto = un triangolo
    // con un lato enormemente più lungo della mediana di tutti i lati (una
    // scheggia che attraversa la superficie). Logghiamo i peggiori con indici e
    // posizioni 3D dei 3 vertici, così si risale al vertice colpevole e al perché
    // è finito nella mesh. Su Android → logcat (qWarning, priorità W).
    {
        auto vpos = [&](unsigned int idx) {
            return vertices[idx].position.toVector3D();
        };
        QVector<float> edges;
        edges.reserve(indices.size());
        auto triLongestEdge = [&](unsigned int a, unsigned int b, unsigned int c) {
            const QVector3D pa = vpos(a), pb = vpos(b), pc = vpos(c);
            return std::max({ (pa-pb).length(), (pb-pc).length(), (pc-pa).length() });
        };
        for (size_t k = 0; k + 2 < indices.size(); k += 3)
            edges.push_back(triLongestEdge(indices[k], indices[k+1], indices[k+2]));

        if (!edges.isEmpty()) {
            QVector<float> s = edges; std::sort(s.begin(), s.end());
            const float median = s[s.size()/2];
            const float maxEdge = s.last();
            const float thr = std::max(median * 20.0f, 1e-4f);
            qWarning("[GEO_TRI] tris=%lld median edge=%.4f  maxEdge=%.4f  thr=%.4f",
                     static_cast<long long>(edges.size()), median, maxEdge, thr);
            int reported = 0;
            for (size_t k = 0; k + 2 < indices.size() && reported < 12; k += 3) {
                const unsigned int a=indices[k], b=indices[k+1], c=indices[k+2];
                if (triLongestEdge(a,b,c) > thr) {
                    const QVector3D pa=vpos(a), pb=vpos(b), pc=vpos(c);
                    qWarning("[GEO_TRI] BIG tri longest=%.3f  idx(%u,%u,%u) -> (%d,%d)(%d,%d)(%d,%d)  A=(%.3f,%.3f,%.3f) B=(%.3f,%.3f,%.3f) C=(%.3f,%.3f,%.3f)",
                             triLongestEdge(a,b,c), a,b,c,
                             a/(numV+1), a%(numV+1), b/(numV+1), b%(numV+1), c/(numV+1), c%(numV+1),
                             pa.x(),pa.y(),pa.z(), pb.x(),pb.y(),pb.z(), pc.x(),pc.y(),pc.z());
                    reported++;
                }
            }
            if (reported == 0)
                qWarning("[GEO_TRI] no oversized triangle (all edges <= %.4f)", thr);
        }
    }
#endif

    // La mesh custom sostituisce un eventuale tubo, come equazioni e script.
    // Il load di un record geodetico dopo un tubo non passava di li': le sue
    // equazioni (x = U, ...) non compilano come parametriche, quindi
    // setParametricEquations falliva e RIMETTEVA il tubo. Rimasto acceso,
    // il motore leggeva la curva al posto delle equazioni (costanti in uso)
    // e lo shader disegnava la curva al posto della superficie, che spariva.
    const bool wasTube = o.engine->isTubeModeActive();
    o.engine->setTubeMode(false);

    // Lati della mesh disegnata per il bordo (lo shader non sa ricalcolarli).
    setBorderEdges(grid, drawnQuad);

    // 3. Invia i dati al SurfaceEngine
    o.engine->setCustomMesh(vertices, indices, isUClosed, isVClosed);

    buildWireframeGeometry();

    o.meshNeedsUpdate = true;

    if (!wasCustom || wasTube) {
        rebuildShader();
    }

    // LE PARTI SONO CAMBIATE: la mesh custom ne ha una sola. Il segnale nasce in
    // updateSurfaceData, da cui la mesh custom non passa: senza, dopo un
    // multi-mesh l'ambito restava "Mesh" sul flusso geodetico e l'ambito del
    // preset restava in sospeso. Solo al passaggio, non a ogni frame
    // dell'animazione geodetica.
    if (!wasCustom && &o == m_obj) emit meshPartsChanged();   // i dock seguono il selezionato

    update();
    return true; // Costruzione completata con successo!
}


// ==========================================================
// RENDERING & VISUALS
// ==========================================================

void GLWidget::updateSurfaceData()
{
    // 1. Calcola i nuovi vertici sulla CPU usando il tuo Engine
    m_obj->engine->computeMesh();

    if (m_isFlatView) {
        m_obj->meshNeedsUpdate = false;
        return;
    }

    buildWireframeGeometry();

    // 2. Diciamo al Render Pass che i dati sono pronti per essere spediti alla GPU
    m_obj->meshNeedsUpdate = true;

    // Le parti possono essere cambiate di numero o essere state rigenerate:
    // avvisa la UI (selettore di mesh + aspetto per-mesh in sospeso).
    emit meshPartsChanged();

    // 3. Forza il ridisegno
    update();
}

void GLWidget::resetVisuals()
{
    m_obj->engine->clear();
    m_lightingMode4D = 0;

    m_obj->wireframeIndexCount = 0;

    m_obj->meshNeedsUpdate = true; // Diciamo a RHI di svuotare i buffer al prossimo render()

    if (m_animTimer->isActive()) {
        m_animTimer->stop();
    }

    QImage defaultImg(":/background.png");
    if (!defaultImg.isNull()) {

        m_useBackgroundTexture = false; // La manteniamo disattivata

        // Se lo sfondo precedente usava uno Script, forziamo il ripristino
        if (m_bgIsScript) {
            rebuildBackgroundShader(true, "");
        }
        m_bgIsScript = false;

        resetTextureFraming();
    }
}

void GLWidget::resetTextureFraming()
{
    // Azzera i parametri dinamici dello sfondo
    m_bgZoom = 1.0f;
    m_bgPan = QVector2D(0.0f, 0.0f);
    m_bgRotation = 0.0f;

    // Azzera i parametri della superficie: sia il buffer di lavoro sia la
    // trasformazione GLOBALE, o quest'ultima sopravviverebbe allo
    // spegnimento della texture e tornerebbe applicata alla successiva.
    m_flatZoom = 1.0f;
    m_flatPan = QVector2D(0.0f, 0.0f);
    m_flatRotation = 0.0f;
    m_obj->globalTexZoom = 1.0f;
    m_obj->globalTexPan = QVector2D(0.0f, 0.0f);
    m_obj->globalTexRotation = 0.0f;

    update();
}

void GLWidget::setProjectionMode(int mode) {
    projectionMode = mode;           // Serve ancora alla CPU per projectPoint4Dto3D
    m_uboData.projMode = mode;       // Sincronizza con la GPU
    m_obj->meshNeedsUpdate = true;
    m_vol.failed = false;   // il volume ha i programmi della vista (glwidget_volume.cpp): si riprova
    update();
}

// ==========================================================
// ASPETTO PER-MESH
// ==========================================================
// activeMeshPart e' l'indice scelto con lo spinbox del dock renderer:
// -1 (voce "All") = i controlli agiscono sullo stato GLOBALE, come da sempre;
// >= 0 = agiscono solo su quella parte, che smette di ereditare.
// Le superfici a mesh singola non ne risentono: lo spinbox resta su "All" e
// nessuna parte dichiara un aspetto proprio, quindi il percorso e' invariato.
void GLWidget::setActiveMeshPart(int index) {
    const int n = m_obj->engine ? m_obj->engine->getMeshPartCount() : 0;
    const int next = (index >= 0 && index < n) ? index : -1;
    if (next == m_obj->activeMeshPart) { update(); return; }

    // CAMBIO DI MESH MENTRE SI EDITA IN VISTA 2D: zoom/pan/rotazione correnti
    // appartengono ancora alla parte che si sta lasciando. Vanno fissati PRIMA
    // di spostare l'indice, o resterebbero nei membri globali e verrebbero
    // riscritti sulla parte NUOVA (il ridimensionamento della mesh 1 si
    // ritrovava sulla mesh 2, e da li' su tutte).
    if (m_isFlatView) commitFlatTransformToActivePart();

    m_obj->activeMeshPart = next;

    // ...e la vista 2D deve ora mostrare l'inquadratura della parte entrante.
    if (m_isFlatView) loadFlatTransformFromActivePart();

    update();
}

// Applica una modifica di aspetto: alla parte attiva se ce n'e' una, altrimenti
// allo stato globale. Ritorna true se ha scritto su una parte, cosi' i setter
// sanno se devono anche aggiornare il proprio membro globale.
bool GLWidget::applyToActiveMeshPart(const std::function<void(MeshPart&)> &fn) {
    // Bypass: il chiamante sta eseguendo un reset automatico (non un comando
    // dell'utente), quindi deve finire sullo stato globale anche se una mesh e'
    // selezionata. Senza questo, entrando in wireframe il reset di alpha/luce
    // veniva scritto sulla parte attiva, che smetteva di ereditare.
    if (m_obj->meshAppearanceBypass) return false;
    if (m_obj->activeMeshPart < 0 || !m_obj->engine) return false;
    MeshPart *p = m_obj->engine->mutableMeshPart(m_obj->activeMeshPart);
    if (!p) return false;
    fn(*p);
    // L'aspetto va ricopiato sulle parti DICHIARATE, o la prossima
    // rigenerazione della griglia lo riporterebbe ai valori dello script.
    m_obj->engine->syncPartAppearance();
    update();
    return true;
}

// SEPARAZIONE DISPLAY / COMANDO (il punto che rende stabile il wireframe
// per-mesh). setGlobalRenderMode e' la via da cui passa updateRenderState, che gira a
// ogni cambio tab, cambio proiezione, load e a ogni toggled dei radio: qui NON
// si scrive mai su una parte, si scrive SOLO lo stato globale. I radio restano
// un DISPLAY della mesh selezionata; la sorgente di una modalita' per-parte e'
// soltanto setActiveMeshRenderMode, chiamata dal gestore dei radio quando e'
// l'utente a muoverli.
//
// Il tentativo precedente falliva proprio qui: facendo scrivere questa funzione
// sulla parte attiva, ogni updateRenderState riapplicava il valore a un
// destinatario che dipendeva dallo stato del momento, e il wireframe si
// propagava a tutte le parti che ereditano.
void GLWidget::setGlobalRenderMode(int mode) {
    this->m_obj->renderMode = mode;
    update();
}

void GLWidget::setMeshAppearanceUniform(bool on) {
    if (m_obj->meshAppearanceUniform == on) return;
    m_obj->meshAppearanceUniform = on;

    // L'engine deve conoscere l'ambito: il DOMINIO, a differenza di colore e
    // texture, non e' un uniform che il render puo' sostituire al volo -- genera
    // i VERTICI sulla CPU. resolveMeshParts legge questo flag per decidere se
    // applicare il dominio di "All" o quello delle singole parti, e la griglia
    // va quindi rigenerata a ogni passaggio fra i due ambiti.
    // La rigenerazione si paga solo quando serve davvero: updateSurfaceData e'
    // chiamata piu' sotto, dopo che il flag e' stato propagato.
    if (m_obj->engine) m_obj->engine->setMeshScopeAll(on);
    // Le densita' wireframe per-parte sono INDICI, non uniform: sospenderle
    // richiede di ricostruire la geometria delle linee.
    buildWireframeGeometry();
    // Le texture per-mesh vivono nel CODICE del fragment shader: in "All" il
    // dispatcher non deve esistere affatto, in "Mesh" si', quindi il passaggio
    // fra i due ambiti e' un cambio di sorgente e va ricompilato.
    rebuildShader();

    // GRIGLIA RIGENERATA: se un dominio di "All" e' in gioco -- o lo era e si
    // sta tornando a "Mesh" -- i vertici delle parti cambiano, e nessun altro
    // lo farebbe (buildWireframeGeometry e rebuildShader non toccano la mesh).
    // Si rigenera solo quando c'e' davvero un dominio di All da applicare o da
    // sospendere: senza, il cambio di ambito resta a costo zero com'era.
    if (m_obj->engine && m_obj->engine->hasAllDomain() && m_obj->engine->getMeshPartCount() > 1)
        updateSurfaceData();

    update();
}

// DOMINIO DELL'AMBITO "ALL". Gemello di setActiveMeshDomain, ma scrive nel
// dominio di All invece che nella parte selezionata: da qui passa il taglio
// fatto coi campi u/v quando l'ambito e' "All", e vale per tutte le mesh
// insieme senza cancellare i tagli delle singole (vedi SurfaceEngine::setAllDomain).
bool GLWidget::setAllMeshDomain(float uMin, float uMax, float vMin, float vMax) {
    if (!m_obj->engine) return false;
    if (!(uMin < uMax) || !(vMin < vMax)) return false;
    m_obj->engine->setAllDomain(uMin, uMax, vMin, vMax);
    updateSurfaceData();
    return true;
}

// Dominio da MOSTRARE nei campi in ambito "All": quello di All se c'e', altrimenti
// quello della prima parte -- cioe' cio' che la figura sta disegnando adesso.
// false se non c'e' nessuna parte (scena vuota): i campi restano vuoti.
bool GLWidget::allMeshDomain(float &uMin, float &uMax, float &vMin, float &vMax) const {
    if (!m_obj->engine) return false;
    if (m_obj->engine->hasAllDomain()) {
        m_obj->engine->allDomain(uMin, uMax, vMin, vMax);
        return true;
    }
    const auto &parts = m_obj->engine->getMeshParts();
    if (parts.empty()) return false;
    uMin = parts[0].uMin; uMax = parts[0].uMax;
    vMin = parts[0].vMin; vMax = parts[0].vMax;
    return true;
}

// TEXTURE PROCEDURALE DELLA PARTE ATTIVA. Come setActiveMeshRenderMode, e' la
// via di COMANDO: ci passa solo l'utente che preme Run con una mesh selezionata.
// In "All" (nessuna parte attiva) ricade sul comportamento di sempre, cioe'
// texture globale della superficie: lo decide il chiamante, qui torniamo false.
// rebuildShader e' necessario perche' il codice della texture vive DENTRO il
// fragment shader (getCustomColor_<k>), non in una risorsa: cambiare lo script
// di una mesh significa ricompilare, esattamente come per la texture globale.
bool GLWidget::setActiveMeshTexture(const QString &code, bool enabled) {
    const bool onPart = applyToActiveMeshPart([&](MeshPart &p){
        p.textureCode = code;
        p.textureEnabled = enabled;
        p.hasCustomTexture = true;
        // I colori correnti diventano PROPRI della parte: altrimenti restano
        // condivisi con le altre mesh e la texture applicata dopo riscrive i
        // colori di quelle di prima.
        // Solo se la parte non ne ha GIA' di propri: chi la configura puo'
        // averli appena scritti con setActiveMeshTexColors, e quelli devono
        // vincere sui due slot globali (che appartengono alla superficie).
        if (!p.hasCustomTexColors()) {
            p.texCol1R = m_obj->texRed1; p.texCol1G = m_obj->texGreen1; p.texCol1B = m_obj->texBlue1;
            p.texCol2R = m_obj->texRed2; p.texCol2G = m_obj->texGreen2; p.texCol2B = m_obj->texBlue2;
        }
    });
    if (onPart) rebuildShader();
    return onPart;
}

// CODICE della texture di una fascia scelta per INDICE, non la parte attiva: lo
// usa "Sync Focused Texture", che aggiorna TUTTE le fasce del record rimaste
// indietro rispetto alla loro voce di libreria. Cambia il solo codice (e
// l'orologio, che segue il codice): acceso/spento, colori, trasformazione 2D e
// ancora restano quelli della parte, come nel Sync della texture globale.
// Niente rebuildShader: il chiamante ne fa uno solo dopo l'ultima fascia.
bool GLWidget::setMeshPartTextureCode(int index, const QString &code, bool animating) {
    if (!m_obj->engine) return false;
    MeshPart *p = m_obj->engine->mutableMeshPart(index);
    if (!p || !p->hasCustomTexture) return false;
    p->textureCode = code;
    p->texAnimating = animating;
    m_obj->engine->syncPartAppearance();   // o la prossima rigenerazione lo riporterebbe indietro
    if (animating) ensureTextureClockRunning();
    return true;
}

// OROLOGIO DELLA TEXTURE DELLA SOLA PARTE ATTIVA (Stop/Run per-mesh).
// Il tempo NON si azzera: fermando e riavviando, l'animazione riprende da dove
// era, come fa lo Stop globale.
// Nessun rebuildShader: si muove solo un flag letto dal tick.
// Il flag da solo NON basta: se m_animTimer e' fermo (dopo un master Stop, che
// spegne tutti i clock) nessun tick avanza mp.timeTex e la fascia resta
// immobile pur risultando "in moto". Lo stesso riavvio che fanno i tre setter
// globali -- setSurface/Background/SurfaceTextureAnimating -- vale quindi anche
// per le parti: e' l'unico modo perche' il Run per-mesh del dock Script e il
// riclic sulla texture della fascia nella Library rimettano in moto la sola
// mesh selezionata con la scena per il resto ferma.
bool GLWidget::setActiveMeshTextureAnimating(bool animating) {
    const bool onPart = applyToActiveMeshPart([&](MeshPart &p){
        p.texAnimating = animating;
    });
    if (onPart && animating) ensureTextureClockRunning();
    if (onPart) update();
    return onPart;
}

// Vedi la nota nell'header: gli orologi per-mesh non passano dai setter globali,
// quindi il timer dei tick va riacceso esplicitamente.
void GLWidget::ensureTextureClockRunning() {
    if (m_animTimer && !m_animTimer->isActive()) {
        m_surfaceTimer.restart();   // azzera la base del dt: niente salti
        m_animTimer->start();
    }
}

// AZZERA l'orologio della SOLA parte attiva. E' il gemello per-mesh di
// resetTextureTime: il riclic sulla texture di UNA fascia la fa ripartire da
// capo senza toccare il clock globale ne' quelli delle altre fasce.
bool GLWidget::resetActiveMeshTextureTime() {
    const bool onPart = applyToActiveMeshPart([](MeshPart &p){
        p.timeTex = 0.0f;
    });
    if (onPart) update();
    return onPart;
}

// OROLOGIO DI TUTTE LE PARTI (ambito "All", e master Start/Stop).
// ADOZIONE ESPLICITA, non ereditarieta': lo stato si SCRIVE su ogni parte invece
// di lasciare che le parti copino il clock globale. E' la differenza che fa
// funzionare lo stop per-mesh -- una parte che ereditasse il tempo globale
// erediterebbe anche il suo freeze, e dopo uno Stop in "All" non ripartirebbe
// piu' da sola (e' l'errore per cui il primo tentativo fu revertato).
void GLWidget::setAllMeshTexturesAnimating(bool animating) {
    if (!m_obj->engine) return;
    for (MeshPart &mp : m_obj->engine->mutableMeshParts()) mp.texAnimating = animating;
    m_obj->engine->syncPartAppearance();
    if (animating) ensureTextureClockRunning();
    update();
}

// Colori u_col1/u_col2 PROPRI della parte attiva. Non tocca i due slot globali
// (texRed1..texBlue2), che appartengono alla texture di SUPERFICIE.
// Nessun rebuildShader: i colori vivono nel blocco UBO, non nel codice.
bool GLWidget::setActiveMeshTexColors(const QColor &c1, const QColor &c2) {
    return applyToActiveMeshPart([&](MeshPart &p){
        p.texCol1R = c1.redF();   p.texCol1G = c1.greenF();   p.texCol1B = c1.blueF();
        p.texCol2R = c2.redF();   p.texCol2G = c2.greenF();   p.texCol2B = c2.blueF();
    });
}

// SPEGNE la texture propria della parte attiva CONSERVANDO lo script:
// hasCustomTexture resta true e textureCode intatto, quindi riaccendendo il
// checkbox si ritrova la propria texture invece di doverla ricaricare.
// NON usare setActiveMeshTexture per spegnere: e' la via di COMANDO e riscrive
// textureCode forzando hasCustomTexture=true, cioe' riafferma la texture proprio
// mentre la si toglie (l'editor continuava a mostrarne lo script).
// Serve al wireframe, che la texture non la disegna
// (il fragment esce prima, vedi la guardia u_renderMode 2/5 in surface.frag):
// senza spegnerla, togliendo il wireframe la texture ricompariva da sola con
// il checkbox che diceva il contrario.
// Ritorna true se ha davvero cambiato qualcosa, cosi' il chiamante sa se
// ricompilare e se aggiornare l'UI.
bool GLWidget::setActiveMeshTextureEnabled(bool on) {
    bool changed = false;
    const bool onPart = applyToActiveMeshPart([&](MeshPart &p){
        if (!p.hasCustomTexture || p.textureEnabled == on) return;
        p.textureEnabled = on;
        // Spegnendo si ferma anche il suo orologio: un clock acceso su una
        // texture che nessuno disegna terrebbe il master su "STOP" a vuoto.
        if (!on) p.texAnimating = false;
        changed = true;
    });
    if (onPart && changed) { rebuildShader(); update(); }
    return onPart && changed;
}

// Codice della texture della parte attiva, per il DISPLAY nell'editor.
// Vuoto se non ne ha una propria o se siamo in "All".
QString GLWidget::activeMeshTextureCode() const {
    if (m_obj->activeMeshPart < 0 || !m_obj->engine) return QString();
    const std::vector<MeshPart> &parts = m_obj->engine->getMeshParts();
    if (m_obj->activeMeshPart >= (int)parts.size()) return QString();
    const MeshPart &p = parts[m_obj->activeMeshPart];
    return p.hasCustomTexture ? p.textureCode : QString();
}

// Codice della texture EFFICACE della parte attiva: quello che la mesh sta
// davvero disegnando. Vuoto se la texture e' SPENTA, anche se lo script esiste
// ancora (lo si conserva apposta: wireframe o checkbox tolto).
// E' cio' che l'EDITOR deve mostrare: activeMeshTextureCode() guarda il solo
// hasCustomTexture, quindi rimetteva in vista lo script di una texture spenta --
// e un Run l'avrebbe riapplicata di soppiatto.
QString GLWidget::activeMeshEffectiveTextureCode() const {
    if (m_obj->activeMeshPart < 0 || !m_obj->engine) return QString();
    const std::vector<MeshPart> &parts = m_obj->engine->getMeshParts();
    if (m_obj->activeMeshPart >= (int)parts.size()) return QString();
    const MeshPart &p = parts[m_obj->activeMeshPart];
    return p.effectiveTextureEnabledMulti() ? p.textureCode : QString();
}

// Orologio della parte attiva: e' cio' che i tasti Run/Stop devono MOSTRARE
// quando l'ambito e' "Mesh", allo stesso modo in cui slider e radio mostrano
// l'aspetto della parte. In "All" (nessuna parte attiva) torna false e decide
// il chiamante, che li' guarda il clock globale.
bool GLWidget::isActiveMeshTextureAnimating() const {
    if (m_obj->activeMeshPart < 0 || !m_obj->engine) return false;
    const std::vector<MeshPart> &parts = m_obj->engine->getMeshParts();
    if (m_obj->activeMeshPart >= (int)parts.size()) return false;
    return parts[m_obj->activeMeshPart].texAnimating;
}

// C'e' almeno una parte con la texture in movimento? Serve al master button:
// una texture per-mesh in moto e' attivita' a tutti gli effetti, e il master
// deve poterla fermare e farla ripartire.
bool GLWidget::anyMeshTextureAnimating() const {
    if (!m_obj->engine) return false;
    for (const MeshPart &mp : m_obj->engine->getMeshParts()) {
        // partTextureShown: una texture sospesa dal wireframe non e' in moto.
        if (mp.texAnimating && partTextureShown(mp))
            return true;
    }
    return false;
}

// Texture EFFICACE della parte attiva: propria E accesa. E' cio' che il render
// disegna davvero (vedi effectiveTextureEnabledMulti), quindi e' la condizione
// giusta ovunque serva sapere se la fascia e' texturizzata: se gli slider colore
// editano u_col1/u_col2 o la tinta, se il tasto 2D ha qualcosa da mostrare.
bool GLWidget::activeMeshTextureActive() const {
    if (m_obj->activeMeshPart < 0 || !m_obj->engine) return false;
    const std::vector<MeshPart> &parts = m_obj->engine->getMeshParts();
    if (m_obj->activeMeshPart >= (int)parts.size()) return false;
    return parts[m_obj->activeMeshPart].effectiveTextureEnabledMulti();
}

void GLWidget::setActiveMeshRenderMode(int mode) {
    // Nessuna parte selezionata ("All") o bypass attivo: e' una scelta globale.
    if (!applyToActiveMeshPart([mode](MeshPart &p){
            p.renderMode = mode;
            p.hasCustomRenderMode = true;
        })) {
        this->m_obj->renderMode = mode;
        update();
    }
    // La densita' wireframe dipende da quali parti sono in wireframe e con che
    // stride: la geometria va ricostruita.
    buildWireframeGeometry();
    update();
}

void GLWidget::clearActiveMeshRenderMode() {
    applyToActiveMeshPart([](MeshPart &p){
        p.hasCustomRenderMode = false;
        p.renderMode = 0;
    });
    buildWireframeGeometry();
    update();
}

// Rende PROPRIA di ogni parte la modalita' che sta ereditando dal globale. Non
// cambia nulla di visibile: a ogni parte si scrive esattamente il valore che
// effectiveRenderMode gia' restituiva per lei.
// A cosa serve: dall'ambito "All" un click sui radio cambia il GLOBALE, e tutte
// le parti senza modalita' propria lo seguono. Il preset "Hopf Tori Mesh Colors"
// ha globale = Phong e solo due mesh con wireframe proprio: mettendo tutto in
// wireframe da "All" le altre ereditavano il 2 e, tornando su "Mesh", la
// superficie era interamente wireframe. I dati per-mesh non erano stati persi
// (le due mesh avevano ancora il loro 2): era la BASE ereditata a essersi
// spostata sotto di loro. Congelandola prima, l'aspetto misto sopravvive.
void GLWidget::pinInheritedRenderModes() {
    if (!m_obj->engine) return;
    const int n = m_obj->engine->getMeshPartCount();
    if (n <= 1) return;              // mesh singola: nessun aspetto per-parte in gioco
    for (int k = 0; k < n; ++k) {
        MeshPart *p = m_obj->engine->mutableMeshPart(k);
        if (!p || p->hasCustomRenderMode) continue;   // chi ha gia' la sua non si tocca
        p->renderMode = m_obj->renderMode;                   // = quello che stava ereditando
        p->hasCustomRenderMode = true;
    }
    // Come in applyToActiveMeshPart: senza questo la prossima rigenerazione
    // della griglia riporterebbe le parti ai valori dello script.
    m_obj->engine->syncPartAppearance();
}

// Stesso congelamento per trasparenza e colore. Il commit che ha introdotto
// pinInheritedRenderModes riteneva che questi due non ne soffrissero, perche'
// in "All" l'aspetto proprio e' sospeso: vero per le parti che CE L'HANNO, ma
// quelle senza (alpha/colore negativi = eredita) disegnano il globale anche in
// "Mesh". Caso segnalato: multi-mesh opaca, trasparenza da "All", ritorno su
// "Mesh" -> tutte le mesh trasparenti.
void GLWidget::pinInheritedAlphas() {
    if (!m_obj->engine) return;
    const int n = m_obj->engine->getMeshPartCount();
    if (n <= 1) return;
    for (int k = 0; k < n; ++k) {
        MeshPart *p = m_obj->engine->mutableMeshPart(k);
        if (!p || p->alpha >= 0.0f) continue;
        p->alpha = m_obj->alpha;
    }
    m_obj->engine->syncPartAppearance();
}

void GLWidget::pinInheritedColors() {
    if (!m_obj->engine) return;
    const int n = m_obj->engine->getMeshPartCount();
    if (n <= 1) return;
    for (int k = 0; k < n; ++k) {
        MeshPart *p = m_obj->engine->mutableMeshPart(k);
        if (!p || p->hasCustomColor()) continue;
        // red/green/blue, non m_uboData.color: e' la tinta che una parte senza
        // colore proprio disegna anche con la texture globale accesa.
        p->colorR = m_obj->red;
        p->colorG = m_obj->green;
        p->colorB = m_obj->blue;
    }
    m_obj->engine->syncPartAppearance();
}

int GLWidget::activeMeshEffectiveRenderMode() const {
    if (m_obj->activeMeshPart < 0 || !m_obj->engine) return m_obj->renderMode;
    const auto &parts = m_obj->engine->getMeshParts();
    if (m_obj->activeMeshPart >= (int)parts.size()) return m_obj->renderMode;
    return parts[m_obj->activeMeshPart].effectiveRenderMode(m_obj->renderMode);
}

void GLWidget::setActiveMeshWireframeDensity(int uStep, int vStep) {
    // 0 = eredita; altrimenti clamp come i tasti +/- globali.
    const int u = (uStep <= 0) ? 0 : std::clamp(uStep, STEP_MIN, STEP_MAX);
    const int v = (vStep <= 0) ? 0 : std::clamp(vStep, STEP_MIN, STEP_MAX);
    if (!applyToActiveMeshPart([u,v](MeshPart &p){ p.wfStepU = u; p.wfStepV = v; })) {
        // "All": e' la densita' globale, percorso storico.
        setWireframeDensity(u > 0 ? u : m_obj->wfStepU, v > 0 ? v : m_obj->wfStepV);
        return;
    }
    buildWireframeGeometry();
    update();
}

void GLWidget::activeMeshWireframeDensity(int &uStep, int &vStep) const {
    uStep = 0; vStep = 0;
    if (m_obj->activeMeshPart < 0 || !m_obj->engine) return;
    const auto &parts = m_obj->engine->getMeshParts();
    if (m_obj->activeMeshPart >= (int)parts.size()) return;
    uStep = parts[m_obj->activeMeshPart].wfStepU;
    vStep = parts[m_obj->activeMeshPart].wfStepV;
}

// DOMINIO DELLA PARTE ATTIVA. Vedi la nota estesa in glwidget.h: qui il punto
// da tenere a mente e' che NON si passa da applyToActiveMeshPart, per due
// ragioni distinte.
//  1. Quella funzione chiama syncPartAppearance(), che ricopia l'aspetto nelle
//     parti DICHIARATE. Il dominio non e' in quella lista ed e' voluto (lo
//     script resta l'autorita'), quindi passare di li' non servirebbe a nulla.
//  2. Il dominio genera i VERTICI: cambiarlo richiede computeMesh(), non il
//     solo re-upload dell'UBO. Gli altri setter per-mesh scrivono uniform e si
//     accontentano di update().
bool GLWidget::setActiveMeshDomain(float uMin, float uMax, float vMin, float vMax) {
    if (m_obj->activeMeshPart < 0 || !m_obj->engine) return false;
    MeshPart *p = m_obj->engine->mutableMeshPart(m_obj->activeMeshPart);
    if (!p) return false;

    // Intervallo impossibile: non si applica nulla. Stessa regola di
    // updateULimits/updateVLimits per i limiti globali, che rifiutano min>=max
    // senza toccare il dominio in vigore.
    if (!(uMin < uMax) || !(vMin < vMax)) return false;

    p->uMin = uMin; p->uMax = uMax;
    p->vMin = vMin; p->vMax = vMax;

    // ...E ANCHE NELLA PARTE DICHIARATA, o la riga qui sopra non sopravvive.
    // generateParametricGrid riparte sempre da resolveMeshParts(), che
    // ricostruisce m_meshParts da m_declaredParts: scrivendo nella sola lista
    // generata, updateSurfaceData() qui sotto -- chiamato proprio per rendere
    // visibile la modifica -- la cancellerebbe prima di generare un vertice, e
    // a schermo non cambierebbe nulla.
    // Le due liste restano comunque distinte su tutto il resto: setMeshParts
    // (cioe' il Run dello script) non preserva il dominio, quindi le sezioni
    // //MESH_BEGIN continuano a essere l'autorita' e riscrivono queste
    // modifiche al primo Run.
    m_obj->engine->setDeclaredPartDomain(m_obj->activeMeshPart, uMin, uMax, vMin, vMax);

    // Rigenerazione della griglia: updateSurfaceData() rifa' i vertici di TUTTE
    // le parti (computeMesh) e riemette meshPartsChanged, che e' cio' che
    // riallinea il selettore e i campi. La chiusura per-parte viene ricalcolata
    // li' dentro: un dominio ridotto puo' aprire una cucitura prima saldata, ed
    // e' corretto che accada -- la parte non e' piu' chiusa.
    updateSurfaceData();
    return true;
}

bool GLWidget::activeMeshDomain(float &uMin, float &uMax, float &vMin, float &vMax) const {
    if (m_obj->activeMeshPart < 0 || !m_obj->engine) return false;
    const auto &parts = m_obj->engine->getMeshParts();
    if (m_obj->activeMeshPart >= (int)parts.size()) return false;
    const MeshPart &p = parts[m_obj->activeMeshPart];
    uMin = p.uMin; uMax = p.uMax;
    vMin = p.vMin; vMax = p.vMax;
    return true;
}

void GLWidget::setColor(float r, float g, float b) {
    if (applyToActiveMeshPart([r,g,b](MeshPart &p){ p.colorR=r; p.colorG=g; p.colorB=b; })) return;
    // Il globale e' la BASE delle parti che ereditano: spostandolo da "All" le
    // si congela prima (vedi pinInheritedColors). Sotto bypass no: load e reset
    // automatici devono muovere il globale senza rendere "propri" dei colori.
    if (!m_obj->meshAppearanceBypass && (r != m_obj->red || g != m_obj->green || b != m_obj->blue))
        pinInheritedColors();
    this->m_obj->red = r;
    this->m_obj->green = g;
    this->m_obj->blue = b;
    // Rimuovi l'assegnazione diretta a m_uboData qui, lo fa già il render()
    update();
}

void GLWidget::setAlpha(float a) {
    if (applyToActiveMeshPart([a](MeshPart &p){ p.alpha = a; })) return;
    // Come in setColor (vedi pinInheritedAlphas).
    if (!m_obj->meshAppearanceBypass && a != m_obj->alpha) pinInheritedAlphas();
    this->m_obj->alpha = a;
    update();
}

void GLWidget::setSpecularEnabled(bool enabled) {
    m_obj->isSpecularEnabled = enabled;
    update();
}

// INTENSITA' LUMINOSA: GLOBALE anche in ambito "Mesh".
// E' una proprieta' dell'ILLUMINAZIONE della scena, non dell'aspetto di una
// fascia: come la luce speculare, deve valere per tutta la superficie qualunque
// mesh sia selezionata. Colore e trasparenza restano invece per-mesh (li' la
// differenza fra le fasce e' il senso della feature).
// I valori lightIntensity gia' presenti nelle MeshPart non vengono cancellati:
// restano nei preset che li hanno salvati e il render continua a rispettarli;
// semplicemente lo slider non ne scrive di nuovi.
void GLWidget::setLightIntensity(float intensity) {
    this->m_obj->lightIntensity = intensity;
    update();
}

void GLWidget::setFillLight(float v) {
    m_fillLight = v;
    update();
}

void GLWidget::setShellThickness(float v) {
    m_obj->shellThickness = v;
    update();
}

void GLWidget::setBorderRadius(float r) {
    const float next = std::max(0.0f, r);
    const bool wasOn = (m_obj->borderRadius > 0.0f);
    m_obj->borderRadius = next;
    // Il codice del bordo e' nello shader solo con HAS_BORDER: acceso o spento
    // si ricompila, altrimenti basta l'uniform.
    if (wasOn != (next > 0.0f)) {
        rebuildShader();
        emit borderAvailabilityChanged();   // col bordo acceso il radio resta cliccabile
    }
    update();
}

void GLWidget::setBorderRenderMode(int mode) {
    m_obj->borderRenderMode = std::clamp(mode, 0, 2);
    update();
}

void GLWidget::adjustBorderWireStep(bool along, int delta) {
    if (along) m_obj->borderWireAlong = std::clamp(m_obj->borderWireAlong + delta, 1, kBorderWireAlongMax);
    else       m_obj->borderWireAround = std::clamp(m_obj->borderWireAround + delta, 1, kBorderWireAroundMax);
    m_obj->borderUploaded = false;   // le linee si ricostruiscono al prossimo frame
    update();
}

bool GLWidget::globalTextureActive(const SurfaceObject &o) const
{
    return o.meshAppearanceUniform && o.engine && o.engine->getMeshParts().size() > 1;
}

GLWidget::BorderStyle GLWidget::borderStyle() const {
    BorderStyle s;
    s.radius = m_obj->borderRadius;
    s.color = m_obj->borderColor;
    s.mode = m_obj->borderRenderMode;
    s.wireAlong = m_obj->borderWireAlong;
    s.wireAround = m_obj->borderWireAround;
    s.texCode = m_obj->borderTexCode;
    s.texEnabled = m_obj->borderTexEnabled;
    s.texCol1 = m_obj->borderTexCol1;
    s.texCol2 = m_obj->borderTexCol2;
    s.texZoom = m_obj->borderTexZoom;
    s.texPan = m_obj->borderTexPan;
    s.texRotation = m_obj->borderTexRotation;
    s.texLibName = m_obj->borderTexLibName;
    s.texHint = m_obj->borderTexHint;
    s.texHintSeconds = m_obj->borderTexHintSeconds;
    return s;
}

void GLWidget::setBorderStyle(const BorderStyle &s) {
    m_obj->borderColor = s.color;
    m_obj->borderRenderMode = std::clamp(s.mode, 0, 2);
    m_obj->borderWireAlong = std::clamp(s.wireAlong, 1, kBorderWireAlongMax);
    m_obj->borderWireAround = std::clamp(s.wireAround, 1, kBorderWireAroundMax);
    m_obj->borderTexCol1 = s.texCol1;
    m_obj->borderTexCol2 = s.texCol2;
    m_obj->borderTexZoom = s.texZoom;
    m_obj->borderTexPan = s.texPan;
    m_obj->borderTexRotation = s.texRotation;
    m_obj->borderTexLibName = s.texLibName;
    m_obj->borderTexHint = s.texHint.trimmed();
    m_obj->borderTexHintSeconds = s.texHintSeconds;
    m_obj->borderTimeTex = 0.0f;      // una scena nuova parte dall'inizio
    m_obj->borderUploaded = false;
    setBorderTexture(s.texCode, s.texEnabled);
    setBorderRadius(s.radius);   // ricompila solo se il bordo si accende o si spegne
}

void GLWidget::setBorderTexture(const QString &code, bool enabled) {
    m_obj->borderTexEnabled = enabled;
    if (code != m_obj->borderTexCode) {
        m_obj->borderTexCode = code;
        // Il codice e' nel fragment solo col bordo acceso.
        if (m_obj->borderRadius > 0.0f) rebuildShader();
    }
    update();
}

void GLWidget::setBorderTextureAnimating(bool on) {
    m_obj->borderTexAnimating = on;
    if (on) ensureTextureClockRunning();
}

bool GLWidget::borderSamplesImage() const {
    const QString path = imagePathInTextureCode(m_obj->borderTexCode);
    if (!path.isEmpty() && path != m_obj->surfaceImagePath) {
        const auto it = m_obj->partImages.constFind(path);
        // Non ancora caricata (lo fa il prossimo frame) conta come presente.
        if (it == m_obj->partImages.constEnd() || !it->failed) return true;
    }
    return !m_obj->surfaceImagePath.isEmpty();
}

QRhiShaderResourceBindings *GLWidget::borderBindings(const SurfaceObject &o) const {
    const QString path = imagePathInTextureCode(o.borderTexCode);
    if (!path.isEmpty()) {
        const auto it = o.partImages.constFind(path);
        if (it != o.partImages.constEnd() && it->tex && it->srb) return it->srb;
    }
    return o.bindingsDyn ? o.bindingsDyn : o.bindings;
}

void GLWidget::setHybridMarcher(bool on) {
    m_obj->hybridMarcher = on;
    update();
}

// I tasti +/- della densita' agiscono sulla mesh SELEZIONATA se ce n'e' una,
// altrimenti sullo stato globale (voce "All"): stesso schema di colore/alpha.
// La parte parte dal valore che stava gia' usando (il proprio se dichiarato,
// altrimenti il globale), cosi' il primo click non fa un salto.
// NB: lo scambio U<->V e' storico e va conservato (il tasto "U" muove wfStepV).
bool GLWidget::adjustActiveWireframeStep(bool isU, int delta) {
    MeshPart *p = nullptr;
    if (!m_obj->meshAppearanceBypass && m_obj->activeMeshPart >= 0 && m_obj->engine)
        p = m_obj->engine->mutableMeshPart(m_obj->activeMeshPart);
    if (!p) return false;

    int &partStep = isU ? p->wfStepV : p->wfStepU;
    const int fallback = isU ? m_obj->wfStepV : m_obj->wfStepU;
    const int cur = (partStep > 0) ? partStep : fallback;
    partStep = std::clamp(cur + delta, STEP_MIN, STEP_MAX);

    m_obj->engine->syncPartAppearance();
    buildWireframeGeometry();
    update();
    return true;
}

void GLWidget::increaseWireframeUDensity() {
    if (adjustActiveWireframeStep(true, -1)) return;
    if (m_obj->wfStepV > STEP_MIN) m_obj->wfStepV--;
    buildWireframeGeometry();
    update();
}

void GLWidget::decreaseWireframeUDensity() {
    if (adjustActiveWireframeStep(true, +1)) return;
    if (m_obj->wfStepV < STEP_MAX) m_obj->wfStepV++;
    buildWireframeGeometry();
    update();
}

void GLWidget::increaseWireframeVDensity() {
    if (adjustActiveWireframeStep(false, -1)) return;
    if (m_obj->wfStepU > STEP_MIN) m_obj->wfStepU--;
    buildWireframeGeometry();
    update();
}

void GLWidget::decreaseWireframeVDensity() {
    if (adjustActiveWireframeStep(false, +1)) return;
    if (m_obj->wfStepU < STEP_MAX) m_obj->wfStepU++;
    buildWireframeGeometry();
    update();
}

void GLWidget::setWireframeDensity(int uStep, int vStep) {
    // Clamp ai limiti dei tasti +/- (STEP_MIN..STEP_MAX): un preset con valori fuori
    // range o corrotto non deve produrre una geometria degenere.
    m_obj->wfStepU = std::clamp(uStep, STEP_MIN, STEP_MAX);
    m_obj->wfStepV = std::clamp(vStep, STEP_MIN, STEP_MAX);
    // Ricostruiamo solo se c'è un engine valido: al load la mesh potrebbe non essere
    // ancora pronta, nel qual caso basta aver impostato wfStepU/V (la geometria sarà
    // costruita con questi valori quando la superficie viene caricata). Vedi resetWireframeDensity.
    if (m_obj->engine) {
        buildWireframeGeometry();
        update();
    }
}

void GLWidget::resetWireframeDensity() {
    if (m_obj->wfStepU == STEP_DEF && m_obj->wfStepV == STEP_DEF) return; // già al default
    m_obj->wfStepU = STEP_DEF;
    m_obj->wfStepV = STEP_DEF;
    // Ricostruiamo la geometria wireframe solo se c'è un engine valido: chiamato anche
    // su cambio superficie/tab, quando la nuova mesh potrebbe non essere ancora pronta.
    // In quel caso basta aver riportato wfStepU/V al default: la geometria sarà costruita
    // con questi valori quando la superficie viene caricata.
    if (m_obj->engine) {
        buildWireframeGeometry();
        update();
    }
}

void GLWidget::rebuildShader()
{
    rebuildShader(*m_obj);

    // Riarmo del watchdog di performance: rebuildShader() e' l'imbuto di OGNI
    // cambio che altera il peso GPU della scena (nuovo preset/superficie/record,
    // Run script, toggle trasparenza/RM, parametri pesanti come steps). "Un
    // avviso per scena, finche' non cambiano le impostazioni": qui le
    // impostazioni sono cambiate, quindi un futuro rallentamento potra'
    // riavvisare. NON riarmato dallo stop/riavvio dei moti (vedi ramo !animating
    // in render(), da cui il reset del flag e' stato tolto apposta).
    m_perfWarnDismissed = false;
    m_perfWarnLevelMs = 0.0f;
    // Misura FRESCA per la nuova scena: senza questo azzeramento l'EMA della
    // scena PRECEDENTE sopravviveva al cambio di preset e faceva scattare a
    // vuoto la conferma trasparenza (renderingUnderHeavyLoad) al primo tocco
    // dell'alpha su un preset appena caricato. Se la scena nuova e' davvero
    // pesante l'EMA risale in 2-3 frame (peso 0.35 in salita).
    m_avgFrameMs = 16.0f;
    m_slowAccumMs = 0.0f;
    m_slowFrameRun = 0;
    m_hugeFrameRun = 0;

    update();
}

void GLWidget::rebuildShader(SurfaceObject &o)
{
    if (o.pipelineOpaque) {
        delete o.pipelineOpaque;
        o.pipelineOpaque = nullptr;
    }

    if (o.pipelineImplicit) {
        delete o.pipelineImplicit;
        o.pipelineImplicit = nullptr;
    }

    o.meshNeedsUpdate = true;
}

void GLWidget::setRecordingActive(bool on)
{
    m_isRecording = on;
    if (!on) {
        // Ritorno dall'export: il transitorio di ripristino (endHiResCapture,
        // resize dell'FBO alla dimensione a schermo, eventuale ricompilazione)
        // produce alcuni frame lenti che NON sono carico GPU reale. Su desktop
        // sono trascurabili, su mobile bastano a sforare il dwell e a far
        // ricomparire il popup SUBITO DOPO la registrazione (fuori tempo massimo).
        // Riarmiamo lo stato di MISURA e apriamo una finestra di grazia: entro
        // kPerfGraceMs il watchdog scarta ogni misura, cosi' l'INTERO transitorio
        // di ripristino (di durata variabile su mobile: puo' durare piu' frame,
        // non solo il primo) non viene scambiato per un rallentamento reale. NON
        // tocchiamo m_perfWarnDismissed: se avevamo gia' avvisato per questa scena
        // PRIMA di registrare, resta zitto.
        m_avgFrameMs = 16.0f;
        m_slowAccumMs = 0.0f;
        m_perfWarnLevelMs = 0.0f;
        m_slowFrameRun = 0;
        m_hugeFrameRun = 0;
        m_wasAnimating = false;      // -> justResumed=true: salta comunque il 1o frame
        m_perfGraceClock.start();    // apre la finestra di grazia post-export
    }
}


// ==========================================================
// TEXTURES, SCRIPTS & BACKGROUND
// ==========================================================

// IMMAGINE -> TEXTURE. Gli shader e lo schermo assumono colori sRGB, e prima
// i valori dei pixel si caricavano cosi' com'erano, ignorando il profilo colore
// del file: le foto dei telefoni recenti uscivano spente o sbiadite.
//  - Senza profilo o gia' sRGB (tutte le immagini di fabbrica): la stessa
//    conversione di sempre, pixel per pixel.
//  - Profilo SDR diverso (Display P3, Adobe RGB...): conversione colorimetrica
//    di Qt in sRGB.
//  - HDR (curva PQ o HLG, es. BT.2020 PQ dei telefoni): i codici coprono fino a
//    10000 nit e il bianco normale sta a meta' scala, quindi letti come sRGB
//    erano grigi e piatti. La conversione diretta di Qt taglia invece tutto
//    cio' che supera il bianco (nuvole bruciate: nelle foto di prova le luci
//    arrivavano a 3.9 volte il bianco). Qui: sRGB LINEARE in float (Qt tiene i
//    valori oltre 1); se il PICCO supera il bianco, la luminanza fra kKnee e il
//    picco si comprime in [kKnee, 1] con una spalla di Reinhard estesa
//    (pendenza 1 al ginocchio, 1 esatto sul picco), il colore scalato con lei;
//    poi la codifica sRGB. Un'immagine HDR che resta sotto il bianco non si
//    tocca. Il picco si misura su un campione (un pixel ogni 8 per lato, senza
//    medie): un riflesso piu' piccolo puo' sfuggire e satura, come prima.
//    A strisce, per non tenere in memoria l'intera immagine in float (16 byte
//    a pixel: 150 MB per una foto 4096x2304).
QImage GLWidget::textureImage(const QImage &img)
{
    const QColorSpace cs = img.colorSpace();
    if (!cs.isValid() || cs == QColorSpace(QColorSpace::SRgb))
        return img.convertToFormat(QImage::Format_RGBA8888);

    const QColorSpace::TransferFunction tf = cs.transferFunction();
    if (tf != QColorSpace::TransferFunction::St2084 && tf != QColorSpace::TransferFunction::Hlg) {
        const QImage out = img.convertedToColorSpace(QColorSpace(QColorSpace::SRgb), QImage::Format_RGBA8888);
        return out.isNull() ? img.convertToFormat(QImage::Format_RGBA8888) : out;
    }

    constexpr float kKnee = 0.7f;
    constexpr int kStripRows = 256;
    static const std::vector<uchar> srgbEncode = [] {
        std::vector<uchar> t(65536);
        for (int i = 0; i < 65536; ++i) {
            const float v = float(i) / 65535.0f;
            const float e = v <= 0.0031308f ? 12.92f * v : 1.055f * std::pow(v, 1.0f / 2.4f) - 0.055f;
            t[i] = uchar(std::lround(e * 255.0f));
        }
        return t;
    }();
    auto encode = [](float v) { return srgbEncode[int(std::clamp(v, 0.0f, 1.0f) * 65535.0f + 0.5f)]; };

    const QColorSpace linear(QColorSpace::Primaries::SRgb, QColorSpace::TransferFunction::Linear);
    // Il profilo si rimette esplicitamente sui pezzi (campione, strisce): la
    // conversione parte da li'.
    auto toLinear = [&](QImage part) {
        part.setColorSpace(cs);
        return part.convertedToColorSpace(linear, QImage::Format_RGBA32FPx4);
    };
    auto luminance = [](const float *p) {
        return 0.2126f * std::max(p[0], 0.0f) + 0.7152f * std::max(p[1], 0.0f) + 0.0722f * std::max(p[2], 0.0f);
    };

    float peak = 1.0f;
    {
        const QImage sample = toLinear(img.scaled(std::max(1, img.width() / 8), std::max(1, img.height() / 8),
                                                  Qt::IgnoreAspectRatio, Qt::FastTransformation));
        if (sample.isNull()) return img.convertToFormat(QImage::Format_RGBA8888);
        for (int y = 0; y < sample.height(); ++y) {
            const float *p = reinterpret_cast<const float *>(sample.constScanLine(y));
            for (int x = 0; x < sample.width(); ++x, p += 4) peak = std::max(peak, luminance(p));
        }
    }
    // Spalla in t = (lum - kKnee) / (1 - kKnee): t (1 + t / T^2) / (1 + t), che
    // vale 1 in T (il picco) e cresce sempre; con il picco al bianco T = 1 e la
    // spalla e' l'identita'.
    const float peakT = (peak - kKnee) / (1.0f - kKnee);
    const float invPeakT2 = 1.0f / (peakT * peakT);

    QImage out(img.size(), QImage::Format_RGBA8888);
    for (int y0 = 0; y0 < img.height(); y0 += kStripRows) {
        const int rows = std::min(kStripRows, img.height() - y0);
        const QImage strip = toLinear(img.copy(0, y0, img.width(), rows));
        if (strip.isNull()) return img.convertToFormat(QImage::Format_RGBA8888);
        for (int y = 0; y < rows; ++y) {
            const float *p = reinterpret_cast<const float *>(strip.constScanLine(y));
            uchar *o = out.scanLine(y0 + y);
            for (int x = 0; x < strip.width(); ++x, p += 4, o += 4) {
                const float r = std::max(p[0], 0.0f), g = std::max(p[1], 0.0f), b = std::max(p[2], 0.0f);
                const float lum = luminance(p);
                float s = 1.0f;
                if (lum > kKnee && peak > 1.0f) {
                    const float t = (lum - kKnee) / (1.0f - kKnee);
                    s = (kKnee + (1.0f - kKnee) * t * (1.0f + t * invPeakT2) / (1.0f + t)) / lum;
                }
                float rgb[3] = { r * s, g * s, b * s };
                // Un canale oltre 1 (colore saturo e luminoso, o fuori dalla
                // gamma sRGB) si taglierebbe da solo e la tinta girerebbe (cielo
                // azzurro -> ciano): il colore si avvicina al grigio della sua
                // luminanza quanto basta per rientrare, tinta e luminosita'
                // restano.
                const float shownLum = lum * s;
                const float top = std::max({ rgb[0], rgb[1], rgb[2] });
                if (top > 1.0f) {
                    const float k = shownLum < 1.0f ? (1.0f - shownLum) / (top - shownLum) : 0.0f;
                    for (float &c : rgb) c = shownLum + (c - shownLum) * k;
                }
                o[0] = encode(rgb[0]);
                o[1] = encode(rgb[1]);
                o[2] = encode(rgb[2]);
                o[3] = uchar(std::lround(std::clamp(p[3], 0.0f, 1.0f) * 255.0f));
            }
        }
    }
    return out;
}

// Qt 6 rifiuta di decodificare un'immagine che occuperebbe piu' della sua
// soglia di memoria (QImageReader::allocationLimit, 256 MB di default):
// QImage(path) tornava vuota e l'avviso parlava di file corrotto. Caso reale:
// una panoramica 14576x7100, 26 MB su disco ma 394 MB decodificata, non si
// apriva. Qui l'immagine si legge gia' RIDOTTA quando un lato supera
// kTextureImageMaxSide: il JPEG decodifica direttamente a scala ridotta, gli
// altri formati decodificano intera e poi riducono, e per loro la soglia si
// alza per la sola durata della lettura. Sotto il lato massimo nulla cambia:
// QImageReader(path).read() e' cio' che fa QImage(path), stesso formato e
// nessuna rotazione EXIF.
QImage GLWidget::readTextureImage(const QString &path, QString *reason)
{
    QImageReader reader(path);
    const QSize full = reader.size();
    const int oldLimit = QImageReader::allocationLimit();
    int limit = oldLimit;
    if (full.isValid()) {
        QSize decoded = full;
        if (std::max(full.width(), full.height()) > kTextureImageMaxSide) {
            const QSize target = full.scaled(kTextureImageMaxSide, kTextureImageMaxSide,
                                             Qt::KeepAspectRatio);
            reader.setScaledSize(target);
            // Il JPEG decodifica gia' ridotto di 1/2, 1/4 o 1/8 (il piu' forte
            // che resta sopra la misura chiesta) e poi rifinisce: la memoria e'
            // quella della decodifica ridotta, e cosi' si aprono anche le
            // panoramiche "original" da 20000-40000 pixel. Gli altri formati
            // decodificano l'immagine intera.
            const QByteArray format = reader.format();
            if (format == "jpeg" || format == "jpg") {
                int denom = 1;
                while (denom < 8 && full.width() / (denom * 2) >= target.width()
                       && full.height() / (denom * 2) >= target.height())
                    denom *= 2;
                decoded = QSize((full.width() + denom - 1) / denom, (full.height() + denom - 1) / denom);
            }
        }
        // I byte per pixel della DECODIFICA, letti dal file senza decodificarlo:
        // un PNG a 16 bit per canale si decodifica in RGBA64, 8 byte per pixel.
        // Contandone sempre 4, fra circa 5800x5800 e il doppio la stima restava
        // sotto la soglia di Qt (256 MB), la soglia non si alzava, Qt rifiutava
        // la lettura e l'avviso parlava di file corrotto.
        const QImage::Format decodedFormat = reader.imageFormat();
        const int bitsPerPixel = decodedFormat != QImage::Format_Invalid
                                     ? QImage::toPixelFormat(decodedFormat).bitsPerPixel() : 32;
        const qint64 bytesPerPixel = std::max<qint64>(4, (bitsPerPixel + 7) / 8);
        const qint64 mb = qint64(decoded.width()) * decoded.height() * bytesPerPixel / (1024 * 1024) + 1;
        if (mb > kTextureImageMaxDecodeMB) {
            if (reason)
                *reason = QStringLiteral("The image is too large: %1 x %2 pixels would need %3 MB of "
                                         "memory to decode (the limit is %4 MB). Reduce it to at most "
                                         "%5 pixels per side.")
                              .arg(full.width()).arg(full.height()).arg(mb)
                              .arg(kTextureImageMaxDecodeMB).arg(kTextureImageMaxSide);
            return {};
        }
        if (oldLimit > 0 && mb > oldLimit) limit = int(mb);
    }
    if (limit != oldLimit) QImageReader::setAllocationLimit(limit);
    QImage img = reader.read();
    if (limit != oldLimit) QImageReader::setAllocationLimit(oldLimit);
    if (img.isNull() && reason)
        *reason = QStringLiteral("The file exists but is not a readable image: it may be corrupted, "
                                 "or in a format that is not supported (%1).").arg(reader.errorString());
    return img;
}

// Il lato massimo di una texture dipende dalla GPU: 16384 sui Mac, meno su
// alcuni dispositivi mobili. readTextureImage non lo conosce (puo' girare
// prima che il QRhi esista), quindi si controlla qui, all'upload.
void GLWidget::fitToGpuTextureLimit(QRhi *rhi, QImage &img)
{
    const int maxSide = rhi ? rhi->resourceLimit(QRhi::TextureSizeMax) : 0;
    if (maxSide <= 0 || (img.width() <= maxSide && img.height() <= maxSide)) return;
    // La riduzione morbida puo' cambiare formato (premoltiplicato): si torna
    // a quello di partenza, che e' quello che l'upload si aspetta.
    const QImage::Format format = img.format();
    img = img.scaled(maxSide, maxSide, Qt::KeepAspectRatio, Qt::SmoothTransformation)
              .convertToFormat(format);
}

void GLWidget::loadTextureFromFile(const QString &f) {
    QString reason;
    QImage img = readTextureImage(f, &reason);
    if (!img.isNull()) {
        loadTextureFromImage(img);
        // Immagine VERA dell'utente (da file). Distinta dalla scacchiera che
        // MainWindow::generateTexture() disegna su CPU e carica dalla stessa
        // via: quella e' un default procedurale, non un'immagine, e non deve
        // spegnere il fallback di iChannel0 (vedi surfaceImagePath).
        m_obj->surfaceImagePath = f;
    } else {
        // Prima qui non c'era nulla: si usciva in silenzio e a schermo restava
        // la texture PRECEDENTE, che l'utente leggeva come "il preset ha la
        // texture di default". Il percorso e' gia' stato validato da chi
        // chiama (isReadableFile + Smart Path Resolver), quindi arrivare qui
        // significa che il file si apre ma non se ne ricavano pixel: formato
        // non supportato, file corrotto o immagine troppo grande (reason).
        qWarning() << "GLWidget: immagine non decodificabile:" << f << reason;
        emit textureImageLoadFailed(f, reason);
    }
}

void GLWidget::loadTextureFromImage(const QImage &img) {
    if (img.isNull()) return;

    // Caricamento da QImage: e' la via della scacchiera generata. Chi carica
    // un'immagine dell'utente passa da loadTextureFromFile, che ne scrive il
    // percorso subito dopo. Azzerarlo qui evita che una scacchiera generata DOPO
    // un'immagine continui a spacciarsi per quella.
    m_obj->surfaceImagePath.clear();

    // 1. RHI richiede formati precisi (RGBA8888), in colori sRGB
    m_obj->pendingSurfaceImage = textureImage(img).flipped(Qt::Orientations(Qt::Vertical));

    // 2. Alziamo la bandierina per il Render Loop
    m_obj->surfaceTextureNeedsUpload = true;

    rebuildShader();
    update();
}

void GLWidget::setGlobalTextureEnabled(bool enable) {
    if (m_obj->textureEnabled != enable) {
        m_obj->textureEnabled = enable;

        if (m_obj->engineMode == ModeImplicit && m_obj->pipelineImplicit) {
            m_obj->pipelineImplicit->destroy();
            delete m_obj->pipelineImplicit;
            m_obj->pipelineImplicit = nullptr;
        }

        update();
    }
}

void GLWidget::setGlobalTextureColors(const QColor& c1, const QColor& c2)
{
    m_obj->texRed1 = c1.redF();
    m_obj->texGreen1 = c1.greenF();
    m_obj->texBlue1 = c1.blueF();

    m_obj->texRed2 = c2.redF();
    m_obj->texGreen2 = c2.greenF();
    m_obj->texBlue2 = c2.blueF();

    update();
}

void GLWidget::clearTexture() {
    // Svuota l'immagine in attesa
    m_obj->pendingSurfaceImage = QImage();
    m_obj->surfaceTextureNeedsUpload = false;
    // Non c'e' piu' un'immagine dell'utente: gli script che campionano
    // iChannel0 devono tornare alla scacchiera procedurale.
    m_obj->surfaceImagePath.clear();

    // Distruzione effettiva dell'oggetto RHI rinviata al render loop: svuotare solo
    // pendingSurfaceImage NON bastava (surfaceTexture restava residente sulla GPU
    // e riaffiorava cambiando superficie / riaccendendo la texture). Il flag forza lo
    // scarico al prossimo frame, nel contesto RHI corretto.
    m_obj->surfaceTextureNeedsClear = true;

    // Al prossimo frame tornerà tutto nero/colore base se disattiviamo textureEnabled
    setGlobalTextureEnabled(false);
    update();
}

void GLWidget::setScriptCheck(bool enabled) {
    m_obj->engine->setScriptMode(enabled);
    if (enabled) m_obj->engine->setTubeMode(false);   // script e tubo si escludono
    m_obj->meshNeedsUpdate = true;
}

bool GLWidget::loadCustomShader(const QString &customCode)
{
    if (!validateAndApplyParametricShader(customCode)) {
        qWarning() << "loadCustomShader: codice non valido, non applicato:"
                   << m_lastCompilationError;
        return false;
    }
    return true;
}

void GLWidget::setCameraFov(float deg) {
    // Clamp: sotto ~20° l'immagine è un teleobiettivo inutilizzabile negli
    // interni, sopra ~110° la prospettiva rettilinea degenera ai bordi.
    m_cameraFov = qBound(20.0f, deg, 110.0f);
    update();
}

void GLWidget::setBackgroundColor(const QColor &c) {
    m_bgColor = QVector3D(c.redF(), c.greenF(), c.blueF());
    update();
}


void GLWidget::resizeEvent(QResizeEvent *e) {
    QRhiWidget::resizeEvent(e);
    emit viewResized();
}

float GLWidget::fullViewTextureWidth() const {
    if (m_fullViewAspect > 0.0f) return m_fullViewAspect;
    const QSize s = renderTarget() ? renderTarget()->pixelSize() : size();
    return s.height() > 0 ? float(s.width()) / float(s.height()) : 1.0f;
}

void GLWidget::setBackgroundTexture(const QString &path) {
    setBackgroundImage(path);
    m_bgIsScript = false;
    rebuildBackgroundShader(true, "");

    update();
}

void GLWidget::setBackgroundImage(const QString &path) {
    QImage img;

    // 1. Tenta il percorso letterale esatto fornito (es. "background.png")
    // readTextureImage e non img.load(): un'immagine molto grande si legge
    // ridotta invece di essere rifiutata dal limite di memoria di Qt.
    img = readTextureImage(path);

    // 2. Tenta la risorsa interna Qt (utile se in futuro lo metti nel .qrc)
    if (img.isNull() && !path.startsWith(":/")) {
        img = readTextureImage(":/" + path);
    }

    // 3. Tenta la cartella in cui si trova l'eseguibile (.exe o AppBundle)
    if (img.isNull()) {
        img = readTextureImage(QCoreApplication::applicationDirPath() + "/" + path);
    }

    // 4. SALVAVITA: Se l'immagine è persa, generiamo un gradiente visibile!
    if (img.isNull()) {
        qWarning() << "Warning: Failed to load background image:" << path << "- Generating fallback.";
        img = QImage(512, 512, QImage::Format_RGBA8888);
        QPainter p(&img);
        QLinearGradient grad(0, 0, 0, 512);
        grad.setColorAt(0, QColor("#1e1e1e")); // Grigio scuro in alto
        grad.setColorAt(1, QColor("#4a4a4a")); // Grigio più chiaro in basso
        p.fillRect(0, 0, 512, 512, grad);
        p.end();
    }

    // A questo punto 'img' ha SEMPRE dei pixel validi da mostrare a Vulkan
    m_pendingBackgroundImage = textureImage(img).flipped(Qt::Orientations(Qt::Vertical));

    m_backgroundTextureNeedsUpload = true;
    m_bgImagePath = path;

    update();
}

void GLWidget::setBackgroundTextureEnabled(bool enabled) {
    m_useBackgroundTexture = enabled;

    if (enabled) {
        // 1. Se dall'avvio del programma non abbiamo NESSUNA immagine in memoria,
        // carichiamo quella di default (nella working directory).
        if (m_pendingBackgroundImage.isNull() && !m_backgroundTexture) {
            setBackgroundTexture("background.png");
        }
        // 2. Altrimenti, l'immagine c'è già (es. l'ultima usata). Dobbiamo solo
        // assicurarci che la pipeline Vulkan sia pronta per disegnarla.
        else {
            if (!m_bgPipeline) {
                // Ricostruisce lo shader in base allo stato in cui l'avevamo lasciato
                rebuildBackgroundShader(!m_bgIsScript, m_bgScriptCode);
            }
            update();
        }
    } else {
        // Se stiamo spegnendo lo sfondo, basta aggiornare lo schermo
        update();
    }
}

void GLWidget::loadBackgroundScript(const QString &scriptCode) {
    m_bgScriptCode = scriptCode; // Memorizza il codice
    m_bgIsScript = true;         // Alziamo la bandierina dello script

    m_useBackgroundTexture = true;

    // Ricostruiamo la pipeline Vulkan
    rebuildBackgroundShader(false, m_bgScriptCode);

    // Diciamo allo schermo di aggiornarsi
    update();
}

void GLWidget::setTextureCode(const QString& code) {
    if (m_obj->textureCode == code) return;

    QString oldTex = m_obj->textureCode;
    m_obj->textureCode = code;

    QString fsSource = createImplicitFragmentShader(*m_obj);
    QShaderBaker baker;
    baker.setSourceString(fsSource.toUtf8(), QShader::FragmentStage);
    baker.setGeneratedShaderVariants({QShader::StandardShader});
    baker.setGeneratedShaders({ {QShader::SpirvShader, QShaderVersion(100)} });

    QShader shader = baker.bake();
    if (!shader.isValid()) {
        // Stessa regola di setDisplacementCode: TOGLIERE la texture non puo'
        // essere la causa dell'errore, e' il resto dello shader RM a non
        // compilare in questo istante (load di un record parametrico, equazione
        // implicita gia' svuotata). Col rollback il motore si teneva la texture
        // del record RM aperto prima mentre il campo diceva vuoto (trovato dal
        // test degli scenari). Il vuoto si registra sempre.
        if (code.trimmed().isEmpty()) {
            if (m_obj->engineMode != ModeImplicit && m_obj->pipelineImplicit) {
                m_obj->pipelineImplicit->destroy();
                delete m_obj->pipelineImplicit;
                m_obj->pipelineImplicit = nullptr;
            }
            return;
        }
        m_obj->textureCode = oldTex;
        return;
    }

    if (m_obj->pipelineImplicit) {
        m_obj->pipelineImplicit->destroy();
        delete m_obj->pipelineImplicit;
        m_obj->pipelineImplicit = nullptr;
    }
    update();
}

void GLWidget::setDisplacementCode(const QString& code) {
    if (m_obj->displacementCode == code) return;

    QString oldDisp = m_obj->displacementCode;
    m_obj->displacementCode = code;

    QString fsSource = createImplicitFragmentShader(*m_obj);
    QShaderBaker baker;
    baker.setSourceString(fsSource.toUtf8(), QShader::FragmentStage);
    baker.setGeneratedShaderVariants({QShader::StandardShader});
    baker.setGeneratedShaders({ {QShader::SpirvShader, QShaderVersion(100)} });

    QShader shader = baker.bake();
    if (!shader.isValid()) {
        // TOGLIERE il rilievo non puo' essere la causa dell'errore: e' il resto
        // dello shader RM a non compilare in questo istante -- tipicamente al
        // load di un record PARAMETRICO, con l'equazione implicita gia'
        // svuotata. Col rollback il motore si teneva il rilievo del record RM
        // aperto prima mentre il campo diceva vuoto (trovato dal test degli
        // scenari). Il vuoto si registra sempre; la pipeline RM si scarta solo
        // fuori dal Ray Marching (li' non si disegna, e al rientro si ricostruisce
        // da capo): in RM resta quella in uso fino al prossimo apply valido.
        if (code.trimmed().isEmpty()) {
            if (m_obj->engineMode != ModeImplicit && m_obj->pipelineImplicit) {
                m_obj->pipelineImplicit->destroy();
                delete m_obj->pipelineImplicit;
                m_obj->pipelineImplicit = nullptr;
            }
            return;
        }
        m_obj->displacementCode = oldDisp;
        return;
    }

    if (m_obj->pipelineImplicit) {
        m_obj->pipelineImplicit->destroy();
        delete m_obj->pipelineImplicit;
        m_obj->pipelineImplicit = nullptr;
    }
    update();
}

// ==========================================================
// 2D FLAT VIEW
// ==========================================================

// Fissa sul destinatario corrente zoom/pan/rotazione 2D.
// Va chiamata a OGNI modifica, non solo all'uscita dalla vista 2D: finche' la
// trasformazione vive solo nel buffer di lavoro (m_flatZoom/m_flatPan/
// m_flatRotation) appartiene alla vista, non a cio' che si sta editando.
// Scrivendola subito nella parte, hasCustomTexTransform() diventa vero e il ramo
// per-parte del loop UBO la rimette al suo posto.
// Il destinatario e' la parte attiva, o lo stato GLOBALE in ambito "All": sono i
// due casi che il render sa disegnare (vedi flatEditingGlobal e il clamp del
// quad 2D), e vanno tenuti allineati o il mouse scrive dove nessuno legge.
// NB: NON si richiede hasCustomTexture. Due mesh possono avere LA STESSA texture
// e volerla a scale diverse: la trasformazione e' una proprieta' della parte, non
// dello script. Con quel requisito una fascia senza texture propria restava
// agganciata allo zoom globale e si ridimensionava insieme alle altre.
// Solo per la texture di SUPERFICIE (m_flatViewTarget 0): il target 1 e' lo
// sfondo, che ha i propri m_bgZoom/m_bgPan/m_bgRotation ed e' unico.
void GLWidget::commitFlatTransformToActivePart() {
    if (m_flatViewTarget != 0) return;

    // AMBITO "ALL" (nessuna parte selezionata): si sta regolando la texture
    // della SUPERFICIE, quindi la trasformazione appartiene allo stato globale.
    // Senza questo ramo, in "All" il mouse muoveva solo il buffer di lavoro e
    // l'inquadratura si perdeva uscendo dalla vista 2D.
    if (m_obj->activeMeshPart < 0) {
        m_obj->globalTexZoom = m_flatZoom;
        m_obj->globalTexPan = m_flatPan;
        m_obj->globalTexRotation = m_flatRotation;
        return;
    }

    if (!m_obj->engine) return;
    MeshPart *p = m_obj->engine->mutableMeshPart(m_obj->activeMeshPart);
    if (!p) return;
    p->texZoom = m_flatZoom;
    p->texPanX = m_flatPan.x();
    p->texPanY = m_flatPan.y();
    p->texRotation = m_flatRotation;
    m_obj->engine->syncPartAppearance();
}

// Trasformazione 2D della parte attiva, impostata da FUORI la vista 2D: serve a
// chi APPLICA una texture per darle l'inquadratura salvata nel suo preset
// (zoom/pan/rotation del JSON), come il ramo globale fa con setFlatZoom & C.
// Senza, la fascia si teneva la manipolazione della texture PRECEDENTE e ogni
// texture nuova nasceva gia' zoomata/ruotata.
// Aggiorna anche il buffer di lavoro se la parte e' quella in editing 2D, o la
// vista continuerebbe a mostrare la vecchia inquadratura.
bool GLWidget::setActiveMeshTexTransform(float zoom, const QVector2D &pan, float rotation) {
    const bool onPart = applyToActiveMeshPart([&](MeshPart &p){
        p.texZoom = zoom;
        p.texPanX = pan.x();
        p.texPanY = pan.y();
        p.texRotation = rotation;
    });
    if (!onPart) return false;
    if (m_isFlatView && m_flatViewTarget == 0) {
        m_flatZoom = zoom;
        m_flatPan = pan;
        m_flatRotation = rotation;
    }
    update();
    return true;
}

bool GLWidget::setActiveMeshTextureLibName(const QString &name) {
    return applyToActiveMeshPart([&](MeshPart &p){ p.textureLibName = name.trimmed(); });
}

// Carica nei membri globali la trasformazione della parte attiva, cosi' la vista
// 2D parte dall'inquadratura di QUELLA mesh e non da quella dell'ultima toccata.
// Una parte che non ne ha ancora una eredita quella corrente (non si azzera:
// sarebbe un salto visivo a ogni cambio di fascia).
void GLWidget::loadFlatTransformFromActivePart() {
    if (m_flatViewTarget != 0) return;

    // AMBITO "ALL": il buffer di lavoro parte dalla trasformazione GLOBALE, che
    // e' quella che si sta per regolare.
    if (m_obj->activeMeshPart < 0) {
        m_flatZoom = m_obj->globalTexZoom;
        m_flatPan = m_obj->globalTexPan;
        m_flatRotation = m_obj->globalTexRotation;
        return;
    }

    if (!m_obj->engine) return;
    const std::vector<MeshPart> &parts = m_obj->engine->getMeshParts();
    if (m_obj->activeMeshPart >= (int)parts.size()) return;
    const MeshPart &p = parts[m_obj->activeMeshPart];
    // Una parte senza trasformazione propria parte da quella GLOBALE, che e'
    // esattamente cio' che sta ereditando e disegnando: cosi' il primo
    // trascinamento non fa un salto.
    if (p.hasCustomTexTransform()) {
        m_flatZoom = p.texZoom;
        m_flatPan = QVector2D(p.texPanX, p.texPanY);
        m_flatRotation = p.texRotation;
    } else {
        m_flatZoom = m_obj->globalTexZoom;
        m_flatPan = m_obj->globalTexPan;
        m_flatRotation = m_obj->globalTexRotation;
    }
}

void GLWidget::setFlatView(bool active) {
    const bool wasFlat = m_isFlatView;
    m_isFlatView = active;

    if (!m_isFlatView) {
        // USCITA DALLA VISTA 2D: fissa sulla parte quanto regolato col mouse.
        if (wasFlat) commitFlatTransformToActivePart();
        buildWireframeGeometry();
    }
    else {
        // INGRESSO in vista 2D: si edita la texture della parte selezionata,
        // quindi si riparte dalla SUA trasformazione, non da quella globale
        // (altrimenti la texture apparirebbe con lo zoom di un'altra mesh).
        loadFlatTransformFromActivePart();
    }

    m_obj->meshNeedsUpdate = true;
    update();
}

// NB: i getter espongono il BUFFER DI LAVORO, non lo stato globale. Li usa
// inputhandler per il trascinamento incrementale (legge, somma, riscrive) e
// devono quindi riflettere cio' che il mouse sta muovendo sul destinatario
// corrente. Per la persistenza esistono i globalTex*() (vedi glwidget.h), che
// salvano l'inquadratura della texture di SUPERFICIE.
// BERSAGLIO 2 = TEXTURE DEL BORDO: come lo sfondo, i valori sono direttamente
// quelli della texture del bordo (m_borderTex*), senza buffer di lavoro -- il
// bordo ha un'inquadratura sola, e il blocco di uniform del bordo la legge da
// li' (vedi la scrittura dei blocchi del bordo in render).
float GLWidget::getFlatZoom() const {
    if (m_flatViewTarget == 1) return backgroundZoom();
    if (m_flatViewTarget == 2) return m_obj->borderTexZoom;
    return m_flatZoom;
}

void GLWidget::setFlatZoom(float z) {
    if (m_flatViewTarget == 1) { // 1 = Sfondo
        m_bgZoom = std::clamp(z, 0.001f, 1000.0f);
    } else if (m_flatViewTarget == 2) { // 2 = Bordo
        m_obj->borderTexZoom = std::clamp(z, 0.001f, 1000.0f);
    } else { // 0 = Superficie
        m_flatZoom = std::clamp(z, 0.001f, 1000.0f);
        commitFlatTransformToActivePart();
    }
    update();
}

float GLWidget::getFlatRotation() const {
    if (m_flatViewTarget == 1) return backgroundRotation();
    if (m_flatViewTarget == 2) return m_obj->borderTexRotation;
    return m_flatRotation;
}

void GLWidget::setFlatRotation(float angle) {
    if (m_flatViewTarget == 1) {
        m_bgRotation = angle;
    } else if (m_flatViewTarget == 2) {
        m_obj->borderTexRotation = angle;
    } else {
        m_flatRotation = angle;
        commitFlatTransformToActivePart();
    }
    update();
}

void GLWidget::addFlatRotation(float angle) {
    setFlatRotation(getFlatRotation() + angle);
}

void GLWidget::rotateFlat90() {
    if (m_flatViewTarget == 1) { // Sfondo
        m_bgRotation += 90.0f;
    } else if (m_flatViewTarget == 2) { // Bordo
        m_obj->borderTexRotation += 90.0f;
    } else { // Superficie
        m_flatRotation += 90.0f;
        commitFlatTransformToActivePart();
    }

    // Rotazione voluta dall'utente (clic secco o tap in 2D), e la rotazione e'
    // contenuto del file texture. Il segnale va emesso QUI e non dai chiamanti:
    // il clic secco non passa da mouseReleaseEvent (che emette solo dopo un
    // trascinamento) ne' dal ramo touch (takeTouchMovedView esclude il tap),
    // quindi restava l'unica trasformazione 2D che non marcava nulla.
    emit userMovedView();

    update();
}

QVector2D GLWidget::getFlatPan() const {
    if (m_flatViewTarget == 1) return backgroundPan();
    if (m_flatViewTarget == 2) return m_obj->borderTexPan;
    return m_flatPan;
}

void GLWidget::setFlatPan(float x, float y) {
    if (m_flatViewTarget == 1) {
        m_bgPan = QVector2D(x, y);
    } else if (m_flatViewTarget == 2) {
        m_obj->borderTexPan = QVector2D(x, y);
    } else {
        m_flatPan = QVector2D(x, y);
        commitFlatTransformToActivePart();
    }
    update();
}

// SOLA IMMAGINE: il codice di una fascia o del bordo che, tolti i tag //IMG:,
// e' vuoto. Lo shader allora campiona l'immagine (la funzione di default di
// buildTextureFunction, dominio stirato sulla vista) invece di eseguire uno
// script. Una sola sede per il generatore e per la vista 2D (flatTextureIsScript).
static bool textureCodeIsImageOnly(const QString &code)
{
    static const QRegularExpression imgTagRe(R"(^\s*//IMG:.*$\n?)", QRegularExpression::MultilineOption);
    QString logic = code;
    logic.remove(imgTagRe);
    return logic.trimmed().isEmpty();
}

// Come sceglie createFragmentShaderSource: lo sfondo ha il suo flag; il bordo
// il suo codice; la superficie il codice della fascia attiva se ne ha uno
// proprio e le texture per fascia valgono (ambito Mesh, il dispatcher), se no
// quello globale, che e' uno script se non e' vuoto.
bool GLWidget::flatTextureIsScript() const
{
    if (m_flatViewTarget == 1) return m_bgIsScript;
    if (m_flatViewTarget == 2) return !textureCodeIsImageOnly(m_obj->borderTexCode);
    if (m_obj->engine && !m_obj->meshAppearanceUniform && m_obj->activeMeshPart >= 0) {
        const std::vector<MeshPart> &parts = m_obj->engine->getMeshParts();
        if (m_obj->activeMeshPart < int(parts.size())) {
            const QString &code = parts[m_obj->activeMeshPart].textureCode;
            if (!code.trimmed().isEmpty()) return !textureCodeIsImageOnly(code);
        }
    }
    return !m_obj->customFragmentCode.isEmpty();
}

// LO SCORRIMENTO 2D: la texture segue il puntatore. Nello shader (helpers di
// buildTextureFunction, sfondo compreso) il punto c del dominio, centrato,
// legge la texture in uv = R(rotazione) c / zoom + 0.5 + pan / 2: perche' cio'
// che stava in c vada in c + e il pan cambia di -2 R e / zoom. Il dominio e'
// alto 1 sulla vista (la y sale) e largo fullViewTextureWidth per uno script,
// 1 per un'immagine. Prima il pan cresceva di 0.002 / zoom per pixel, nei
// soli assi dello schermo: giusto solo con la vista alta 1000 pixel e la
// texture dritta; ruotata, scorreva di traverso.
bool GLWidget::panFlatOnScreen(float dx, float dy)
{
    if (!m_isFlatView || width() <= 0 || height() <= 0 || (dx == 0.0f && dy == 0.0f)) return false;
    const float zoom = getFlatZoom();
    if (!(zoom > 0.0f)) return false;
    const float domainWidth = flatTextureIsScript() ? fullViewTextureWidth() : 1.0f;
    const float ex = dx * domainWidth / float(width());
    const float ey = -dy / float(height());
    const float a = qDegreesToRadians(getFlatRotation());
    const float c = std::cos(a), s = std::sin(a);
    const float k = -2.0f / zoom;
    const QVector2D pan = getFlatPan();
    setFlatPan(pan.x() + k * (ex * c - ey * s), pan.y() + k * (ex * s + ey * c));
    return true;
}


// ==========================================================
// CAMERA 3D & 4D STATE
// ==========================================================

void GLWidget::set4DLighting(bool enable) {

    m_obj->engine->set4DLighting(enable);
    m_obj->meshNeedsUpdate = true;
    update();
}

void GLWidget::setLightingMode4D(int mode) {

    if (mode == 0) {
        m_lightingMode4D = 1; // Radial
    } else if (mode == 1) {
        m_lightingMode4D = 2; // Observer
    } else {
        m_lightingMode4D = 3; // Slice
    }

    m_obj->meshNeedsUpdate = true;
    update();
}

bool GLWidget::is4DActive(const SurfaceObject &o) const {
    return o.engine && o.engine->is4DLightingEnabled();
}

void GLWidget::setRotation4D(float o, float p, float ps) {
    setShownAngles4D(*m_obj, o, p, ps);
    update();
}

QVector3D GLWidget::shownAngles4D(const SurfaceObject &o) const
{
    if (isEnvironment(o)) return QVector3D(o.omega, o.phi, o.psi);
    return QVector3D(o.omega + m_viewOmega, o.phi + m_viewPhi, o.psi + m_viewPsi);
}

void GLWidget::setShownAngles4D(SurfaceObject &o, float omega, float phi, float psi)
{
    if (isEnvironment(o)) {
        o.omega = omega; o.phi = phi; o.psi = psi;
        return;
    }
    o.omega = omega - m_viewOmega;
    o.phi = phi - m_viewPhi;
    o.psi = psi - m_viewPsi;
}

void GLWidget::beginPathHandoff()
{
    m_handoffPos = m_cameraPos;
    if (curvedSpace()) {
        // Nella scena curva (H3, S3) si parte dalla sua camera, scritta come la
        // consegna un path (setCurvedCameraLookAt): posizione come vettore dal
        // centro, bersaglio un punto sulla geodetica di vista (la direzione e'
        // esatta), alto nel riferimento portato dall'origine.
        const Curved::Space space = curvedGeometry();
        const double k = curvedK();
        const Space4::Vec3 p = space.logAtOrigin(curvedCamera() * Curved::Space::origin());
        const Space4::Vec3 q = space.logAtOrigin(curvedCamera() * space.expAtOrigin({0.0, 0.0, -0.05}));
        m_handoffPos = QVector3D(float(p.x / k), float(p.y / k), float(p.z / k));
        m_handoffTarget = QVector3D(float(q.x / k), float(q.y / k), float(q.z / k));
        m_handoffUp = curvedCameraRotation().mapVector(QVector3D(0.0f, 1.0f, 0.0f));
        m_handoffRoll = 0.0f;
    } else if (m_isPathFollowing) {
        m_handoffTarget = m_pathTarget;
        m_handoffUp     = m_pathUp;
        m_handoffRoll   = m_pathRoll;
    } else {
        // Camera libera: ricostruiamo target/up con lo stesso modello del render()
        float radYaw = m_cameraYaw * M_PI / 180.0f;
        float radPitch = m_cameraPitch * M_PI / 180.0f;
        QVector3D front(std::sin(radYaw) * std::cos(radPitch),
                        std::sin(radPitch),
                        -std::cos(radYaw) * std::cos(radPitch));
        QMatrix4x4 rollMat;
        rollMat.rotate(m_cameraRoll, 0.0f, 0.0f, 1.0f);
        m_handoffTarget = m_cameraPos + front;
        m_handoffUp     = rollMat.map(QVector3D(0.0f, 1.0f, 0.0f));
        m_handoffRoll   = 0.0f;   // il roll libero e' gia' dentro l'up
    }
    m_handoffObserver = m_observerPos;
    m_handoffCam4D    = m_cameraPos4D;
    m_pathHandoffK = 0.0f;
    m_pathHandoffActive = true;
}

float GLWidget::advancePathHandoff()
{
    m_pathHandoffK += 0.025f;          // ~1.2 s a un tick ogni 30 ms
    if (m_pathHandoffK >= 1.0f) {
        m_pathHandoffK = 1.0f;
        m_pathHandoffActive = false;
    }
    float k = m_pathHandoffK;
    return k * k * (3.0f - 2.0f * k);  // smoothstep
}

// L'alto della posa grezza del path 3D, prima del riferimento e del rollio.
static const QVector3D kRawPathUp(0.0f, 0.0f, 1.0f);

void GLWidget::setCameraPosAndDirection3D(const QVector3D& pos, const QVector3D& targetPoint, float roll)
{
    // La posa GREZZA del path: se c'e' un riferimento (cameraPathFrame) il
    // render la riporta in quello a ogni fotogramma (refreshFramedCamera).
    m_rawPathPos = pos;
    m_rawPathTarget = targetPoint;
    m_rawPathRoll = roll;
    m_rawPathValid = true;
    applyCameraPathPose(true);
    update();
}

void GLWidget::applyCameraPathPose(bool fromTick)
{
    QVector3D finalPos = m_rawPathPos;
    QVector3D finalTarget = m_rawPathTarget;
    // 1. RIPRISTINA L'UP VECTOR ORIGINALE
    QVector3D finalUp = kRawPathUp;
    // NEL RIFERIMENTO DI UN OGGETTO (cameraPathFrame): posizione, bersaglio e
    // alto del path letti dal suo centro, girati come lui, e riscritti dal
    // centro della scena (framePathPose, esatta anche in H3): da qui in poi
    // tutto come senza riferimento, passaggio graduale compreso.
    if (cameraPathFramed()) framePathPose(finalPos, finalTarget, finalUp);
    // 2. IL VERO FIX PER RHI: INVERTI IL ROLLIO
    float rollDeg = qRadiansToDegrees(m_rawPathRoll);

    // Handoff dal path 4D: nei primi tick la camera scivola dalla vista
    // catturata al click a quella del path, invece di teletrasportarsi. Avanza
    // solo col tick del path: la ripresa al render (refreshFramedCamera) non
    // gira durante il passaggio.
    if (fromTick && m_pathHandoffActive) {
        float k = advancePathHandoff();
        finalPos    = m_handoffPos    * (1.0f - k) + finalPos    * k;
        finalTarget = m_handoffTarget * (1.0f - k) + finalTarget * k;
        finalUp     = m_handoffUp     * (1.0f - k) + finalUp     * k;
        if (finalUp.lengthSquared() > 1e-6f) finalUp.normalize();
        else finalUp = QVector3D(0.0f, 0.0f, 1.0f);
        rollDeg     = m_handoffRoll * (1.0f - k) + rollDeg * k;
    }

    m_cameraPos = finalPos;
    m_pathTarget = finalTarget;
    m_isPathFollowing = true;
    m_pathUp = finalUp;
    m_pathRoll = rollDeg;
    // In H3 e in S3 la stessa posa muove la camera dello spazio.
    if (curvedSpace()) setCurvedCameraLookAt(finalPos, finalTarget, finalUp, rollDeg);
    // Cio' che si e' scritto: se al prossimo render la camera e' cambiata,
    // l'ha mossa qualcun altro (refreshFramedCamera).
    m_framedSetPos = m_cameraPos;
    m_framedSetTarget = m_pathTarget;
    m_framedSetUp = m_pathUp;
    m_framedSetRoll = m_pathRoll;
    m_framedSetCurved = curvedCamera();
}

void GLWidget::setCameraFrom4DVectors(const QVector4D &pos4D, const QVector4D &target4D, const QVector4D &up4D)
{
    // La camera e' del path 4D: la posa del path 3D non va piu' ripresa.
    m_rawPathValid = false;
    // 1. GESTIONE OSSERVATORE
    QVector4D safeObserverPos = pos4D;
    safeObserverPos.setW(pos4D.w() + 5.0f);

    // (assegnati in fondo: durante l'handoff dal path 3D anche osservatore e
    // camera 4D vengono fusi, altrimenti la proiezione 4D->3D della superficie
    // scatterebbe pur con la camera in blend)

    // 2. PROIEZIONE DELLA POSIZIONE
    QVector3D pos3D = projectPoint4Dto3D(pos4D);
    QVector3D target3D = projectPoint4Dto3D(target4D);

    // 3. CALCOLO VETTORE UP "VISIVO"
    QVector4D upTip4D = pos4D + up4D;
    QVector3D upTip3D = projectPoint4Dto3D(upTip4D);

    // Il vettore UP 3D è la differenza tra punta e base
    QVector3D finalUp3D = (upTip3D - pos3D);

    // 4. GESTIONE SINGOLARITÀ
    if (finalUp3D.lengthSquared() < 0.0001f) {
        finalUp3D = m_pathUp;
    } else {
        finalUp3D.normalize();
    }

    // 5. ANTI-FLIP VISIVO: l'alto del path cambia verso passando da una
    // posizione degenere, e la camera non deve ribaltarsi: si tiene quello piu'
    // vicino all'alto del fotogramma prima. DOPO UN SALTO DELLE EQUAZIONI
    // (markPathUpJump) il fotogramma prima e' di un'altra traiettoria, e un
    // rovesciamento preso su quella non ha senso su questa: l'alto e' quello
    // del path, come alla partenza, per DUE fotogrammi (la proiezione usa
    // l'osservatore del fotogramma prima, assegnato in fondo, e il salto
    // finisce di arrivare a schermo al secondo). Confrontando, togliere
    // gamma = t a Klein Racing (che a meta' giro rovescia l'alto del path)
    // lasciava la camera capovolta, e il moto pareva girare al contrario.
    if (m_isFirstPathRun) {
        m_lastValidUp = finalUp3D;
        m_isFirstPathRun = false;
        m_pathUpJumpFrames = 0;
    } else if (m_pathUpJumpFrames > 0) {
        m_lastValidUp = finalUp3D;
        --m_pathUpJumpFrames;
    } else {
        if (QVector3D::dotProduct(finalUp3D, m_lastValidUp) < 0.0f) {
            finalUp3D = -finalUp3D;
        }
        m_lastValidUp = finalUp3D;
    }

    // 5b. HANDOFF dal path 3D: scivolata dalla vista catturata al click a
    // quella del path (l'anti-flip sopra resta sul vettore puro del path).
    QVector3D dispUp = finalUp3D;
    float rollDeg = 0.0f;
    QVector4D newObserver = safeObserverPos;
    QVector4D newCam4D = pos4D;
    if (m_pathHandoffActive) {
        float k = advancePathHandoff();
        pos3D    = m_handoffPos    * (1.0f - k) + pos3D    * k;
        target3D = m_handoffTarget * (1.0f - k) + target3D * k;
        dispUp   = m_handoffUp     * (1.0f - k) + dispUp   * k;
        if (dispUp.lengthSquared() > 1e-6f) dispUp.normalize();
        else dispUp = finalUp3D;
        rollDeg     = m_handoffRoll * (1.0f - k);   // il 4D lavora a roll 0
        newObserver = m_handoffObserver * (1.0f - k) + safeObserverPos * k;
        newCam4D    = m_handoffCam4D    * (1.0f - k) + pos4D           * k;
    }

    m_pathUp = dispUp;
    m_observerPos = newObserver;
    m_cameraPos4D = newCam4D;

    // 6. APPLICAZIONE
    m_cameraPos = pos3D;
    m_pathTarget = target3D;
    m_isPathFollowing = true;
    m_pathRoll = rollDeg;

    m_view.setToIdentity();
    m_view.lookAt(pos3D, target3D, dispUp);
    // In H3 e in S3 la stessa posa muove la camera dello spazio.
    if (curvedSpace()) setCurvedCameraLookAt(pos3D, target3D, dispUp, rollDeg);

    update();
}

// --- LA SCENA CURVA: IPERBOLICA (H3) E SFERICA (S3) ---
// Lunghezze in raggi di curvatura: curvedK() per unita' della scena
// (setCurvatureRadius). Le costruzioni della camera sono quelle di
// curvedspace.h, una volta per i due spazi; qui la camera accesa.
// Oltre questa distanza dal centro (in raggi) la camera di H3 non va
// (Curved::Space::maxCameraDistance). La usa anche il volo della guida libera.
[[maybe_unused]] static constexpr double kH3MaxCameraDistance = Curved::kH3MaxCameraDistance;
static Space4::Vec4 curvedOrigin() { return Curved::Space::origin(); }

double GLWidget::maxHyperbolicCameraDistance() { return kH3MaxCameraDistance; }

void GLWidget::setDriveCurvedCamera(const Space4::Matrix &camera)
{
    curvedCameraRef() = curvedGeometry().renormalized(camera);
    update();
}

void GLWidget::setHyperbolicSpace(bool on)
{
    if (m_hyperbolic == on) return;
    m_hyperbolic = on;
    // Lo sfondo si ricompone (HYPERBOLIC_SKY entra o esce): render() lo rifa'.
    if (m_bgPipeline) {
        delete m_bgPipeline;
        m_bgPipeline = nullptr;
    }
    // Un oggetto gia' compilato si ricompila col ramo dello spazio nuovo
    // (HYPERBOLIC: createImplicitFragmentShader per il ray marching,
    // createVertexShaderSource e il fragment per le mesh): un ray marching di
    // una scena H3 riaperta da file, entrato prima che lo spazio diventi H3, e
    // ogni oggetto quando una scena avviata cambia spazio (switchSceneSpace).
    // Prima solo il ray marching: le mesh di una scena aperta da file non
    // avevano ancora pipeline, e un cambio di spazio a scena piena non c'era.
    for (const auto &obj : m_objects)
        if (obj->pipelineOpaque || obj->pipelineImplicit) rebuildShader(*obj);
    // La cella della camera si ricerca dalla centrale (la camera e' li' o
    // vicino). Le impostazioni del reticolo sono della scena, non dello spazio:
    // le rimette ai default MainWindow::setSceneSpace (resetSceneLattice) a
    // ogni scena che comincia o finisce, e il cambio di spazio non le tocca.
    m_h3LatticeCell = H3::Matrix::identity();
    // Ogni scena H3 parte dal raggio di default, con la camera d'avvio come
    // quella euclidea: a 4 unita' dal centro lungo +z, rivolta verso di lui.
    m_h3RadiiPerSceneUnit = 1.0 / kH3DefaultCurvatureRadius;
    m_h3Camera = H3::translation({0.0, 0.0, 4.0 * m_h3RadiiPerSceneUnit});
    // ...ed e' la camera a cui la riporta il RESET View (hyperbolicStartCamera).
    m_h3StartCamera = m_h3Camera;
    m_h3StartRadiiPerSceneUnit = m_h3RadiiPerSceneUnit;
    m_vol.failed = false;   // il volume ha i programmi dello spazio (glwidget_volume.cpp): si riprova
    update();
}

void GLWidget::setSphericalSpace(bool on)
{
    if (m_spherical == on) return;
    m_spherical = on;
    // Come entrando in H3 (setHyperbolicSpace): un oggetto gia' compilato si
    // ricompila col ramo dello spazio nuovo (SPHERICAL), ogni volta che una
    // scena entra o esce da S3.
    for (const auto &obj : m_objects)
        if (obj->pipelineOpaque || obj->pipelineImplicit) rebuildShader(*obj);
    // Ogni scena S3 parte dal raggio di default, con la camera d'avvio come
    // quella euclidea: a 4 unita' dal centro lungo +z, rivolta verso di lui.
    m_s3RadiiPerSceneUnit = 1.0 / kS3DefaultCurvatureRadius;
    m_s3Camera = S3::translation({0.0, 0.0, 4.0 * m_s3RadiiPerSceneUnit});
    // ...ed e' la camera a cui la riporta il RESET View (curvedStartCamera).
    m_s3StartCamera = m_s3Camera;
    m_s3StartRadiiPerSceneUnit = m_s3RadiiPerSceneUnit;
    // ...dalla nebbia di default e dal {4,3,3} diviso in 3 (il meno fitto che
    // dalla camera d'avvio si vede), e con la carta ortogonale sulle due palle
    // intere.
    m_s3ChartZoom = 1.0;
    m_s3ChartCentre = QVector2D();
    m_s3ChartSlide = Space4::Matrix::identity();
    m_s3FogDensity = kS3DefaultFogDensity;
    m_s3Tiling = S3::Tiling::Cubes8;
    m_s3Subdivisions = kS3DefaultLatticeSubdivisions;
    m_vol.failed = false;   // il volume ha i programmi dello spazio (glwidget_volume.cpp): si riprova
    update();
}

void GLWidget::setSphericalFogDensity(double density)
{
    m_s3FogDensity = std::clamp(density, 0.0, kS3MaxFogDensity);
    update();
}

// IL RAGGIO DI CURVATURA di uno spazio (k raggi per unita' della scena): la
// camera resta dov'e' in unita' della scena, come gli oggetti.
static void rescaleCurvedCamera(const Curved::Space &space, Space4::Matrix &camera, double &k, double radius)
{
    const double toK = 1.0 / radius;
    if (toK == k) return;
    camera = Curved::rescaledCamera(space, camera, k, toK);
    k = toK;
}

void GLWidget::setHyperbolicCurvatureRadius(double radius)
{
    rescaleCurvedCamera(Curved::Space(Curved::Geometry::Hyperbolic), m_h3Camera, m_h3RadiiPerSceneUnit, radius);
    update();
}

void GLWidget::setCurvatureRadius(double radius)
{
    if (!m_spherical) {
        setHyperbolicCurvatureRadius(radius);
        return;
    }
    rescaleCurvedCamera(curvedGeometry(), m_s3Camera, m_s3RadiiPerSceneUnit, radius);
    update();
}

// La camera d'apertura col raggio di adesso: quella scritta col raggio di
// allora, riportata dov'era in unita' della scena.
static Space4::Matrix startCameraNow(const Curved::Space &space, const Space4::Matrix &start, double startK, double k)
{
    return startK == k ? start : Curved::rescaledCamera(space, start, startK, k);
}

H3::Matrix GLWidget::hyperbolicStartCamera() const
{
    return startCameraNow(Curved::Space(Curved::Geometry::Hyperbolic), m_h3StartCamera, m_h3StartRadiiPerSceneUnit,
                          m_h3RadiiPerSceneUnit);
}

Space4::Matrix GLWidget::curvedStartCamera() const
{
    if (!m_spherical) return hyperbolicStartCamera();
    return startCameraNow(curvedGeometry(), m_s3StartCamera, m_s3StartRadiiPerSceneUnit, m_s3RadiiPerSceneUnit);
}

void GLWidget::setCurvedStart(const Space4::Matrix &start)
{
    if (m_spherical) {
        m_s3StartCamera = start;
        m_s3StartRadiiPerSceneUnit = m_s3RadiiPerSceneUnit;
    } else {
        m_h3StartCamera = start;
        m_h3StartRadiiPerSceneUnit = m_h3RadiiPerSceneUnit;
    }
}

bool GLWidget::setCurvedCamera(const Space4::Matrix &camera)
{
    if (!curvedSpace()) return false;
    const Curved::Space space = curvedGeometry();
    if (!(space.isometryError(camera) < 1e-6)) return false;
    const Space4::Matrix c = space.renormalized(camera);
    if (!(space.distance(curvedOrigin(), c * curvedOrigin()) <= space.maxCameraDistance() + 1e-9)) return false;
    curvedCameraRef() = c;
    // La camera del file e' quella d'apertura della scena: a questa la
    // riporta il RESET View.
    setCurvedStart(c);
    update();
    return true;
}

void GLWidget::moveCurvedCamera(const Space4::Matrix &localStep)
{
    Space4::Matrix moved;
    if (!Curved::steppedCamera(curvedGeometry(), curvedCamera(), localStep, &moved)) return;
    curvedCameraRef() = moved;
    update();
}

void GLWidget::orbitCurvedCamera(float dYawDeg, float dPitchDeg)
{
    // Il mondo gira attorno al centro della scena sugli assi dello SCHERMO, nel
    // verso della scena euclidea (addObjectRotation): la parte fra la camera e
    // il centro segue il mouse (Curved::orbitedCamera).
    curvedCameraRef() = Curved::orbitedCamera(curvedGeometry(), curvedCamera(), qDegreesToRadians(double(dYawDeg)),
                                              qDegreesToRadians(double(dPitchDeg)));
    update();
}

void GLWidget::turnCurvedCamera(float dYawDeg, float dPitchDeg)
{
    curvedCameraRef() = Curved::turnedCamera(curvedGeometry(), curvedCamera(), qDegreesToRadians(double(dYawDeg)),
                                             qDegreesToRadians(double(dPitchDeg)));
    update();
}

// L'orientamento di una camera trasportato nel centro, nel 3x3 di una QMatrix4x4.
static QMatrix4x4 curvedRotationPart(const Curved::Space &space, const Space4::Matrix &camera)
{
    const Space4::Matrix rc = Curved::transportedToCentre(space, camera);
    QMatrix4x4 r;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r(i, j) = float(rc.m[i][j]);
    return r;
}

QMatrix4x4 GLWidget::curvedCameraRotation() const
{
    return curvedRotationPart(curvedGeometry(), curvedCamera());
}

QMatrix4x4 GLWidget::screenAxesFor(SurfaceObject &o)
{
    // L'ambiente: gli assi del mondo, nelle scene curve quelli della camera
    // trasportati nel centro. Cosi' anche la carta ortogonale di S3, dove una
    // palla e' specchiata.
    if (isEnvironment(o) || sphericalChartView())
        return curvedSpace() ? curvedCameraRotation() : QMatrix4x4();
    // Un oggetto: dove lo si vede. Un path porta la camera da ogni lato, e la
    // rotazione propria sta dentro quella della scena e dei riferimenti
    // (placementRotation): con gli assi del mondo girerebbe storto.
    QMatrix4x4 axes;
    if (!curvedSpace()) {
        const QQuaternion q = placementRotation(o).conjugated();
        for (int c = 0; c < 3; ++c)
            axes.setColumn(c, QVector4D(q.rotatedVector(m_view.row(c).toVector3D()), 0.0f));
        return axes;
    }
    // Nelle scene curve l'orientamento che si vede e' quello portato fino alla
    // camera lungo la geodetica che la unisce all'oggetto (non dal centro della
    // scena): la parte di rotazione della posa nella vista, e qui la trasposta.
    const Curved::Space space = curvedGeometry();
    const QVector3D c = effectivePosition(o) * float(curvedK());
    const Space4::Matrix pose = space.inverse(curvedViewer(curvedCamera())) * curvedPlacementPrefix(o)
                                * space.translation({ c.x(), c.y(), c.z() });
    return curvedRotationPart(space, pose).transposed();
}

float GLWidget::curvedOrthoHalfHeight() const
{
    // Come in euclideo, cio' che la prospettiva vede alla distanza D del centro:
    // sul piano dello schermo per il centro, fino a distanza h dal triangolo
    // rettangolo. In H3 tanh h = sinh D * tan(fov/2), e nella palla di
    // Poincare' quel punto sta a tanh(h/2) = x / (1 + sqrt(1 - x^2)); oltre
    // x = 1 la prospettiva vede tutto il piano: tutta la palla. In S3
    // tan h = sin D * tan(fov/2), e nella stereografica tan(h/2) =
    // x / (1 + sqrt(1 + x^2)). Un margine del 5% attorno (cambiando Projection
    // l'oggetto nel centro si rimpicciolisce di tanto).
    constexpr double kMargin = 1.05;
    const Curved::Space space = curvedGeometry();
    double d = space.distance(curvedOrigin(), curvedCamera() * curvedOrigin());
    if (d < 0.1 * curvedK()) d = 4.0 * curvedK();   // come camDist in render()
    const double t = std::tan(double(m_cameraFov) * 0.5 * M_PI / 180.0);
    double chart = 0.0;
    if (m_spherical) {
        // Con la camera vicino all'antipodo del centro (D verso pi) la finestra
        // non si chiude del tutto: una proiezione larga zero non si inverte.
        const double x = std::sin(d) * t;
        chart = std::max(x / (1.0 + std::sqrt(1.0 + x * x)), 1e-3);
    } else {
        const double x = std::sinh(d) * t;
        chart = x < 1.0 ? x / (1.0 + std::sqrt(1.0 - x * x)) : 1.0;
    }
    // Un'immagine PIU' LARGA della vista (setCaptureVerticalScale) e' la fascia
    // della vista sotto il riquadro guida: la stessa finestra, scalata in
    // altezza. Il campo visivo ridotto dentro la formula non bastava (con la
    // palla intera in vista non cambiava niente: l'immagine mostrava tutta la
    // palla schiacciata, non la fascia). A schermo la scala e' 1.
    return float(kMargin * chart * double(m_captureVerticalScale));
}

float GLWidget::sphericalChartHalfHeight(float aspect) const
{
    // Le due palle stanno in [-c - 1, c + 1] x [-1, 1]: la finestra le
    // contiene, col margine del 5% della stereografica, divisa per lo zoom.
    // Nelle catture piu' larghe della vista la fascia, come in
    // curvedOrthoHalfHeight.
    const double halfWidth = kS3ChartBallCentre + 1.0;
    const double a = aspect > 0.0f ? double(aspect) : 1.0;
    return float(kS3ChartMargin * std::max(1.0, halfWidth / a) / m_s3ChartZoom * double(m_captureVerticalScale));
}

void GLWidget::zoomSphericalChart(double factor, std::optional<QPointF> anchor)
{
    if (!(factor > 0.0) || width() <= 0 || height() <= 0) return;
    const double zoom = std::clamp(m_s3ChartZoom * factor, 1.0, kS3ChartMaxZoom);
    if (zoom == m_s3ChartZoom) return;
    // Il punto della carta sotto il puntatore resta li': si avvicina al
    // centro nel rapporto degli zoom (la finestra si stringe attorno a lui).
    if (anchor && m_projection(0, 0) != 0.0f && m_projection(1, 1) != 0.0f) {
        const double ndcX = 2.0 * anchor->x() / double(width()) - 1.0;
        const double ndcY = 1.0 - 2.0 * anchor->y() / double(height());
        const QVector2D under(float((ndcX - double(m_projection(0, 3))) / double(m_projection(0, 0))),
                              float((ndcY - double(m_projection(1, 3))) / double(m_projection(1, 1))));
        m_s3ChartCentre = under + (m_s3ChartCentre - under) * float(m_s3ChartZoom / zoom);
    }
    m_s3ChartZoom = zoom;
    panSphericalChart(0.0, 0.0);   // il centro resta sulle palle
}

void GLWidget::panSphericalChart(double ndcX, double ndcY)
{
    // La finestra va al contrario del puntatore, che si porta dietro la carta.
    if (m_projection(0, 0) != 0.0f && m_projection(1, 1) != 0.0f)
        m_s3ChartCentre -= QVector2D(float(ndcX / double(m_projection(0, 0))), float(ndcY / double(m_projection(1, 1))));
    // LA CARTA NON ESCE DALLA FINESTRA (segnalazione dell'utente, 2026-12-02:
    // il destro portava le palle fuori dallo schermo). Su ogni asse, finche'
    // le palle ci stanno intere la carta resta al centro; ingrandita, scorre
    // finche' il bordo delle palle arriva al bordo della finestra, a meno del
    // margine della vista intera (kS3ChartMargin: il bordo puo' entrare di
    // tanto quanto lo spazio che le palle intere lasciano attorno). Senza il
    // margine (fino al 2026-12-09, decisione dell'utente) nelle finestre piu'
    // larghe di 2.1:1 il primo scatto di rotella toccava gia' il limite, e lo
    // zoom non restava sotto il puntatore: il toro della scena di prova
    // scivolava di 8.5 pixel in tre scatti.
    const double aspect = height() > 0 ? double(width()) / double(height()) : 1.0;
    const double halfH = double(sphericalChartHalfHeight(float(aspect))) / double(m_captureVerticalScale);
    // Sotto un milionesimo e' zero: a zoom 1 la mezza altezza arriva in float,
    // e il margine meno lei lasciava un resto di 5e-8, che faceva scorrere di
    // tanto la carta intera.
    const auto room = [](double r) { return r > 1.0e-6 ? r : 0.0; };
    const double roomX = room(kS3ChartMargin * (kS3ChartBallCentre + 1.0) - halfH * aspect);
    const double roomY = room(kS3ChartMargin - halfH);
    m_s3ChartCentre = QVector2D(float(std::clamp(double(m_s3ChartCentre.x()), -roomX, roomX)),
                                float(std::clamp(double(m_s3ChartCentre.y()), -roomY, roomY)));
    update();
}

void GLWidget::resetSphericalChartWindow()
{
    m_s3ChartZoom = 1.0;
    m_s3ChartCentre = QVector2D();
    update();
}

QVector2D GLWidget::curvedOutsideOffset() const
{
    // La camera nella carta di fuori, nel riferimento della vista (il suo
    // orientamento trasportato nel centro: inversa = trasposta). Guarda lungo
    // -z: conta solo dove sta di lato. Le due carte (Poincare' in H3,
    // stereografica in S3) sono conformi, e trasportando dal centro lungo la
    // geodetica le direzioni restano quelle (il differenziale della
    // traslazione nell'origine e' un multiplo dell'identita'): la camera
    // euclidea guarda dove guarda lei.
    const Curved::Space space = curvedGeometry();
    const Space4::Matrix rc = Curved::transportedToCentre(space, curvedCamera());
    const Space4::Vec3 b = space.toOutsideChart(curvedCamera() * curvedOrigin());
    const double qx = rc.m[0][0] * b.x + rc.m[1][0] * b.y + rc.m[2][0] * b.z;
    const double qy = rc.m[0][1] * b.x + rc.m[1][1] * b.y + rc.m[2][1] * b.z;
    return QVector2D(float(qx), float(qy));
}

GLWidget::HalfSpaceWindow GLWidget::halfSpaceWindow() const
{
    // Il punto della palla sotto il centro della finestra della vista
    // Orthogonal, sul piano dello schermo per il centro della palla (z = 0),
    // dentro la palla.
    const QVector2D q = curvedOutsideOffset();
    double bx = q.x(), by = q.y();
    const double b2 = bx * bx + by * by;
    if (b2 > 0.998) {
        const double k = std::sqrt(0.998 / b2);
        bx *= k;
        by *= k;
    }
    const double oneMinusB2 = 1.0 - (bx * bx + by * by);
    // Sull'iperboloide (2 b, 1 + |b|^2) / (1 - |b|^2), poi nel semispazio.
    const double x = 2.0 * bx / oneMinusB2, y = 2.0 * by / oneMinusB2;
    const double w = (2.0 - oneMinusB2) / oneMinusB2;
    const double sw = w - y;
    HalfSpaceWindow win;
    win.centre = QVector3D(float(x / sw), float(1.0 / sw), 0.0f);
    win.scale = 2.0 * (1.0 / sw) / oneMinusB2;   // il fattore conforme
    win.half = std::max(1e-6, double(curvedOrthoHalfHeight()) * win.scale);
    return win;
}

QMatrix4x4 GLWidget::halfSpaceView() const
{
    // La camera: guarda lungo d = (0, -sin a, -cos a), l'alto dello schermo e'
    // (0, cos a, -sin a), la destra x, centrata nel centro della finestra.
    const double a = kHalfSpaceTilt * M_PI / 180.0;
    const float ca = float(std::cos(a)), sa = float(std::sin(a));
    QMatrix4x4 view(1.0f, 0.0f, 0.0f, 0.0f,
                    0.0f, ca, -sa, 0.0f,
                    0.0f, sa, ca, 0.0f,
                    0.0f, 0.0f, 0.0f, 1.0f);
    view.translate(-halfSpaceWindow().centre);
    return view;
}

QMatrix4x4 GLWidget::halfSpaceProjection(float aspect) const
{
    // In profondita' tutto cio' che la finestra puo' mostrare: il pavimento
    // sotto il bordo alto sta a (altezza / sin a) lungo il raggio.
    const HalfSpaceWindow win = halfSpaceWindow();
    const double a = kHalfSpaceTilt * M_PI / 180.0;
    const float farPlane = float((double(win.centre.y()) + 4.0 * win.half + 1.0) / std::sin(a));
    QMatrix4x4 proj;
    proj.ortho(float(-win.half * aspect), float(win.half * aspect), float(-win.half), float(win.half),
               -farPlane, farPlane);
    return proj * halfSpaceView();
}

Space4::Matrix GLWidget::curvedViewer(const Space4::Matrix &camera) const
{
    switch (curvedView()) {
    case CurvedView::None:
    case CurvedView::Inside:
        return camera;
    case CurvedView::OutsideBall:
    case CurvedView::HalfSpace:
        return Curved::transportedToCentre(curvedGeometry(), camera);
    case CurvedView::TwoBalls: {
        // Nella vista P' = G P: chi guarda e' l'orientamento trasportato, poi G^-1.
        const Curved::Space space = curvedGeometry();
        return Curved::transportedToCentre(space, camera) * space.inverse(m_s3ChartSlide);
    }
    }
    return camera;
}

void GLWidget::slideSphericalChart(float dx, float dy)
{
    if (!sphericalChartView() || width() <= 0 || height() <= 0) return;
    if (m_projection(0, 0) == 0.0f || m_projection(1, 1) == 0.0f) return;
    // Lo spostamento sullo schermo nelle unita' della carta (raggi, al centro
    // della palla): la traslazione di S3 lungo gli assi della vista di tanto
    // porta il centro della palla di sinistra sotto il puntatore.
    const double sx = 2.0 * double(dx) / double(width()) / double(m_projection(0, 0));
    const double sy = -2.0 * double(dy) / double(height()) / double(m_projection(1, 1));
    if (sx == 0.0 && sy == 0.0) return;
    const Curved::Space space = curvedGeometry();
    m_s3ChartSlide = space.renormalized(space.translation({sx, sy, 0.0}) * m_s3ChartSlide);
    update();
}

QMatrix4x4 GLWidget::curvedSkyRotation() const
{
    return curvedRotationPart(curvedGeometry(), curvedWorldCamera());
}

// La posizione della camera nella palla di Poincare' per il cielo di H3: nel
// mondo girato dall'ambiente, come il suo orientamento (curvedSkyRotation).
QVector3D GLWidget::hyperbolicCameraInBall() const
{
    const H3::Vec3 b = H3::toPoincare(curvedWorldCamera() * H3::origin());
    return QVector3D(float(b.x), float(b.y), float(b.z));
}

Space4::Matrix GLWidget::curvedSceneRotation() const
{
    const QMatrix3x3 r = m_sceneRotation.rotation.toRotationMatrix();
    Space4::Matrix scene = Space4::Matrix::identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) scene.m[i][j] = r(i, j);
    return scene;
}

Space4::Matrix GLWidget::curvedWorldCamera() const
{
    return curvedGeometry().inverse(curvedSceneRotation()) * curvedCamera();
}

void GLWidget::setCurvedCameraLookAt(const QVector3D &pos, const QVector3D &target, const QVector3D &up,
                                     float rollDeg)
{
    curvedCameraRef() = curvedLookAtMatrix(pos, target, up, rollDeg);
}

Space4::Matrix GLWidget::curvedLookAtMatrix(const QVector3D &pos, const QVector3D &target, const QVector3D &up,
                                            float rollDeg) const
{
    return Curved::lookAtCamera(curvedGeometry(), curvedK(), {pos.x(), pos.y(), pos.z()},
                                {target.x(), target.y(), target.z()}, {up.x(), up.y(), up.z()},
                                qDegreesToRadians(double(rollDeg)));
}

void GLWidget::setCameraPathFrame(int index)
{
    // Un oggetto qualunque, fisso o mobile (l'ambiente no: e' gia' il centro).
    m_cameraPathFrame = index > 0 && index < int(m_objects.size()) ? index : 0;
    update();
}

bool GLWidget::cameraPathFramed() const
{
    return m_cameraPathFrame > 0 && m_cameraPathFrame < int(m_objects.size());
}

// LA POSA DEL PATH NEL RIFERIMENTO (cameraPathFrame), riscritta come la
// consegnerebbe un path dal centro della scena. In euclideo la posa
// dell'oggetto applicata ai tre vettori. In H3 la camera costruita dal centro
// (curvedLookAtMatrix) portata dall'isometria dell'oggetto, poi riletta come
// fa beginPathHandoff: posizione e un punto sulla geodetica di vista come
// vettori dal centro (logaritmo), alto nel riferimento portato dall'origine. La
// lookAt di questi tre ridà esattamente quella camera (il roll lo aggiunge il
// chiamante, come senza riferimento), e il passaggio graduale lavora come sempre.
void GLWidget::framePathPose(QVector3D &pos, QVector3D &target, QVector3D &up)
{
    if (!curvedSpace()) {
        const QMatrix4x4 f = objectPlacement(m_cameraPathFrame);
        pos = f.map(pos);
        target = f.map(target);
        up = f.mapVector(up);
        return;
    }
    const Curved::Space space = curvedGeometry();
    const double k = curvedK();
    const Space4::Matrix cam = curvedObjectPlacement(m_cameraPathFrame) * curvedLookAtMatrix(pos, target, up, 0.0f);
    const Space4::Vec3 p = space.logAtOrigin(cam * Curved::Space::origin());
    const Space4::Vec3 q = space.logAtOrigin(cam * space.expAtOrigin({0.0, 0.0, -0.05}));
    const Space4::Matrix rc = Curved::transportedToCentre(space, cam);
    pos = QVector3D(float(p.x / k), float(p.y / k), float(p.z / k));
    target = QVector3D(float(q.x / k), float(q.y / k), float(q.z / k));
    up = QVector3D(float(rc.m[0][1]), float(rc.m[1][1]), float(rc.m[2][1]));
}

static bool sameMatrix(const Space4::Matrix &a, const Space4::Matrix &b)
{
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j)
            if (a.m[i][j] != b.m[i][j]) return false;
    return true;
}

// LA RIPRESA AL RENDER: un riferimento MOBILE avanza con altri orologi (path
// degli oggetti nel render, rotazioni nel loro timer; nel REC dopo il path della
// camera, advanceSceneBy). Messa al tick del path, la camera resterebbe indietro
// di un passo rispetto all'oggetto, e dal vivo ballerebbe secondo la fase dei
// timer. Qui la posa grezza del path si riporta nel riferimento com'e' ORA, con
// la stessa funzione del tick (applyCameraPathPose). Solo a path in corsa (m_pathAnimating,
// vero anche nel REC) e finita la scivolata d'avvio; e solo se la camera e'
// ancora quella scritta dal path: chi l'ha mossa dopo (path 4D, RESET, altro) la
// stacca. Vero se ha cambiato la camera: il render rifa' la vista.
bool GLWidget::refreshFramedCamera()
{
    if (!m_rawPathValid || !m_pathAnimating || m_pathHandoffActive || !m_isPathFollowing || !cameraPathFramed())
        return false;
    if (m_cameraPos != m_framedSetPos || m_pathTarget != m_framedSetTarget || m_pathUp != m_framedSetUp
        || m_pathRoll != m_framedSetRoll || (curvedSpace() && !sameMatrix(curvedCamera(), m_framedSetCurved))) {
        m_rawPathValid = false;
        return false;
    }
    applyCameraPathPose(false);
    return true;
}

QMatrix4x4 GLWidget::objectPlacement(int index)
{
    QMatrix4x4 m;
    if (index < 0 || index >= int(m_objects.size())) return m;
    SurfaceObject &o = *m_objects[index];
    // Come o.model in prepareObjectUniforms, senza la scala.
    m = placementPrefix(o);
    m.translate(effectivePosition(o));
    m.rotate(o.rotationQuat);
    return m;
}

std::vector<SurfaceObject *> GLWidget::frameChain(const SurfaceObject &o) const
{
    // Dal riferimento piu' lontano al piu' vicino. I cicli li rifiuta
    // setObjectFrame; la guardia qui sotto vale per un file scritto a mano.
    std::vector<SurfaceObject *> chain;
    const SurfaceObject *cur = &o;
    while (cur->frame > 0 && cur->frame < int(m_objects.size())) {
        SurfaceObject *f = m_objects[cur->frame].get();
        if (f == &o || std::find(chain.begin(), chain.end(), f) != chain.end()) break;
        chain.push_back(f);
        cur = f;
    }
    std::reverse(chain.begin(), chain.end());
    return chain;
}

int GLWidget::objectFrame(int index) const
{
    return index > 0 && index < int(m_objects.size()) ? m_objects[index]->frame : 0;
}

bool GLWidget::objectFrameAllowed(int index, int frame) const
{
    if (index <= 0 || index >= int(m_objects.size())) return false;
    if (frame == 0) return true;
    if (frame < 0 || frame >= int(m_objects.size()) || frame == index) return false;
    // Niente cicli: risalendo i riferimenti di `frame` non si arriva a `index`.
    int cur = frame;
    for (size_t steps = 0; cur > 0 && cur < int(m_objects.size()) && steps < m_objects.size(); ++steps) {
        if (cur == index) return false;
        cur = m_objects[cur]->frame;
    }
    return true;
}

bool GLWidget::setObjectFrame(int index, int frame)
{
    if (!objectFrameAllowed(index, frame)) return false;
    m_objects[index]->frame = frame;
    update();
    return true;
}

// Una rotazione attorno all'origine, la stessa in H3 e in S3 (il 3x3).
static Space4::Matrix rotationMatrix4(const QQuaternion &q)
{
    const QMatrix3x3 r = q.toRotationMatrix();
    Space4::Matrix m = Space4::Matrix::identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) m.m[i][j] = r(i, j);
    return m;
}

QMatrix4x4 GLWidget::placementPrefix(SurfaceObject &o)
{
    QMatrix4x4 m;
    if (isEnvironment(o)) return m;
    // Gli oggetti girano con l'ambiente attorno al centro della scena
    // (sceneRotation), posizione compresa: la rotazione va prima della posa.
    m.rotate(m_sceneRotation.rotation);
    // Poi le pose dei riferimenti, dal piu' lontano (SurfaceObject::frame):
    // posizione col path al suo tempo e rotazione col GO, come ORA.
    for (SurfaceObject *f : frameChain(o)) {
        m.translate(effectivePosition(*f));
        m.rotate(f->rotationQuat);
    }
    return m;
}

Space4::Matrix GLWidget::curvedPlacementPrefix(SurfaceObject &o)
{
    if (isEnvironment(o)) return Space4::Matrix::identity();
    const Curved::Space space = curvedGeometry();
    Space4::Matrix p = curvedSceneRotation();
    for (SurfaceObject *f : frameChain(o)) {
        const QVector3D c = effectivePosition(*f) * float(curvedK());
        p = p * space.translation({c.x(), c.y(), c.z()}) * rotationMatrix4(f->rotationQuat);
    }
    return p;
}

QQuaternion GLWidget::placementRotation(const SurfaceObject &o) const
{
    if (isEnvironment(o)) return QQuaternion();
    QQuaternion q = m_sceneRotation.rotation;
    for (const SurfaceObject *f : frameChain(o)) q = q * f->rotationQuat;
    return q;
}

// IL PATH TORNA A t = 0 E SI FERMA (decisione dell'utente, 2026-12-07): in S3
// un path che va dritto (X = t, Z = t) gira su un cerchio massimo e l'oggetto
// resta vicino anche dopo molti giri; in 3D e in H3 la stessa retta porta
// lontano. Prima la posizione propria assorbiva la parte del path (-t nel
// dock, circa -100 nella scena S3/1 dell'utente, anche con la posizione messa
// a 0) e l'oggetto, che continuava a correre, se ne andava in H3. Ora
// l'oggetto torna alla sua posizione e il path, se correva, si ferma: lo
// riavviano Departure e il master, o il ritorno in S3
// (resumeSphericalObjectPaths).
// POI LA POSIZIONE ENTRO PI RAGGI: la traslazione di S3 (S3::translation) e'
// periodica di 2 pi lungo la sua direzione, d u e (d - 2 pi R k) u danno lo
// stesso punto e lo stesso orientamento. Si sceglie il k che porta entro pi
// R; la posizione propria cambia della differenza. Segnalato dall'utente
// (2026-12-05): una scena S3 col raggio 4 e l'oggetto a (-98, -0.4, -100),
// vicino in S3; passando a 3D spariva, a 140 unita'. Sua la correzione:
// "resettare le coordinate nel passaggio da S3 a R3". (Il destro in S3 scrive
// gia' la posizione entro pi raggi, logAtOrigin.)
void GLWidget::leaveSphericalObjects()
{
    if (!m_spherical) return;
    const double R = curvatureRadius();
    const double period = 2.0 * M_PI * R;
    for (size_t k = 1; k < m_objects.size(); ++k) {
        SurfaceObject &o = *m_objects[k];
        o.pathStoppedLeavingS3 = isObjectPathRunning(int(k));
        if (o.pathStoppedLeavingS3) o.pathRunning = false;
        o.pathTime[0] = o.pathTime[1] = 0.0f;
        const QVector3D eff = effectivePosition(o);
        const double d = double(eff.length());
        if (d <= M_PI * R) continue;
        const double w = d - period * std::round(d / period);
        o.position += eff * float(w / d) - eff;
    }
    update();
}

void GLWidget::resumeSphericalObjectPaths()
{
    for (size_t k = 1; k < m_objects.size(); ++k) {
        SurfaceObject &o = *m_objects[k];
        if (!o.pathStoppedLeavingS3) continue;
        o.pathStoppedLeavingS3 = false;
        if (objectPathCanRun(int(k))) o.pathRunning = true;
    }
    if (anyObjectPathRunning()) startAnimationTimer();
    update();
}

Space4::Matrix GLWidget::curvedObjectPlacement(int index)
{
    if (index < 0 || index >= int(m_objects.size())) return Space4::Matrix::identity();
    SurfaceObject &o = *m_objects[index];
    // Come hyperbolicObjectMatrices e sphericalObjectMatrices: la traslazione
    // lungo la geodetica dal centro della scena, prima la rotazione della
    // scena, poi la rotazione propria (che li' sta nella parte locale).
    const QVector3D c = effectivePosition(o) * float(curvedK());
    Space4::Matrix place = curvedGeometry().translation({c.x(), c.y(), c.z()});
    if (!isEnvironment(o)) place = curvedPlacementPrefix(o) * place;
    return place * rotationMatrix4(o.rotationQuat);
}

void GLWidget::hyperbolicObjectMatrices(SurfaceObject &o, QMatrix4x4 &local, QMatrix4x4 &lorentz)
{
    // La parte locale, come il modello euclideo senza la posizione: le
    // coordinate dell'oggetto sono un vettore dal suo centro, in raggi.
    local.setToIdentity();
    local.rotate(o.rotationQuat);
    local.scale(float(double(o.scale) * m_h3RadiiPerSceneUnit));
    // Il centro: la posizione (path compreso) letta come vettore dal centro
    // della scena, quindi la traslazione lungo quella geodetica; prima, come
    // nel modello euclideo, la rotazione della scena data dall'ambiente.
    const QVector3D c = effectivePosition(o) * float(m_h3RadiiPerSceneUnit);
    H3::Matrix place = H3::translation({c.x(), c.y(), c.z()});
    if (!isEnvironment(o)) place = curvedPlacementPrefix(o) * place;
    // Verso la camera; nella vista da fuori verso il riferimento della palla,
    // centrata nel centro della scena (curvedViewer).
    const H3::Matrix m = H3::inverse(curvedViewer(m_h3Camera)) * place;
    // Allo shader non va m ma la sua scomposizione k * spinta lungo z * kp
    // (H3::splitAlongZ): in float il prodotto diretto perde tutte le cifre per
    // i punti lontani dal centro dell'oggetto e vicini alla camera (gia' a 5
    // raggi, hyperbolic-test). kp, una rotazione, entra nella parte locale; k
    // nel 3x3 di `lorentz`, e la distanza del centro dalla camera in (3,3).
    H3::Matrix k, kp;
    double distance = 0.0;
    H3::splitAlongZ(m, k, distance, kp);
    QMatrix4x4 kpLocal;
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) kpLocal(i, j) = float(kp.m[i][j]);
    local = kpLocal * local;
    lorentz.fill(0.0f);
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) lorentz(i, j) = float(k.m[i][j]);
    lorentz(3, 3) = float(distance);
}

void GLWidget::sphericalObjectMatrices(SurfaceObject &o, QMatrix4x4 &local, QMatrix4x4 &view)
{
    // La parte locale, come in H3: le coordinate dell'oggetto sono un vettore
    // dal suo centro, in raggi.
    local.setToIdentity();
    local.rotate(o.rotationQuat);
    local.scale(float(double(o.scale) * m_s3RadiiPerSceneUnit));
    // Il centro: la posizione (path compreso) letta come vettore dal centro
    // della scena, la traslazione lungo quella geodetica, prima la rotazione
    // della scena e i riferimenti; poi verso chi guarda (curvedViewer).
    const Curved::Space space = curvedGeometry();
    const QVector3D c = effectivePosition(o) * float(m_s3RadiiPerSceneUnit);
    Space4::Matrix place = space.translation({c.x(), c.y(), c.z()});
    if (!isEnvironment(o)) place = curvedPlacementPrefix(o) * place;
    const Space4::Matrix m = space.inverse(curvedViewer(m_s3Camera)) * place;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) view(i, j) = float(m.m[i][j]);
}

// --- IL RETICOLO {4,3,5} ---
// I pezzi disegnati: le celle col centro entro questa distanza (in raggi)
// dalla cella centrale del pezzo.
// - In prospettiva attorno alla cella della camera: entro 3.5 ~6600 spigoli,
//   entro 3 ~2300 (sui dispositivi); oltre, un tubo e' sotto il pixel e il
//   reticolo sembra gia' infinito.
// - Nella vista da fuori attorno alla cella centrale, su tutte le piattaforme:
//   li' tutto l'infinito si schiaccia nell'ultimo anello della palla. Entro 4.5
//   ~46600 spigoli: pieno fino al 97.8% del raggio della palla, i piu' lontani
//   al 99.3% (con 3.5, 94% e 98%: si vedeva l'anello vuoto). Ogni mezzo raggio
//   in piu' moltiplica gli spigoli per ~2.7.
// GLI ANELLI LUNGO LO SPIGOLO. In prospettiva gli spigoli sono segmenti dritti
// sullo schermo (la carta di Klein): bastano 8 anelli. Nella vista da fuori
// sono archi di cerchio, e con pochi anelli si vedevano spezzate (segnalato
// dall'utente, 2026-11-15). Li' gli anelli vanno a fasce di distanza dal
// centro della palla (dell'estremo piu' lontano), perche' un arco a distanza d
// e' lungo circa 3.2 e^-d raggi della palla: entro 2 raggi 32 anelli, fino a
// kLatticeFineReach 16, un raggio oltre 8 a sezione quadrata, poi 8 a sezione
// triangolare (con 4 gli archi piccoli verso il bordo restavano a faccette).
// Spigoli per fascia, col pezzo intero: 12, 228, 1944, 44412; ~7 milioni di
// vertici (prima ~3.4, con le spezzate). Solo nella vista da fuori.
#if defined(Q_OS_IOS) || defined(Q_OS_ANDROID)
static constexpr double kLatticePatchRadius = 3.0;
#else
static constexpr double kLatticePatchRadius = 3.5;
#endif
static constexpr double kLatticeWholeRadius = 4.5;
static constexpr double kLatticeFineReach = 3.0;
static constexpr double kLatticeTubeRadius = GLWidget::kH3LatticeTubeRadius;   // in raggi: ~1/65 del lato
static constexpr int kLatticeAlong = 8;                // prospettiva: anelli lungo lo spigolo
static constexpr int kLatticeAround = 8;               // lati del tubo
static constexpr double kLatticeArcReach0 = 2.0;       // vista da fuori: fine della prima fascia
// Le fasce della vista da fuori: anelli lungo lo spigolo e lati del tubo.
static constexpr int kLatticeArcAlong[4] = { 32, 16, 8, 8 };
static constexpr int kLatticeArcAround[4] = { 8, 8, 4, 3 };
// IL TUBO PIU' SOTTILE SULLO SCHERMO: lontano un tubo scende sotto il pixel e
// il rasterizzatore ne accende solo dei pezzi (le linee tratteggiate in fondo,
// soprattutto nella vista da fuori). Sotto questo raggio in pixel il tubo si
// allarga fin qui e si fa trasparente nella stessa misura: sullo schermo resta
// la stessa quantita' di colore, continua. 0.75 px: anche la sezione
// triangolare del tubo semplice e' larga almeno 1.1 px.
static constexpr float kLatticeMinPixelRadius = 0.75f;

// Il blocco uniform del reticolo: IDENTICO nei due stadi (la regola di Adreno
// del CLAUDE.md vale per ogni pipeline: la stessa stringa per tutti e due).
// view = la rotazione della vista da fuori (identita' in prospettiva, dove le
// istanze arrivano gia' nel riferimento della camera); params = raggio del
// tubo, lato, intensita' della luce, 1 se la proiezione e' ortogonale; screen
// = meta' larghezza e meta' altezza dell'uscita in pixel, raggio minimo di un
// tubo sullo schermo in pixel (kLatticeMinPixelRadius), mezza larghezza in
// pixel delle linee della gabbia uniforme (0 = i tubi); euclid = 1 per il
// {4,3,4} di R3 (istanze affini, tubi cilindrici, raggio e lato in unita'
// della scena), poi dove la sua dissolvenza comincia e finisce (distanza
// dalla camera, in unita' della scena; uguali = nessuna), e 1 nel Panorama
// (GLWidget::panoramaView: le istanze in tre copie); sphere = 1 per il
// {4,3,3} di S3, poi quante istanze ha ogni spigolo (2 in prospettiva, le
// due immagini, e nella carta ortogonale, le due palle; 1 nella
// stereografica), poi 1 nella carta ortogonale (GLWidget::sphericalChartView);
// fog = la nebbia di S3, colore e densita' (come UboData::u_fog); slab = il
// {4,3,4} in ortogonale (prepareFlatLatticeOrtho): la z dell'occhio del punto
// guardato, dove la dissolvenza in profondita' comincia e finisce (distanza
// da quel piano), quanto si vede (0 = non e' l'ortogonale di R3); hyper = il
// reticolo delle scene 4D (prepareHyperLattice): 0 = no, altrimenti la
// proiezione 4D, 1 ortogonale, 2 prospettiva, 3 stereografica, poi
// l'ingrandimento della proiezione dove comincia a sfumare e dove finisce, e
// la distanza dalla camera sotto la quale le linee non si vedono;
// observer = l'osservatore 4D. Un campo nuovo va in coda.
struct LatticeUbo {
    float proj[16];
    float view[16];
    float color[4];
    float params[4];
    float screen[4];
    float euclid[4];
    float sphere[4];
    float fog[4];
    float slab[4];
    float hyper[4];
    float observer[4];
};
static const char *kLatticeUboBlock =
    "layout(std140, binding = 0) uniform LatticeUBO {\n"
    "    mat4 proj;\n"
    "    mat4 view;\n"
    "    vec4 color;\n"
    "    vec4 params;\n"
    "    vec4 screen;\n"
    "    vec4 euclid;\n"
    "    vec4 sphere;\n"
    "    vec4 fog;\n"
    "    vec4 slab;\n"
    "    vec4 hyper;\n"
    "    vec4 observer;\n"
    "} ub;\n";

// Una matrice di Lorentz nei 16 float di un'istanza (per colonne, come mat4).
static void latticeMatrixToFloats(const H3::Matrix &m, float *out)
{
    for (int col = 0; col < 4; ++col)
        for (int row = 0; row < 4; ++row) out[col * 4 + row] = float(m.m[row][col]);
}

void GLWidget::setSceneLattice(bool on)
{
    if (m_sceneLattice == on) return;
    m_sceneLattice = on;
    update();
}

void GLWidget::resetSceneLattice()
{
    m_sceneLattice = false;
    m_sceneLatticeDensity = 1.0;
    m_sceneLatticeColor = defaultSceneLatticeColor();
    m_sceneLatticeThickness = kSceneLatticeDefaultThickness;
    m_sceneLatticeUniform = false;
    m_flatLatticeSide = flatLatticeSideForRadius(kH3DefaultCurvatureRadius);
    m_hyperLatticeParts = kHyperLatticeDefaultParts;
    m_hyperLatticeSide = kHyperLatticeDefaultSide;
    update();
}

// --- IL RETICOLO {4,3,4} DI R3 ---
// Il pezzo: gli spigoli entro questa distanza dal centro della cella, in
// lati. Come in prospettiva in H3: ~6400 spigoli entro 8 lati, ~2700 entro 6
// sui dispositivi. In R3 il pezzo non rimpicciolisce verso il bordo come in
// H3: si dissolve (euclid del LatticeUbo).
#if defined(Q_OS_IOS) || defined(Q_OS_ANDROID)
static constexpr double kFlatLatticePatchRadius = 6.0;
#else
static constexpr double kFlatLatticePatchRadius = 8.0;
#endif
// Il centro di una cella dista al piu' sqrt(3)/2 lati dai suoi vertici:
// tanto puo' distare la camera dal centro del pezzo.
static constexpr double kFlatLatticeCellHalfDiagonal = 0.8660254037844386;

double GLWidget::flatLatticeSideForRadius(double curvatureRadius, bool spherical)
{
    const double a = spherical ? S3::honeycomb433HalfSide() : H3::honeycomb435HalfSide();
    const double vertexDistance = spherical ? S3::distance(S3::origin(), S3::fromGnomonic({a, a, a}))
                                            : H3::distance(H3::origin(), H3::fromKlein({a, a, a}));
    return 2.0 * vertexDistance / std::sqrt(3.0) * curvatureRadius;
}

void GLWidget::setFlatLatticeSide(double sceneUnits)
{
    sceneUnits = std::clamp(sceneUnits, kFlatLatticeMinSide, kFlatLatticeMaxSide);
    if (sceneUnits == m_flatLatticeSide) return;
    m_flatLatticeSide = sceneUnits;
    update();
}

const GLWidget::FlatLatticePiece &GLWidget::flatLatticePiece()
{
    FlatLatticePiece &piece = m_flatLatticePiece;
    if (!piece.edges.empty()) return piece;
    // I vertici del reticolo dei lati stanno in (i + 1/2, j + 1/2, k + 1/2);
    // da ognuno parte uno spigolo lungo ciascun asse. reach come in H3: il
    // piu' lontano dei due estremi.
    const int n = int(std::ceil(kFlatLatticePatchRadius)) + 1;
    std::vector<std::pair<double, QVector4D>> edges;
    std::vector<std::pair<double, QVector3D>> vertices;
    for (int i = -n; i < n; ++i)
        for (int j = -n; j < n; ++j)
            for (int k = -n; k < n; ++k) {
                const QVector3D v(float(i) + 0.5f, float(j) + 0.5f, float(k) + 0.5f);
                const double dv = double(v.length());
                if (dv <= kFlatLatticePatchRadius) vertices.emplace_back(dv, v);
                for (int axis = 0; axis < 3; ++axis) {
                    QVector3D w = v;
                    w[axis] += 1.0f;
                    const double reach = std::max(dv, double(w.length()));
                    if (reach <= kFlatLatticePatchRadius) edges.emplace_back(reach, QVector4D(v, float(axis)));
                }
            }
    const auto byReach = [](const auto &a, const auto &b) { return a.first < b.first; };
    std::stable_sort(edges.begin(), edges.end(), byReach);
    std::stable_sort(vertices.begin(), vertices.end(), byReach);
    for (const auto &[reach, edge] : edges) {
        piece.reach.push_back(reach);
        piece.edges.push_back(edge);
    }
    for (const auto &[reach, v] : vertices) {
        piece.vertexReach.push_back(reach);
        piece.vertices.push_back(v);
    }
    return piece;
}

double GLWidget::flatLatticeReachSides()
{
    // Come hyperbolicLatticeReach: dai 12 spigoli del cubo centrale all'ultimo del pezzo.
    const FlatLatticePiece &piece = flatLatticePiece();
    if (piece.reach.empty()) return 0.0;
    return piece.reach.front() + m_sceneLatticeDensity * (piece.reach.back() - piece.reach.front());
}

int GLWidget::flatLatticeDrawnEdges()
{
    const double reach = flatLatticeReachSides();
    const FlatLatticePiece &piece = flatLatticePiece();
    return int(std::upper_bound(piece.reach.begin(), piece.reach.end(), reach + 1e-9) - piece.reach.begin());
}

int GLWidget::flatLatticeEdgeCount()
{
    return int(flatLatticePiece().edges.size());
}

GLWidget::LatticePiece &GLWidget::hyperbolicLatticePiece()
{
    const bool whole = hyperbolicOutsideView();
    LatticePiece &piece = whole ? m_h3LatticeWhole : m_h3LatticeAround;
    if (!piece.edges.empty()) return piece;
    const H3::Honeycomb h = H3::honeycomb435(whole ? kLatticeWholeRadius : kLatticePatchRadius);
    std::vector<std::pair<double, H3::Matrix>> edges;
    edges.reserve(h.edges.size());
    for (const auto &e : h.edges) {
        const double reach = std::max(H3::distance(H3::origin(), h.vertices[e.first]),
                                      H3::distance(H3::origin(), h.vertices[e.second]));
        edges.emplace_back(reach, H3::frameTowards(h.vertices[e.first], h.vertices[e.second]));
    }
    std::stable_sort(edges.begin(), edges.end(),
                     [](const auto &a, const auto &b) { return a.first < b.first; });
    piece.edges.reserve(edges.size());
    piece.reach.reserve(edges.size());
    for (const auto &[reach, frame] : edges) {
        piece.reach.push_back(reach);
        piece.edges.push_back(frame);
    }
    // I vertici, per le loro sfere. Ognuno sta entro la distanza dei
    // suoi spigoli, quindi la densita' li taglia con la stessa soglia.
    std::vector<std::pair<double, int>> vertices;
    vertices.reserve(h.vertices.size());
    for (int v = 0; v < int(h.vertices.size()); ++v)
        vertices.emplace_back(H3::distance(H3::origin(), h.vertices[v]), v);
    std::stable_sort(vertices.begin(), vertices.end(),
                     [](const auto &a, const auto &b) { return a.first < b.first; });
    piece.vertices.reserve(vertices.size());
    piece.vertexReach.reserve(vertices.size());
    for (const auto &[reach, v] : vertices) {
        piece.vertexReach.push_back(reach);
        piece.vertices.push_back(H3::translationTo(h.vertices[v]));
    }
    return piece;
}

void GLWidget::setSceneLatticeThickness(double sceneUnits)
{
    sceneUnits = std::clamp(sceneUnits, kSceneLatticeMinThickness, kSceneLatticeMaxThickness);
    if (sceneUnits == m_sceneLatticeThickness) return;
    m_sceneLatticeThickness = sceneUnits;
    update();
}

void GLWidget::setSceneLatticeUniform(bool on)
{
    if (on == m_sceneLatticeUniform) return;
    m_sceneLatticeUniform = on;
    update();
}

double GLWidget::uniformLatticePixelRadius(const QSize &outputSize) const
{
    const double level = m_sceneLatticeThickness / kSceneLatticeThicknessStep;
    const double width = kUniformLatticeWidth + kUniformLatticeWidthStep * (level - 1.0);
    const double viewHeight = double(outputSize.height()) / double(m_captureVerticalScale);
    return 0.5 * width * viewHeight / kUniformLatticeViewHeight;
}

double GLWidget::hyperbolicLatticeTubeRadius() const
{
    return std::min(m_sceneLatticeThickness * m_h3RadiiPerSceneUnit, kH3LatticeMaxTubeRadius);
}

double GLWidget::hyperbolicLatticeFineReach() const
{
    // Nella palla un tubo a distanza d e' largo circa 4 rho e^-d: a rho
    // doppio la stessa larghezza sta ln 2 piu' in la'. Al piu' un raggio oltre
    // la soglia di sempre (gli spigoli crescono di ~2.7 ogni mezzo raggio: il
    // tubo intero per tutti sarebbe ~18 milioni di vertici).
    const double rho = hyperbolicLatticeTubeRadius();
    if (rho == kLatticeTubeRadius) return kLatticeFineReach;
    return std::min(kLatticeFineReach + std::log(rho / kLatticeTubeRadius), kLatticeFineReach + 1.0);
}

int GLWidget::hyperbolicLatticeEdgeCount()
{
    return int(hyperbolicLatticePiece().edges.size());
}

void GLWidget::setSceneLatticeColor(const QColor &c)
{
    if (!c.isValid() || c == m_sceneLatticeColor) return;
    m_sceneLatticeColor = c;
    update();
}

void GLWidget::setSceneLatticeDensity(double t)
{
    t = std::clamp(t, 0.0, 1.0);
    if (t == m_sceneLatticeDensity) return;
    m_sceneLatticeDensity = t;
    update();
}

double GLWidget::hyperbolicLatticeReach()
{
    // Da quella dei 12 spigoli del cubo centrale (i vertici sul suo raggio
    // circoscritto) a quella dell'ultimo spigolo del pezzo.
    const LatticePiece &piece = hyperbolicLatticePiece();
    if (piece.reach.empty()) return 0.0;
    return piece.reach.front() + m_sceneLatticeDensity * (piece.reach.back() - piece.reach.front());
}

int GLWidget::hyperbolicLatticeDrawnEdges()
{
    const double reach = hyperbolicLatticeReach();
    const LatticePiece &piece = hyperbolicLatticePiece();
    return int(std::upper_bound(piece.reach.begin(), piece.reach.end(), reach + 1e-9) - piece.reach.begin());
}

bool GLWidget::createLatticePipeline()
{
    if (!rhi() || !rhi()->isFeatureSupported(QRhi::Instancing)) return false;
    // Le maglie canoniche nello stesso VBO, tre float per vertice (s, a, c):
    // - i TUBI, l'intero e poi il semplice: attorno all'asse z dall'origine per
    //   un lato, s = frazione del lato, a = angolo attorno, c = 0;
    // - le SFERE dei vertici, l'intera e la semplice: nell'origine, s = 0,
    //   a = longitudine, c = coseno della colatitudine.
    // Il vertex shader le costruisce in H3 con la stessa formula: la direzione
    // (cos a sin b, sin a sin b, cos b, 0), sin b = 1 esatto nei tubi.
    std::vector<float> verts;
    int meshKind = 0;
    const auto beginMesh = [&]() { m_latticeMesh[meshKind].first = int(verts.size() / 3); };
    const auto endMesh = [&]() {
        m_latticeMesh[meshKind].count = int(verts.size() / 3) - m_latticeMesh[meshKind].first;
        ++meshKind;
    };
    const auto addTube = [&](int along, int around) {
        beginMesh();
        for (int i = 0; i < along; ++i)
            for (int j = 0; j < around; ++j) {
                const float s0 = float(i) / along, s1 = float(i + 1) / along;
                const float a0 = 6.2831853f * float(j) / around, a1 = 6.2831853f * float(j + 1) / around;
                const float quad[18] = {s0, a0, 0.0f, s1, a0, 0.0f, s1, a1, 0.0f,
                                        s0, a0, 0.0f, s1, a1, 0.0f, s0, a1, 0.0f};
                verts.insert(verts.end(), quad, quad + 18);
            }
        endMesh();
    };
    const auto addSphere = [&](int rings, int around) {
        beginMesh();
        for (int i = 0; i < rings; ++i)
            for (int j = 0; j < around; ++j) {
                const float c0 = std::cos(3.14159265f * float(i) / rings);
                const float c1 = std::cos(3.14159265f * float(i + 1) / rings);
                const float a0 = 6.2831853f * float(j) / around, a1 = 6.2831853f * float(j + 1) / around;
                const float quad[18] = {0.0f, a0, c0, 0.0f, a0, c1, 0.0f, a1, c1,
                                        0.0f, a0, c0, 0.0f, a1, c1, 0.0f, a1, c0};
                verts.insert(verts.end(), quad, quad + 18);
            }
        endMesh();
    };
    addTube(kLatticeAlong, kLatticeAround);
    for (int tier = 0; tier < 4; ++tier) addTube(kLatticeArcAlong[tier], kLatticeArcAround[tier]);
    addTube(4, 6);   // LatticeTubeShort, gli spigoli fitti di S3
    addSphere(kLatticeAround / 2 + 1, kLatticeAround);
    addSphere(2, kLatticeArcAround[3] + 1);
    // - LA GABBIA UNIFORME: i nastri, a = la frazione della mezza larghezza (da
    //   -1 a 1), c = 2; e il disco dei vertici, s = frazione del raggio, a =
    //   angolo, c = 3. Li stende sullo schermo il vertex shader (ub.screen.w),
    //   bombati verso chi guarda come mezzo tubo e mezza sfera: per questo le
    //   strisce di traverso, a passi uguali d'angolo.
    const auto addRibbon = [&](int along, int across) {
        beginMesh();
        for (int i = 0; i < along; ++i)
            for (int j = 0; j < across; ++j) {
                const float s0 = float(i) / along, s1 = float(i + 1) / along;
                const float a0 = std::sin(3.14159265f * (float(j) / across - 0.5f));
                const float a1 = std::sin(3.14159265f * (float(j + 1) / across - 0.5f));
                const float quad[18] = {s0, a0, 2.0f, s1, a0, 2.0f, s1, a1, 2.0f,
                                        s0, a0, 2.0f, s1, a1, 2.0f, s0, a1, 2.0f};
                verts.insert(verts.end(), quad, quad + 18);
            }
        endMesh();
    };
    addRibbon(8, 8);
    addRibbon(32, 8);
    addRibbon(16, 8);
    addRibbon(8, 2);   // le fasce lontane di H3 da fuori, decine di migliaia
    addRibbon(4, 4);
    beginMesh();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 12; ++j) {
            const float r0 = std::sin(1.57079633f * float(i) / 3.0f), r1 = std::sin(1.57079633f * float(i + 1) / 3.0f);
            const float a0 = 6.2831853f * float(j) / 12.0f, a1 = 6.2831853f * float(j + 1) / 12.0f;
            const float quad[18] = {r0, a0, 3.0f, r1, a0, 3.0f, r1, a1, 3.0f,
                                    r0, a0, 3.0f, r1, a1, 3.0f, r0, a1, 3.0f};
            verts.insert(verts.end(), quad, quad + 18);
        }
    endMesh();
    m_latticeVbo = rhi()->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer, quint32(verts.size() * sizeof(float)));
    m_latticeUbo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(LatticeUbo));
    if (!m_latticeVbo->create() || !m_latticeUbo->create()) return false;
    m_latticeVboUploaded = false;
    m_latticeVertices = verts;

    m_latticeSrb = rhi()->newShaderResourceBindings();
    m_latticeSrb->setBindings({ QRhiShaderResourceBinding::uniformBuffer(
        0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, m_latticeUbo) });
    m_latticeSrb->create();

    // Il punto del tubo: cosh(rho) * asse + sinh(rho) * direzione, con l'asse
    // la geodetica (0, 0, sinh s, cosh s) e la direzione perpendicolare
    // (cos a, sin a, 0, 0); la normale e' la tangente della geodetica che esce
    // dall'asse (sceneTubeVertex di surface.vert, qui in forma chiusa). Nelle
    // sfere s = 0: l'asse e' l'origine e la direzione percorre tutta la sfera,
    // con la stessa formula (la sfera di raggio rho attorno al vertice). Poi la
    // matrice dell'istanza e la rotazione della vista; sullo schermo la carta
    // di Klein, con la profondita' di hyperbolicPerspectiveClip (common.glsl,
    // la stessa delle mesh e del ray marching), nella vista da fuori la palla
    // di Poincare' (come hyperbolicClip di surface.vert).
    const QString vs = QStringLiteral("#version 450\n")
        + loadShaderSource(QStringLiteral(":/shaders/common.glsl")) + QStringLiteral("\n")
        + panoramaShaderCode() + QStringLiteral(
        "layout(location = 0) in vec3 tube;\n"
        "layout(location = 1) in vec4 m0;\n"
        "layout(location = 2) in vec4 m1;\n"
        "layout(location = 3) in vec4 m2;\n"
        "layout(location = 4) in vec4 m3;\n")
        + QString::fromLatin1(kLatticeUboBlock) + QStringLiteral(
        "layout(location = 0) out vec3 v_pos;\n"
        "layout(location = 1) out vec4 v_normal;\n"
        "layout(location = 2) out float v_cover;\n"
        // S3: la distanza lungo il raggio, per la nebbia (zero altrove).
        "layout(location = 3) out float v_fogDepth;\n"
        // S3, la carta ortogonale: il lato della palla (< 0: l'altra
        // semisfera, il fragment scarta), come v_spherical.y delle mesh.
        "layout(location = 4) out float v_side;\n"
        // IL PANORAMA delle scene R3 (ub.euclid.w = 1): le longitudini e la
        // copia del punto (panoramaEyeClip), per lo scarto delle copie nel
        // fragment (panoramaWrongCopy). Zero altrove.
        "layout(location = 5) out vec4 v_panorama;\n"
        "float g_copy = 0.0;\n"
        "vec4 g_pano = vec4(0.0);\n"
        // S3: l'istanza dispari (ub.sphere.y = 2), come gl_InstanceIndex & 1
        // delle mesh: l'altra immagine in prospettiva, la palla di destra
        // nella carta ortogonale, specchiata lungo x come quella delle mesh
        // (sphericalChartPoint e sphericalChartVector di surface.vert).
        "float g_image = 0.0;\n"
        "const float CHART_CENTRE = ")
        + QString::number(kS3ChartBallCentre, 'f', 6) + QStringLiteral(";\n"
        "vec3 chartPoint(vec3 x) {\n"
        "    return (g_image > 0.5) ? vec3(CHART_CENTRE - x.x, x.yz) : vec3(x.x - CHART_CENTRE, x.yz);\n"
        "}\n"
        "vec3 chartVector(vec3 v) { return (g_image > 0.5) ? vec3(-v.x, v.yz) : v; }\n"
        ) + sphericalDepthShaderCode() + QStringLiteral(
        // In R3 (euclid.x) i punti hanno w = 1 e la proiezione e' quella di
        // sempre, anche ortogonale: niente palla di Poincare'. La vista da
        // fuori di H3 e di S3 (params.w) e' la stessa formula, x / (1 + w):
        // la palla di Poincare', la stereografica. In S3 in prospettiva la
        // profondita' e' la distanza lungo il raggio, da pi in poi per
        // l'altra immagine (sphericalClip di surface.vert).
        "vec4 toClip(vec4 h) {\n"
        // Il Panorama delle scene R3: le istanze sono gia' nell'occhio.
        "    if (ub.euclid.w > 0.5) return panoramaEyeClip(h.xyz, ub.proj, g_copy, g_pano);\n"
        "    if (ub.euclid.x > 0.5) return ub.proj * h;\n"
        "    if (ub.sphere.z > 0.5) return ub.proj * vec4(chartPoint(h.xyz), 1.0);\n"
        // Il semispazio di H3 (params.w = 2): il punto omogeneo (x, 1, z, w - y),
        // come le mesh (surface.vert, hyperbolicClip).
        "    if (ub.params.w > 1.5) return ub.proj * vec4(h.x, 1.0, h.z, h.w - h.y);\n"
        "    if (ub.params.w > 0.5) return ub.proj * vec4(h.xyz, 1.0 + h.w);\n"
        "    if (ub.sphere.x < 0.5) return hyperbolicPerspectiveClip(ub.proj, h);\n"
        "    vec4 clip = ub.proj * vec4(h.xyz, 1.0);\n"
        "    float along = atan(length(h.xyz), h.w) + 3.14159265 * g_image;\n"
        "    clip.z = sphericalClipZ(along, clip.w);\n"
        "    return clip;\n"
        "}\n"
        // Il punto a distanza r dall'asse lungo dir: in H3 sull'iperboloide,
        // in S3 sulla sfera, in R3 il cilindro (o la sfera) di sempre.
        "vec4 tubePoint(vec4 axis, vec4 dir, float r) {\n"
        "    if (ub.euclid.x > 0.5) return axis + r * dir;\n"
        "    return (ub.sphere.x > 0.5) ? cos(r) * axis + sin(r) * dir : cosh(r) * axis + sinh(r) * dir;\n"
        "}\n"
        "vec4 axisPoint(float s) {\n"
        "    if (ub.euclid.x > 0.5) return vec4(0.0, 0.0, s, 1.0);\n"
        "    return (ub.sphere.x > 0.5) ? vec4(0.0, 0.0, sin(s), cos(s)) : vec4(0.0, 0.0, sinh(s), cosh(s));\n"
        "}\n"
        // Dove il pezzo di R3 si dissolve: verso il suo bordo e, in ortogonale,
        // verso le facce della fetta.
        "float pieceCover(vec3 p) {\n"
        "    float cover = 1.0;\n"
        // In R3 il pezzo e' finito e non rimpicciolisce come in H3: verso il
        // suo bordo si dissolve, invece di finire di netto.
        "    if (ub.euclid.z > ub.euclid.y) cover *= 1.0 - smoothstep(ub.euclid.y, ub.euclid.z, length(p));\n"
        // In ortogonale il pezzo e' una fetta attorno al punto guardato: si
        // dissolve verso le sue facce (davanti e dietro), e tutto insieme
        // quando le celle diventano troppo piccole.
        "    if (ub.slab.w > 0.0) cover *= ub.slab.w * (1.0 - smoothstep(ub.slab.y, ub.slab.z, abs(p.z - ub.slab.x)));\n"
        "    return cover;\n"
        "}\n"
        // IL RETICOLO DELLE SCENE 4D (ub.hyper.x > 0): il punto p dello spigolo
        // in 3D, con le stesse formule delle mesh (project4D e stereoS3 di
        // surface.vert), e la derivata lungo d. In prospettiva e in stereografica
        // il punto e' p.xyz per un ingrandimento k (dall'osservatore), che vale
        // anche per le lunghezze di traverso: obs.w / (obs.w - w), e r / (r - w).
        // g_cell e g_cover: la cella e quanto si vede, qui (0 e 1 altrove).
        "float g_cell = 0.0;\n"
        "float g_cover = 1.0;\n"
        "float hyperScale(vec4 p) {\n"
        "    if (ub.hyper.x < 1.5) return 1.0;\n"
        "    if (ub.hyper.x < 2.5) return ub.observer.w / (ub.observer.w - p.w);\n"
        "    float r = length(p);\n"
        "    return (r < 1.0e-6) ? 1.0 : r / max(r - p.w, 1.0e-6 * r);\n"
        "}\n"
        "vec3 hyperPoint(vec4 p, float k) {\n"
        "    vec3 o = (ub.hyper.x > 1.5 && ub.hyper.x < 2.5) ? ub.observer.xyz : vec3(0.0);\n"
        "    return o + (p.xyz - o) * k;\n"
        "}\n"
        "vec3 hyperTangent(vec4 p, vec4 d) {\n"
        "    if (ub.hyper.x < 1.5) return d.xyz;\n"
        "    float k = hyperScale(p);\n"
        "    if (ub.hyper.x < 2.5) return d.xyz * k + (p.xyz - ub.observer.xyz) * (k * k * d.w / ub.observer.w);\n"
        "    float r = max(length(p), 1.0e-6);\n"
        "    float q = r / k;\n"
        "    return d.xyz * k + p.xyz * ((r * d.w - p.w * dot(p, d) / r) / (q * q));\n"
        "}\n"
        // Il riferimento affine dell'anello a s (0..1) dello spigolo da a a b:
        // origine nel punto, z lungo la linea; x e y sono quelli del suo mezzo
        // portati qui con la rotazione piu' corta, cosi' il tubo non si torce.
        // Una linea che si proietta in un punto non ha direzione: una qualunque.
        "mat4 hyperFrame(vec4 a, vec4 b, float s) {\n"
        "    vec4 d = b - a;\n"
        "    vec4 p = a + s * d;\n"
        "    vec3 t = hyperTangent(p, d);\n"
        "    vec3 h = hyperTangent(a + 0.5 * d, d);\n"
        "    float lt = length(t), lh = length(h);\n"
        "    h = (lh > 1.0e-7) ? h / lh : vec3(0.0, 0.0, 1.0);\n"
        "    t = (lt > 1.0e-7) ? t / lt : h;\n"
        "    vec3 g = abs(h);\n"
        "    vec3 e = (g.x <= g.y && g.x <= g.z) ? vec3(1.0, 0.0, 0.0) : (g.y <= g.z) ? vec3(0.0, 1.0, 0.0) : vec3(0.0, 0.0, 1.0);\n"
        "    vec3 n = normalize(cross(h, e));\n"
        "    n -= (h + t) * (dot(n, t) / max(1.0 + dot(h, t), 1.0e-3));\n"
        "    n = normalize(n - t * dot(n, t));\n"
        "    float k = hyperScale(p);\n"
        "    g_cell = ub.params.y * k;\n"
        "    if (ub.hyper.x > 1.5) g_cover = 1.0 - smoothstep(ub.hyper.y, ub.hyper.z, k);\n"
        "    return mat4(vec4(n, 0.0), vec4(cross(t, n), 0.0), vec4(t, 0.0), vec4(hyperPoint(p, k), 1.0));\n"
        "}\n"
        // LA GABBIA UNIFORME: il nastro e il disco si stendono sullo schermo,
        // larghi ub.screen.w pixel per parte a ogni distanza. La direzione
        // della linea viene da due suoi punti in coordinate omogenee, senza
        // dividere per w: dove le linee sono dritte (le prospettive e R3 in
        // ortogonale) bastano i due estremi, e vale anche per quelle che
        // passano dietro la camera; altrove (le viste da fuori, il Panorama)
        // la tangente dell'arco. Lo scarto e' proporzionale a w, quindi esatto
        // anche fra un anello e l'altro.
        // LE CELLE TROPPO PICCOLE SFUMANO: larghe sempre uguali, le linee
        // lontane si toccherebbero in una macchia piena (l'orlo della palla di
        // Poincare', il fondo del semispazio). La grandezza della cella sullo
        // schermo e' cell per la scala nel punto, misurata di traverso alla
        // linea (di scorcio la linea e' corta, la cella no): sotto 10
        // larghezze di linea la linea sfuma, sotto 2 non c'e'.
        // Rende i pixel per unita' di lunghezza nel punto (0: dietro la camera).
        "float pixelsPerUnit(mat4 m, vec4 axis, float r) {\n"
        "    vec4 ca = toClip(m * axis);\n"
        "    vec4 c1 = toClip(m * tubePoint(axis, vec4(1.0, 0.0, 0.0, 0.0), r));\n"
        "    vec4 c2 = toClip(m * tubePoint(axis, vec4(0.0, 1.0, 0.0, 0.0), r));\n"
        "    if (ca.w < 1.0e-6 || c1.w < 1.0e-6 || c2.w < 1.0e-6) return 0.0;\n"
        "    vec2 sa = ca.xy / ca.w;\n"
        "    return max(length((c1.xy / c1.w - sa) * ub.screen.xy), length((c2.xy / c2.w - sa) * ub.screen.xy)) / r;\n"
        "}\n"
        // IL RILIEVO: di quanto la linea sporge verso chi guarda, in profondita'
        // (NDC), se e' un tubo di raggio r: il gradiente della profondita' nel
        // punto, dalle tre direzioni ortogonali, per r. Vale in ogni spazio e
        // proiezione. Senza, linee e giunti sarebbero alla stessa profondita' e
        // ai vertici si vedrebbero i dischi appoggiati sopra.
        "float bulge(mat4 m, vec4 axis, float s, float r) {\n"
        "    vec4 along = (ub.euclid.x > 0.5) ? vec4(0.0, 0.0, 1.0, 0.0)\n"
        "               : (ub.sphere.x > 0.5) ? vec4(0.0, 0.0, cos(s), -sin(s)) : vec4(0.0, 0.0, cosh(s), sinh(s));\n"
        "    vec4 c0 = toClip(m * axis);\n"
        "    vec4 c1 = toClip(m * tubePoint(axis, vec4(1.0, 0.0, 0.0, 0.0), r));\n"
        "    vec4 c2 = toClip(m * tubePoint(axis, vec4(0.0, 1.0, 0.0, 0.0), r));\n"
        "    vec4 c3 = toClip(m * tubePoint(axis, along, r));\n"
        "    if (min(min(c0.w, c1.w), min(c2.w, c3.w)) < 1.0e-6) return 0.0;\n"
        "    return length(vec3(c1.z / c1.w, c2.z / c2.w, c3.z / c3.w) - c0.z / c0.w);\n"
        "}\n"
        "void uniformLine(mat4 m, float s, float edge) {\n"
        "    vec4 h = m * axisPoint(s);\n"
        "    float px = max(ub.screen.w, ub.screen.z);\n"
        "    vec2 across;\n"
        "    if (tube.z > 2.5) {\n"
        "        across = tube.x * vec2(cos(tube.y), sin(tube.y));\n"
        "    } else {\n"
        "        bool straight = ub.euclid.w < 0.5 && (ub.euclid.x > 0.5 || ub.params.w < 0.5);\n"
        "        float ds = edge / 64.0;\n"
        "        vec4 a = toClip(m * axisPoint(straight ? 0.0 : s - ds));\n"
        "        vec4 b = toClip(m * axisPoint(straight ? edge : s + ds));\n"
        "        vec2 along = (b.xy * a.w - a.xy * b.w) * ub.screen.xy;\n"
        "        float big = max(abs(along.x), abs(along.y));\n"
        "        along = (big > 0.0) ? normalize(along / big) : vec2(1.0, 0.0);\n"
        "        across = tube.y * vec2(-along.y, along.x);\n"
        "    }\n"
        // Dove si e' nella sezione, in raggi: il fragment ne fa il tondo.
        "    v_pos = (tube.z > 2.5) ? vec3(across, 0.0) : vec3(tube.y, 0.0, 0.0);\n"
        "    v_normal = vec4(0.0);\n"
        // In S3 la cella e' lo spigolo piu' corto (params.y), altrove il lato.
        "    v_cover = min(ub.screen.w / ub.screen.z, 1.0) * pieceCover(h.xyz) * g_cover;\n"
        "    float cell = (g_cell > 0.0) ? g_cell : ub.params.y;\n"
        "    float scale = pixelsPerUnit(m, axisPoint(s), 0.02 * cell);\n"
        "    float depth = 0.0;\n"
        "    if (scale > 0.0) {\n"
        "        v_cover *= smoothstep(4.0 * px, 20.0 * px, scale * cell);\n"
        "        depth = bulge(m, axisPoint(s), s, min(px / scale, cell)) * sqrt(max(0.0, 1.0 - dot(v_pos, v_pos)));\n"
        "    }\n"
        "    v_fogDepth = 0.0;\n"
        "    v_side = 1.0;\n"
        "    if (ub.sphere.z > 0.5) v_side = (g_image > 0.5) ? -h.w : h.w;\n"
        "    else if (ub.sphere.x > 0.5 && ub.params.w < 0.5) v_fogDepth = atan(length(h.xyz), h.w) + 3.14159265 * g_image;\n"
        "    vec4 clip = toClip(h);\n"
        "    clip.xy += across * px / ub.screen.xy * clip.w;\n"
        "    clip.z -= depth * clip.w;\n"
        "    gl_Position = clip;\n"
        "    v_panorama = g_pano;\n"
        "}\n"
        "void main() {\n"
        "    bool spherical = ub.sphere.x > 0.5;\n"
        "    g_image = (spherical && ub.sphere.y > 1.5) ? float(gl_InstanceIndex & 1) : 0.0;\n"
        "    float rho = ub.params.x;\n"
        // IN S3 la lunghezza dello spigolo e' dell'istanza: gli spigoli delle
        // celle divise non sono tutti uguali. Il riferimento e' ortogonale, e la
        // prima colonna arriva moltiplicata per la lunghezza
        // (prepareSphericalLattice; 1 per le sfere dei vertici).
        "    vec4 c0 = m0;\n"
        "    float edge = ub.params.y;\n"
        "    if (spherical) { edge = length(m0); c0 = m0 / edge; }\n"
        // NEL PANORAMA ogni istanza c'e' tre volte, una per copia (la cucitura
        // dietro la camera, prepareFlatLattice): la copia nella w della prima
        // colonna, che in una matrice affine vale 0.
        "    if (ub.euclid.w > 0.5) { g_copy = m0.w; c0.w = 0.0; }\n"
        "    float s = tube.x * edge;\n"
        // IN 4D l'istanza e' i due estremi dello spigolo (m0 e m1): il
        // riferimento e' dell'anello, che sta nella sua origine. I tubi crescono
        // con l'ingrandimento della proiezione, come le celle, fino a 3 volte:
        // verso il polo e l'osservatore coprirebbero tutto il resto.
        "    mat4 placed = mat4(c0, m1, m2, m3);\n"
        "    if (ub.hyper.x > 0.5) {\n"
        "        placed = hyperFrame(m0, m1, (tube.z > 2.5) ? 0.0 : tube.x);\n"
        "        s = 0.0;\n"
        "        edge = g_cell;\n"
        "        rho *= min(g_cell / ub.params.y, 3.0);\n"
        "    }\n"
        "    vec4 axis = axisPoint(s);\n"
        "    float sb = sqrt(max(0.0, 1.0 - tube.z * tube.z));\n"
        "    vec4 d = vec4(cos(tube.y) * sb, sin(tube.y) * sb, tube.z, 0.0);\n"
        "    mat4 m = ub.view * placed;\n"
        // IN 4D UNA LINEA CHE PASSA PER LA CAMERA (con 2 o 4 parti gli assi della
        // scena sono linee, e in stereografica ci arrivano) la chiuderebbe
        // dentro il tubo: il raggio non supera 0.06 volte la distanza dalla
        // camera, e a ridosso (hyper.w) la linea sfuma. In ortogonale non serve.
        "    if (ub.hyper.x > 0.5 && ub.params.w < 0.5) {\n"
        "        float away = length(m[3].xyz);\n"
        "        rho = min(rho, 0.06 * away);\n"
        "        g_cover *= smoothstep(ub.hyper.w, 2.5 * ub.hyper.w, away);\n"
        "    }\n"
        // L'altra immagine: il punto opposto (-I, un'isometria di S3). Solo in
        // prospettiva: nella carta ortogonale l'istanza e' la palla.
        "    if (g_image > 0.5 && ub.params.w < 0.5) m = -m;\n"
        "    if (ub.screen.w > 0.0) {\n"
        "        uniformLine(m, (tube.z > 2.5) ? 0.0 : s, edge);\n"
        "        return;\n"
        "    }\n"
        // Il raggio del tubo sullo schermo, a questo anello: l'asse e due punti
        // del bordo a 90 gradi (x e y sono perpendicolari all'asse, e nelle
        // sfere al centro). Sotto il minimo il tubo si allarga di k e la
        // copertura scende a 1/k. L'asse dietro la camera: com'e'.
        "    float cover = 1.0;\n"
        "    vec4 ca = toClip(m * axis);\n"
        "    vec4 c1 = toClip(m * tubePoint(axis, vec4(1.0, 0.0, 0.0, 0.0), rho));\n"
        "    vec4 c2 = toClip(m * tubePoint(axis, vec4(0.0, 1.0, 0.0, 0.0), rho));\n"
        "    if (ca.w > 1.0e-6 && c1.w > 1.0e-6 && c2.w > 1.0e-6) {\n"
        "        vec2 sa = ca.xy / ca.w;\n"
        "        float r = max(length((c1.xy / c1.w - sa) * ub.screen.xy), length((c2.xy / c2.w - sa) * ub.screen.xy));\n"
        "        if (r < ub.screen.z) {\n"
        "            float k = min(ub.screen.z / max(r, 1.0e-4), 64.0);\n"
        "            rho *= k;\n"
        "            cover = 1.0 / k;\n"
        "        }\n"
        "    }\n"
        "    vec4 p = m * tubePoint(axis, d, rho);\n"
        "    v_pos = p.xyz;\n"
        "    v_normal = (ub.euclid.x > 0.5) ? m * d\n"
        "             : spherical ? m * (-sin(rho) * axis + cos(rho) * d) : m * (sinh(rho) * axis + cosh(rho) * d);\n"
        "    v_fogDepth = 0.0;\n"
        "    v_side = 1.0;\n"
        // S3: in prospettiva la distanza lungo il raggio per la nebbia; nelle
        // viste da fuori la luce e' euclidea sul modello, la carta la fa il
        // vertex (dalla sola parte xyz il fragment non sa il segno di w):
        // punto e normale nella carta (sphericalViewNormalOf di surface.vert).
        "    if (spherical) {\n"
        "        if (ub.sphere.z > 0.5) {\n"
        "            v_normal = vec4(chartVector(v_normal.w * p.xyz - p.w * v_normal.xyz), 0.0);\n"
        "            v_pos = chartPoint(p.xyz);\n"
        "            v_side = (g_image > 0.5) ? -p.w : p.w;\n"
        "        } else if (ub.params.w > 0.5) {\n"
        "            v_normal = vec4(v_normal.xyz - p.xyz * (v_normal.w / (1.0 + p.w)), 0.0);\n"
        "            v_pos = p.xyz / (1.0 + p.w);\n"
        "        } else {\n"
        "            v_fogDepth = atan(length(p.xyz), p.w) + 3.14159265 * g_image;\n"
        "        }\n"
        "    }\n"
        "    v_cover = cover * pieceCover(p.xyz) * g_cover;\n"
        "    gl_Position = toClip(p);\n"
        "    v_panorama = g_pano;\n"
        "}\n");
    // La luce come gli oggetti in H3 (surface.frag, HYPERBOLIC): in prospettiva
    // il coseno fra la normale e il raggio che forma l'immagine,
    // sull'iperboloide; nella vista da fuori euclidea, sulla normale del modello.
    const QString fs = QStringLiteral("#version 450\n"
        "layout(location = 0) in vec3 v_pos;\n"
        "layout(location = 1) in vec4 v_normal;\n"
        "layout(location = 2) in float v_cover;\n"
        "layout(location = 3) in float v_fogDepth;\n"
        "layout(location = 4) in float v_side;\n"
        "layout(location = 5) in vec4 v_panorama;\n"
        "layout(location = 0) out vec4 fragColor;\n")
        + QString::fromLatin1(kLatticeUboBlock) + panoramaFragmentShaderCode() + halfSpaceShaderCode() + QStringLiteral(
        "void main() {\n"
        // Il Panorama: la copia giusta per la cucitura dietro la camera.
        "    if (ub.euclid.w > 0.5 && panoramaWrongCopy(v_panorama)) discard;\n"
        // S3, la carta ortogonale: la parte nell'altra semisfera la disegna l'altra palla.
        "    if (v_side < 0.0) discard;\n"
        "    float c;\n"
        // In R3 la luce euclidea: il coseno fra la normale e il raggio di
        // vista (in ortogonale l'asse z della camera).
        "    if (ub.euclid.x > 0.5) {\n"
        "        vec3 n = v_normal.xyz / max(length(v_normal.xyz), 1.0e-12);\n"
        "        c = (ub.params.w > 0.5) ? n.z : -dot(n, v_pos) / max(length(v_pos), 1.0e-6);\n"
        // In S3 come le mesh (surface.frag, SPHERICAL): in prospettiva il
        // coseno col raggio verso la camera, N.w / |P.xyz|; da fuori la
        // normale del modello, gia' nella carta.
        "    } else if (ub.sphere.x > 0.5) {\n"
        "        c = (ub.params.w > 0.5) ? v_normal.z / max(length(v_normal.xyz), 1.0e-12)\n"
        "                                : v_normal.w / max(length(v_pos), 1.0e-6);\n"
        // Il semispazio: la normale del modello contro l'asse di vista
        // (halfSpaceViewCosine, halfSpaceShaderCode).
        "    } else if (ub.params.w > 1.5) {\n"
        "        c = halfSpaceViewCosine(ub.proj, v_pos, v_normal);\n"
        "    } else if (ub.params.w > 0.5) {\n"
        "        vec3 nm = v_normal.xyz - v_pos * (v_normal.w / (1.0 + sqrt(1.0 + dot(v_pos, v_pos))));\n"
        "        c = nm.z / max(length(nm), 1.0e-12);\n"
        "    } else {\n"
        "        c = -v_normal.w / max(length(v_pos), 1.0e-6);\n"
        "    }\n"
        "    float diff = (0.3 + 0.7 * abs(c)) * ub.params.z;\n"
        // La gabbia uniforme: luce propria, il colore scelto in mezzo alla linea
        // e il chiaroscuro di un tubo verso i bordi, che le linee di pochi
        // pixel non hanno (sarebbero solo piu' scure); dove e' sfumata del
        // tutto non scrive la profondita'.
        "    if ((ub.screen.w > 0.0 || ub.hyper.x > 0.5) && v_cover < 0.004) discard;\n"
        "    if (ub.screen.w > 0.0)\n"
        "        diff = 1.0 - 0.7 * smoothstep(1.0, 3.0, ub.screen.w) * (1.0 - sqrt(max(0.0, 1.0 - dot(v_pos.xy, v_pos.xy))));\n"
        "    vec3 rgb = ub.color.rgb * diff;\n"
        // La nebbia di S3, come le mesh (surface.frag, sphericalFog).
        "    if (ub.sphere.x > 0.5) rgb = mix(ub.fog.rgb, rgb, exp(-ub.fog.a * max(v_fogDepth, 0.0)));\n"
        "    fragColor = vec4(rgb, v_cover);\n"
        "}\n");
    const QShader vsShader = bakeShader(vs.toUtf8(), QShader::VertexStage);
    const QShader fsShader = bakeShader(fs.toUtf8(), QShader::FragmentStage);
    if (!vsShader.isValid() || !fsShader.isValid()) return false;

    m_latticePipeline = rhi()->newGraphicsPipeline();
    m_latticePipeline->setTopology(QRhiGraphicsPipeline::Triangles);
    QRhiVertexInputLayout layout;
    layout.setBindings({ { 3 * sizeof(float) },
                         { 16 * sizeof(float), QRhiVertexInputBinding::PerInstance } });
    layout.setAttributes({ { 0, 0, QRhiVertexInputAttribute::Float3, 0 },
                           { 1, 1, QRhiVertexInputAttribute::Float4, 0 },
                           { 1, 2, QRhiVertexInputAttribute::Float4, 4 * sizeof(float) },
                           { 1, 3, QRhiVertexInputAttribute::Float4, 8 * sizeof(float) },
                           { 1, 4, QRhiVertexInputAttribute::Float4, 12 * sizeof(float) } });
    m_latticePipeline->setVertexInputLayout(layout);
    m_latticePipeline->setShaderStages({ { QRhiShaderStage::Vertex, vsShader }, { QRhiShaderStage::Fragment, fsShader } });
    m_latticePipeline->setShaderResourceBindings(m_latticeSrb);
    m_latticePipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    m_latticePipeline->setSampleCount(renderTarget()->sampleCount());
    m_latticePipeline->setDepthTest(true);
    m_latticePipeline->setDepthWrite(true);
    // I tubi allargati sotto il pixel sono trasparenti (v_cover): si fondono
    // su cio' che c'e' gia', percio' il reticolo si disegna dopo gli opachi.
    // I tubi interi hanno copertura 1: come prima.
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    m_latticePipeline->setTargetBlends({ blend });
    m_latticePipeline->setCullMode(QRhiGraphicsPipeline::None);
    return m_latticePipeline->create();
}

void GLWidget::prepareHyperbolicLattice(QRhiResourceUpdateBatch *updates, const QSize &outputSize)
{
    if (!m_hyperbolic || !m_sceneLattice || m_isFlatView) return;
    const bool whole = hyperbolicOutsideView();
    const LatticePiece &piece = hyperbolicLatticePiece();
    if (!m_latticePipeline && !createLatticePipeline()) {
        releaseSceneLattice();
        m_sceneLattice = false;   // niente istanze su questo dispositivo: il reticolo resta spento
        return;
    }
    if (!m_latticeVboUploaded) {
        updates->uploadStaticBuffer(m_latticeVbo, m_latticeVertices.data());
        m_latticeVboUploaded = true;
    }
    // Solo gli spigoli entro la densita' scelta: i primi, sono in ordine di
    // distanza. In prospettiva tutti col tubo di 8 anelli; nella vista da fuori
    // le quattro fasce (kLatticeArcAlong), fino a 2 raggi, a
    // hyperbolicLatticeFineReach, un raggio oltre, e il resto. Le sfere dei
    // vertici intere fino a hyperbolicLatticeFineReach.
    m_latticeDrawn = hyperbolicLatticeDrawnEdges();
    const double fineReach = hyperbolicLatticeFineReach();
    const auto countWithin = [](const std::vector<double> &reach, double limit) {
        return int(std::upper_bound(reach.begin(), reach.end(), limit) - reach.begin());
    };
    const double tierLimit[3] = { kLatticeArcReach0, fineReach, fineReach + 1.0 };
    // Le fasce non tornano indietro: coi tubi sottilissimi (lo spessore 1, il
    // default dal 2026-12-02) hyperbolicLatticeFineReach sta prima dei 2
    // raggi della prima fascia, e la seconda finiva prima di cominciare: un
    // conteggio negativo, che il draw prendeva come un numero enorme di istanze.
    for (int tier = 0; tier < 3; ++tier) {
        m_latticeTierEnd[tier] = whole ? std::min(countWithin(piece.reach, tierLimit[tier]), m_latticeDrawn)
                                         : m_latticeDrawn;
        if (tier > 0) m_latticeTierEnd[tier] = std::max(m_latticeTierEnd[tier], m_latticeTierEnd[tier - 1]);
    }
    m_latticeTierEnd[3] = m_latticeDrawn;
    m_latticeVerticesDrawn = 0;
    m_latticeVerticesFine = 0;
    if (m_latticeDrawn > 0) {
        m_latticeVerticesDrawn = countWithin(piece.vertexReach, piece.reach[size_t(m_latticeDrawn) - 1] + 1e-9);
        m_latticeVerticesFine = whole ? std::min(countWithin(piece.vertexReach, fineReach), m_latticeVerticesDrawn)
                                        : m_latticeVerticesDrawn;
    }
    m_latticeWholeDraw = whole;
    QMatrix4x4 view;   // identita'
    if (whole) {
        // VISTA DA FUORI: la palla e' centrata nel centro della scena, quindi
        // il pezzo sta attorno alla cella centrale e gli spigoli restano dove
        // sono: le istanze si caricano una volta (in float bastano: si guarda
        // da fuori, l'errore e' sotto il pixel), e a ogni fotogramma cambia
        // solo la rotazione della vista (curvedViewer, nel mondo girato
        // dall'ambiente). Tutti gli spigoli, poi tutti i vertici.
        if (!m_latticeWholeInstances) {
            const size_t total = piece.edges.size() + piece.vertices.size();
            std::vector<float> instances(total * 16);
            for (size_t e = 0; e < piece.edges.size(); ++e) latticeMatrixToFloats(piece.edges[e], &instances[e * 16]);
            for (size_t v = 0; v < piece.vertices.size(); ++v)
                latticeMatrixToFloats(piece.vertices[v], &instances[(piece.edges.size() + v) * 16]);
            m_latticeWholeInstances = rhi()->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                                       quint32(instances.size() * sizeof(float)));
            if (!m_latticeWholeInstances->create()) {
                releaseSceneLattice();
                m_sceneLattice = false;
                return;
            }
            updates->uploadStaticBuffer(m_latticeWholeInstances, instances.data());
        }
        m_latticeVertexInstance = int(piece.edges.size());
        const H3::Matrix toView = H3::inverse(curvedViewer(curvedWorldCamera()));
        latticeMatrixToFloats(toView, view.data());
    } else {
        // PROSPETTIVA: la cella della camera, poi ogni spigolo nel riferimento
        // della camera, in double (ogni spigolo ricentrato su se stesso).
        // Nel mondo girato dalle rotazioni dell'ambiente (curvedWorldCamera).
        // Dopo gli spigoli disegnati, i vertici disegnati.
        const H3::Matrix camera = curvedWorldCamera();
        m_h3LatticeCell = H3::honeycomb435CellOf(m_h3LatticeCell, camera * H3::origin());
        const H3::Matrix toCamera = H3::inverse(camera) * m_h3LatticeCell;
        m_flatOrthoKeyValid = false;   // le istanze diventano quelle di H3
        const quint32 bytes = quint32(std::max<size_t>(1, piece.edges.size() + piece.vertices.size()) * 16 * sizeof(float));
        if (!m_latticeInstances || m_latticeInstances->size() < bytes) {
            delete m_latticeInstances;
            m_latticeInstances = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, bytes);
            if (!m_latticeInstances->create()) {
                releaseSceneLattice();
                m_sceneLattice = false;
                return;
            }
        }
        std::vector<float> instances(size_t(m_latticeDrawn + m_latticeVerticesDrawn) * 16);
        for (size_t e = 0; e < size_t(m_latticeDrawn); ++e)
            latticeMatrixToFloats(toCamera * piece.edges[e], &instances[e * 16]);
        for (size_t v = 0; v < size_t(m_latticeVerticesDrawn); ++v)
            latticeMatrixToFloats(toCamera * piece.vertices[v], &instances[(size_t(m_latticeDrawn) + v) * 16]);
        m_latticeVertexInstance = m_latticeDrawn;
        if (!instances.empty())
            updates->updateDynamicBuffer(m_latticeInstances, 0, quint32(instances.size() * sizeof(float)), instances.data());
    }

    LatticeUbo u{};
    const QMatrix4x4 proj = rhi()->clipSpaceCorrMatrix() * m_projection;
    memcpy(u.proj, proj.constData(), sizeof(u.proj));
    memcpy(u.view, view.constData(), sizeof(u.view));
    // Il colore base della scena (setSceneLatticeColor); la luce lo modula come sempre.
    u.color[0] = float(m_sceneLatticeColor.redF());
    u.color[1] = float(m_sceneLatticeColor.greenF());
    u.color[2] = float(m_sceneLatticeColor.blueF());
    u.color[3] = 1.0f;
    u.params[0] = float(hyperbolicLatticeTubeRadius());   // in raggi, dallo spessore in unita' della scena
    u.params[1] = float(H3::honeycomb435EdgeLength());
    u.params[2] = m_objects.front()->lightIntensity;   // la luce dell'ambiente
    // La vista da fuori: 1 la palla di Poincare', 2 il semispazio.
    u.params[3] = (projectionMode == Ortho4D) ? 1.0f : hyperbolicHalfSpaceView() ? 2.0f : 0.0f;
    u.screen[0] = 0.5f * float(outputSize.width());
    u.screen[1] = 0.5f * float(outputSize.height());
    u.screen[2] = kLatticeMinPixelRadius;
    u.screen[3] = m_sceneLatticeUniform ? float(uniformLatticePixelRadius(outputSize)) : 0.0f;
    updates->updateDynamicBuffer(m_latticeUbo, 0, sizeof(LatticeUbo), &u);
}

void GLWidget::prepareFlatLattice(QRhiResourceUpdateBatch *updates, const QSize &outputSize)
{
    if (curvedSpace() || !sceneLatticeShown() || m_isFlatView) return;
    const FlatLatticePiece &piece = flatLatticePiece();
    if (!m_latticePipeline && !createLatticePipeline()) {
        releaseSceneLattice();
        m_sceneLattice = false;   // niente istanze su questo dispositivo: il reticolo resta spento
        return;
    }
    if (!m_latticeVboUploaded) {
        updates->uploadStaticBuffer(m_latticeVbo, m_latticeVertices.data());
        m_latticeVboUploaded = true;
    }
    // IL MONDO GIRATO DALL'AMBIENTE: il reticolo gira con la scena attorno al
    // centro, come gli oggetti (placementPrefix) e come in H3.
    QMatrix4x4 world;
    world.rotate(m_sceneRotation.rotation);
    const QMatrix4x4 toCamera = m_view * world;
    if (projectionMode == Ortho4D) {
        prepareFlatLatticeOrtho(updates, outputSize, toCamera);
        return;
    }
    m_flatOrthoKeyValid = false;   // le istanze qui sotto sono del pezzo della prospettiva
    // Gli spigoli entro la densita', tutti col tubo della prospettiva, e le
    // sfere dei loro vertici, tutte intere.
    m_latticeDrawn = flatLatticeDrawnEdges();
    for (int &end : m_latticeTierEnd) end = m_latticeDrawn;
    m_latticeVerticesDrawn = 0;
    if (m_latticeDrawn > 0)
        m_latticeVerticesDrawn = int(std::upper_bound(piece.vertexReach.begin(), piece.vertexReach.end(),
                                                      piece.reach[size_t(m_latticeDrawn) - 1] + 1e-9)
                                     - piece.vertexReach.begin());
    m_latticeVerticesFine = m_latticeVerticesDrawn;
    m_latticeWholeDraw = false;
    // IL PANORAMA: ogni spigolo e ogni vertice in tre copie consecutive, la
    // copia nella w della prima colonna (il vertex shader, panoramaEyeClip),
    // per la cucitura dietro la camera come le mesh. Gli spigoli entro due lati
    // dalla camera, che nella vista coprono angoli grandi, col tubo di 32
    // anelli (si curvano), gli altri con quello di 8 (drawSceneLattice).
    const int copies = flatLatticeCopies();
    m_flatPanoramaNear = 0;
    if (copies > 1)
        m_flatPanoramaNear = std::min(m_latticeDrawn, int(std::upper_bound(piece.reach.begin(), piece.reach.end(), 2.0)
                                                          - piece.reach.begin()));

    // Il pezzo si sposta nella cella della camera, letta nel reticolo girato:
    // il centro di cella piu' vicino (i centri stanno sui multipli del lato).
    const float side = float(m_flatLatticeSide);
    const QVector3D camera = m_sceneRotation.rotation.conjugated().rotatedVector(m_cameraPos) / side;
    const QVector3D cell(std::round(camera.x()), std::round(camera.y()), std::round(camera.z()));
    // Il tubo canonico va lungo z: girato su x o su y per gli altri spigoli.
    QMatrix4x4 turn[3];
    turn[0].rotate(90.0f, 0.0f, 1.0f, 0.0f);    // z -> x
    turn[1].rotate(-90.0f, 1.0f, 0.0f, 0.0f);   // z -> y
    const quint32 bytes = quint32(std::max<size_t>(1, piece.edges.size() + piece.vertices.size()) * 16 * sizeof(float)
                                  * size_t(copies));
    if (!m_latticeInstances || m_latticeInstances->size() < bytes) {
        delete m_latticeInstances;
        m_latticeInstances = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, bytes);
        if (!m_latticeInstances->create()) {
            releaseSceneLattice();
            m_sceneLattice = false;
            return;
        }
    }
    std::vector<float> instances(size_t(m_latticeDrawn + m_latticeVerticesDrawn) * 16 * size_t(copies));
    const auto put = [&](size_t at, const QMatrix4x4 &m) {
        for (int k = 0; k < copies; ++k) {
            float *f = &instances[(at * size_t(copies) + size_t(k)) * 16];
            memcpy(f, m.constData(), 16 * sizeof(float));
            if (copies > 1) f[3] = float(k);   // la w della prima colonna: la copia
        }
    };
    for (size_t e = 0; e < size_t(m_latticeDrawn); ++e) {
        const QVector4D &edge = piece.edges[e];
        QMatrix4x4 m = toCamera;
        m.translate((cell + edge.toVector3D()) * side);
        m *= turn[int(edge.w())];
        put(e, m);
    }
    for (size_t v = 0; v < size_t(m_latticeVerticesDrawn); ++v) {
        QMatrix4x4 m = toCamera;
        m.translate((cell + piece.vertices[v]) * side);
        put(size_t(m_latticeDrawn) + v, m);
    }
    m_latticeVertexInstance = m_latticeDrawn * copies;
    if (!instances.empty())
        updates->updateDynamicBuffer(m_latticeInstances, 0, quint32(instances.size() * sizeof(float)), instances.data());

    LatticeUbo u{};
    const QMatrix4x4 proj = rhi()->clipSpaceCorrMatrix() * m_projection;
    memcpy(u.proj, proj.constData(), sizeof(u.proj));
    const QMatrix4x4 identity;
    memcpy(u.view, identity.constData(), sizeof(u.view));
    u.color[0] = float(m_sceneLatticeColor.redF());
    u.color[1] = float(m_sceneLatticeColor.greenF());
    u.color[2] = float(m_sceneLatticeColor.blueF());
    u.color[3] = 1.0f;
    u.params[0] = float(m_sceneLatticeThickness);   // in unita' della scena: niente raggi
    u.params[1] = side;
    u.params[2] = m_objects.front()->lightIntensity;
    u.params[3] = (projectionMode == Ortho4D) ? 1.0f : 0.0f;
    u.screen[0] = 0.5f * float(outputSize.width());
    u.screen[1] = 0.5f * float(outputSize.height());
    u.screen[2] = kLatticeMinPixelRadius;
    u.screen[3] = m_sceneLatticeUniform ? float(uniformLatticePixelRadius(outputSize)) : 0.0f;
    // LA DISSOLVENZA: finisce dove il bordo del pezzo e' piu' vicino alla
    // camera (la camera sta nella sua cella, a mezza diagonale al piu' dal
    // centro), e comincia tanto prima quanto il pezzo e' grande: col solo cubo
    // centrale nessuna, col pezzo intero sul 45% della distanza.
    const double reach = flatLatticeReachSides();
    const double full = piece.reach.empty() ? reach : piece.reach.back();
    const double end = std::max(reach - kFlatLatticeCellHalfDiagonal, 0.0);
    const double width = 0.45 * end * std::clamp((reach - 1.5) / std::max(full - 1.5, 1e-9), 0.0, 1.0);
    u.euclid[0] = 1.0f;
    u.euclid[1] = float((end - width) * double(side));
    u.euclid[2] = width > 0.0 ? float(end * double(side)) : u.euclid[1];
    u.euclid[3] = copies > 1 ? 1.0f : 0.0f;
    updates->updateDynamicBuffer(m_latticeUbo, 0, sizeof(LatticeUbo), &u);
}

// IL {4,3,4} IN ORTOGONALE: GRANDE QUANTO LA FINESTRA (decisione dell'utente,
// 2026-12-06). La palla di 8 lati attorno alla camera, vista in parallelo da
// lontano, era una sfera di cubi in mezzo allo schermo. Qui il pezzo si fa per
// la finestra: gli spigoli col punto di mezzo in un cilindro attorno all'asse
// della vista, largo quanto la mezza diagonale della finestra piu' un lato (il
// bordo resta fuori dallo schermo), e spesso 2 D attorno al punto che la camera
// guarda (a camDist lungo l'asse, dove render() misura la finestra). D dalla
// densita': da mezzo lato (uno strato di cubi) a tutta la larghezza, entro un
// tetto di spigoli (circa 3 per cella, in pi R^2 2 D celle). Quando il tetto
// non lascia neanche un lato di spessore (celle di poche decine di pixel) il
// reticolo sfuma, e sotto mezzo lato non si disegna. Le righe orizzontali rade
// e le verticali fitte guardando di sbieco restano: e' la proiezione
// parallela (detto all'utente). Molti spigoli: il tubo corto e le sfere
// semplici, come gli spigoli fitti di S3.
#if defined(Q_OS_IOS) || defined(Q_OS_ANDROID)
static constexpr double kFlatOrthoBudget = 8000.0;
#else
static constexpr double kFlatOrthoBudget = 30000.0;
#endif
static constexpr int kFlatOrthoDenseEdges = 2000;

void GLWidget::prepareFlatLatticeOrtho(QRhiResourceUpdateBatch *updates, const QSize &outputSize,
                                       const QMatrix4x4 &toCamera)
{
    m_latticeWholeDraw = false;
    m_flatOrthoDepth = 0.0;
    m_flatOrthoFade = 0.0;
    const auto nothing = [this]() {
        m_latticeDrawn = 0;
        m_latticeVerticesDrawn = 0;
        m_flatOrthoKeyValid = false;
    };
    const double side = m_flatLatticeSide;
    const double p00 = double(m_projection(0, 0)), p11 = double(m_projection(1, 1));
    bool invertible = false;
    const QMatrix4x4 fromCamera = toCamera.inverted(&invertible);
    if (std::abs(p00) < 1e-12 || std::abs(p11) < 1e-12 || side <= 0.0 || !invertible) return nothing();
    // La finestra (con lo spostamento di una cattura), la sua mezza diagonale
    // in lati, il tetto dello spessore e la dissolvenza.
    const double halfW = 1.0 / std::abs(p00), halfH = 1.0 / std::abs(p11);
    const double cx = -double(m_projection(0, 3)) / p00, cy = -double(m_projection(1, 3)) / p11;
    double camDist = double(m_cameraPos.length());
    if (camDist < 0.1) camDist = 4.0;   // come render()
    const double radius = std::sqrt(halfW * halfW + halfH * halfH) / side + 1.0;
    const double cap = std::min(radius, kFlatOrthoBudget / (6.0 * M_PI * radius * radius));
    const double f = std::clamp((cap - 0.5) / 0.5, 0.0, 1.0);
    const double alpha = f * f * (3.0 - 2.0 * f);
    if (alpha <= 0.0) return nothing();
    const double depth = 0.5 + m_sceneLatticeDensity * (std::max(cap, 0.5) - 0.5);
    m_flatOrthoDepth = depth * side;
    m_flatOrthoFade = alpha;

    // Il punto guardato e l'asse della vista nel reticolo (in lati). Il pezzo
    // si rifa' quando cambia di un ottavo di lato, di mezzo millesimo di
    // radiante, o cambiano finestra, spessore e lato.
    const QVector3D target = fromCamera.map(QVector3D(float(cx), float(cy), float(-camDist))) / float(side);
    const QVector3D axis = fromCamera.mapVector(QVector3D(0.0f, 0.0f, 1.0f)).normalized();
    const double key[9] = { std::round(target.x() * 8.0), std::round(target.y() * 8.0), std::round(target.z() * 8.0),
                            std::round(axis.x() * 2000.0), std::round(axis.y() * 2000.0), std::round(axis.z() * 2000.0),
                            std::round(radius * 8.0), std::round(depth * 8.0), side };
    if (!m_flatOrthoKeyValid || !std::equal(key, key + 9, m_flatOrthoKey)) {
        // I vertici del reticolo stanno nei mezzi interi (i centri dei cubi
        // nei multipli del lato, come in prospettiva): si scorrono le colonne
        // lungo l'asse del reticolo piu' vicino a quello della vista, e in
        // ognuna solo il tratto dentro la fetta.
        const double n[3] = { axis.x(), axis.y(), axis.z() };
        const double t[3] = { target.x(), target.y(), target.z() };
        int a = 0;
        for (int k = 1; k < 3; ++k)
            if (std::abs(n[k]) > std::abs(n[a])) a = k;
        const int b = (a + 1) % 3, c = (a + 2) % 3;
        const double r2 = radius * radius;
        const auto inside = [&](const double p[3]) {
            const double d0 = p[0] - t[0], d1 = p[1] - t[1], d2 = p[2] - t[2];
            const double dz = d0 * n[0] + d1 * n[1] + d2 * n[2];
            return std::abs(dz) <= depth && d0 * d0 + d1 * d1 + d2 * d2 - dz * dz <= r2;
        };
        const auto extent = [&](int k) {
            return radius * std::sqrt(std::max(0.0, 1.0 - n[k] * n[k])) + depth * std::abs(n[k]) + 1.0;
        };
        const double eb = extent(b), ec = extent(c);
        const size_t limit = size_t(1.5 * kFlatOrthoBudget);
        std::vector<QVector4D> edges;
        std::vector<QVector3D> vertices;
        for (int ib = int(std::floor(t[b] - eb)); ib <= int(std::ceil(t[b] + eb)) && edges.size() < limit; ++ib)
            for (int ic = int(std::floor(t[c] - ec)); ic <= int(std::ceil(t[c] + ec)); ++ic) {
                double v[3];
                v[b] = ib + 0.5;
                v[c] = ic + 0.5;
                const double rest = n[b] * (v[b] - t[b]) + n[c] * (v[c] - t[c]);
                double lo = (-(depth + 1.0) - rest) / n[a], hi = ((depth + 1.0) - rest) / n[a];
                if (lo > hi) std::swap(lo, hi);
                for (int ia = int(std::ceil(t[a] + lo - 0.5)); ia <= int(std::floor(t[a] + hi - 0.5)); ++ia) {
                    v[a] = ia + 0.5;
                    if (inside(v)) vertices.emplace_back(float(v[0]), float(v[1]), float(v[2]));
                    for (int k = 0; k < 3; ++k) {
                        double mid[3] = { v[0], v[1], v[2] };
                        mid[k] += 0.5;
                        if (inside(mid)) edges.emplace_back(float(v[0]), float(v[1]), float(v[2]), float(k));
                    }
                }
            }
        // Le istanze nel reticolo: il tubo canonico va lungo z, girato su x o su y.
        QMatrix4x4 turn[3];
        turn[0].rotate(90.0f, 0.0f, 1.0f, 0.0f);    // z -> x
        turn[1].rotate(-90.0f, 1.0f, 0.0f, 0.0f);   // z -> y
        const size_t count = edges.size() + vertices.size();
        const quint32 bytes = quint32(std::max<size_t>(1, count) * 16 * sizeof(float));
        if (!m_latticeInstances || m_latticeInstances->size() < bytes) {
            delete m_latticeInstances;
            m_latticeInstances = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, bytes);
            if (!m_latticeInstances->create()) {
                releaseSceneLattice();
                m_sceneLattice = false;
                return;
            }
        }
        std::vector<float> instances(count * 16);
        const float s = float(side);
        for (size_t e = 0; e < edges.size(); ++e) {
            QMatrix4x4 m;
            m.translate(edges[e].toVector3D() * s);
            m *= turn[int(edges[e].w())];
            memcpy(&instances[e * 16], m.constData(), 16 * sizeof(float));
        }
        for (size_t v = 0; v < vertices.size(); ++v) {
            QMatrix4x4 m;
            m.translate(vertices[v] * s);
            memcpy(&instances[(edges.size() + v) * 16], m.constData(), 16 * sizeof(float));
        }
        if (!instances.empty())
            updates->updateDynamicBuffer(m_latticeInstances, 0, quint32(instances.size() * sizeof(float)), instances.data());
        m_latticeDrawn = int(edges.size());
        m_latticeVerticesDrawn = int(vertices.size());
        m_latticeVertexInstance = m_latticeDrawn;
        std::copy(key, key + 9, m_flatOrthoKey);
        m_flatOrthoKeyValid = true;
    }
    for (int &end : m_latticeTierEnd) end = m_latticeDrawn;
    m_latticeVerticesFine = m_latticeDrawn > kFlatOrthoDenseEdges ? 0 : m_latticeVerticesDrawn;

    LatticeUbo u{};
    const QMatrix4x4 proj = rhi()->clipSpaceCorrMatrix() * m_projection;
    memcpy(u.proj, proj.constData(), sizeof(u.proj));
    memcpy(u.view, toCamera.constData(), sizeof(u.view));
    u.color[0] = float(m_sceneLatticeColor.redF());
    u.color[1] = float(m_sceneLatticeColor.greenF());
    u.color[2] = float(m_sceneLatticeColor.blueF());
    u.color[3] = 1.0f;
    u.params[0] = float(m_sceneLatticeThickness);
    u.params[1] = float(side);
    u.params[2] = m_objects.front()->lightIntensity;
    u.params[3] = 1.0f;
    u.screen[0] = 0.5f * float(outputSize.width());
    u.screen[1] = 0.5f * float(outputSize.height());
    u.screen[2] = kLatticeMinPixelRadius;
    u.screen[3] = m_sceneLatticeUniform ? float(uniformLatticePixelRadius(outputSize)) : 0.0f;
    u.euclid[0] = 1.0f;   // euclid.y = euclid.z: niente dissolvenza dalla camera
    u.slab[0] = float(-camDist);
    u.slab[1] = float(std::max(depth - 1.0, 0.5 * depth) * side);
    u.slab[2] = float((depth + 0.5) * side);
    u.slab[3] = float(alpha);
    updates->updateDynamicBuffer(m_latticeUbo, 0, sizeof(LatticeUbo), &u);
}

// --- IL RETICOLO DI S3 (i quattro regolari, S3::regularLattice) ---
// Oltre questi spigoli il reticolo e' fitto: tubi corti e sfere semplici.
static constexpr int kS3DenseLatticeEdges = 2000;

void GLWidget::setSphericalLatticeTiling(S3::Tiling tiling)
{
    if (tiling == m_s3Tiling) return;
    m_s3Tiling = tiling;
    update();
}

int GLWidget::sphericalLatticeMaxSubdivisions(S3::Tiling tiling)
{
#if defined(Q_OS_IOS) || defined(Q_OS_ANDROID)
    switch (tiling) {
    case S3::Tiling::Cubes8: return 5;
    case S3::Tiling::Octahedra24: return 4;
    case S3::Tiling::Tetrahedra600: return 2;
    case S3::Tiling::Dodecahedra120: return 1;
    }
#else
    switch (tiling) {
    case S3::Tiling::Cubes8: return 7;
    case S3::Tiling::Octahedra24: return 5;
    case S3::Tiling::Tetrahedra600: return 3;
    case S3::Tiling::Dodecahedra120: return 1;
    }
#endif
    return 1;
}

void GLWidget::setSphericalLatticeSubdivisions(int subdivisions)
{
    // La richiesta, entro il massimo di tutti i reticoli (i cubi).
    subdivisions = std::clamp(subdivisions, 1, sphericalLatticeMaxSubdivisions(S3::Tiling::Cubes8));
    if (subdivisions == m_s3Subdivisions) return;
    m_s3Subdivisions = subdivisions;
    update();
}

int GLWidget::sphericalLatticeSubdivisionsFor(S3::Tiling tiling, int subdivisions)
{
    // Entro il massimo del reticolo; i cubi in parti dispari, per difetto.
    const int n = std::clamp(subdivisions, 1, sphericalLatticeMaxSubdivisions(tiling));
    return (tiling == S3::Tiling::Cubes8 && n % 2 == 0) ? n - 1 : n;
}

int GLWidget::sphericalLatticeLevels(S3::Tiling tiling)
{
    return sphericalLatticeLevelOf(tiling, sphericalLatticeMaxSubdivisions(tiling)) + 1;
}

int GLWidget::sphericalLatticeSubdivisionsAtLevel(S3::Tiling tiling, int level)
{
    const int k = std::clamp(level, 0, sphericalLatticeLevels(tiling) - 1);
    return tiling == S3::Tiling::Cubes8 ? 2 * k + 1 : k + 1;
}

int GLWidget::sphericalLatticeLevelOf(S3::Tiling tiling, int subdivisions)
{
    const int n = sphericalLatticeSubdivisionsFor(tiling, subdivisions);
    return tiling == S3::Tiling::Cubes8 ? (n - 1) / 2 : n - 1;
}

const GLWidget::SphericalLatticePiece &GLWidget::sphericalLatticePiece()
{
    SphericalLatticePiece &piece = m_s3LatticePiece;
    const int n = sphericalLatticeSubdivisions();
    if (piece.subdivisions == n && piece.tiling == m_s3Tiling) return piece;
    piece = SphericalLatticePiece();
    piece.tiling = m_s3Tiling;
    piece.subdivisions = n;
    const S3::Lattice l = S3::regularLattice(m_s3Tiling, n);
    piece.shortest = 10.0;
    for (const auto &[a, b] : l.edges) {
        const S3::Vec4 &pa = l.vertices[size_t(a)], &pb = l.vertices[size_t(b)];
        piece.edges.push_back(S3::frameTowards(pa, pb));
        piece.lengths.push_back(S3::distance(pa, pb));
        piece.shortest = std::min(piece.shortest, piece.lengths.back());
    }
    for (const S3::Vec4 &v : l.vertices) piece.vertices.push_back(S3::translationTo(v));
    m_s3LatticeInstanceImages = 0;   // le istanze nella GPU vanno rifatte
    return piece;
}

int GLWidget::sphericalLatticeEdgeCount()
{
    return int(sphericalLatticePiece().edges.size());
}

double GLWidget::sphericalLatticeTubeRadius()
{
    const double cap = std::min(kH3LatticeMaxTubeRadius, 0.2 * sphericalLatticePiece().shortest);
    return std::min(m_sceneLatticeThickness * m_s3RadiiPerSceneUnit, cap);
}

void GLWidget::prepareSphericalLattice(QRhiResourceUpdateBatch *updates, const QSize &outputSize)
{
    if (!m_spherical || !m_sceneLattice || m_isFlatView) return;
    const SphericalLatticePiece &piece = sphericalLatticePiece();
    if (!m_latticePipeline && !createLatticePipeline()) {
        releaseSceneLattice();
        m_sceneLattice = false;   // niente istanze su questo dispositivo: il reticolo resta spento
        return;
    }
    if (!m_latticeVboUploaded) {
        updates->uploadStaticBuffer(m_latticeVbo, m_latticeVertices.data());
        m_latticeVboUploaded = true;
    }
    // LE ISTANZE, nel mondo: gli spigoli, poi i vertici, ognuno due volte in
    // prospettiva (la dispari e' l'altra immagine: il vertex shader la cambia
    // di segno e la mette oltre pi) e nella carta ortogonale (le due palle),
    // una nella stereografica. Per gli spigoli la prima colonna del
    // riferimento e' moltiplicata per la loro lunghezza (lo shader la rilegge).
    // Si caricano solo quando cambiano reticolo, suddivisione o immagini.
    const bool outside = curvedOutsideView();
    const bool chart = sphericalChartView();
    const int images = outside && !chart ? 1 : 2;
    const int edges = int(piece.edges.size()) * images;
    const int vertices = int(piece.vertices.size()) * images;
    if (m_s3LatticeInstanceImages != images || !m_s3LatticeInstances) {
        std::vector<float> instances(size_t(edges + vertices) * 16);
        size_t at = 0;
        for (size_t e = 0; e < piece.edges.size(); ++e)
            for (int k = 0; k < images; ++k) {
                float *f = &instances[16 * at++];
                latticeMatrixToFloats(piece.edges[e], f);
                for (int i = 0; i < 4; ++i) f[i] *= float(piece.lengths[e]);
            }
        for (const S3::Matrix &v : piece.vertices)
            for (int k = 0; k < images; ++k) latticeMatrixToFloats(v, &instances[16 * at++]);
        delete m_s3LatticeInstances;
        m_s3LatticeInstances = rhi()->newBuffer(QRhiBuffer::Immutable, QRhiBuffer::VertexBuffer,
                                                quint32(std::max<size_t>(1, instances.size()) * sizeof(float)));
        if (!m_s3LatticeInstances->create()) {
            releaseSceneLattice();
            m_sceneLattice = false;
            return;
        }
        if (!instances.empty()) updates->uploadStaticBuffer(m_s3LatticeInstances, instances.data());
        m_s3LatticeInstanceImages = images;
    }
    m_latticeDrawn = edges;
    for (int &end : m_latticeTierEnd) end = edges;
    m_latticeVertexInstance = edges;
    m_latticeVerticesDrawn = vertices;
    m_latticeVerticesFine = vertices;
    m_latticeWholeDraw = outside;
    m_s3LatticeDense = int(piece.edges.size()) > kS3DenseLatticeEdges;

    LatticeUbo u{};
    const QMatrix4x4 proj = rhi()->clipSpaceCorrMatrix() * m_projection;
    memcpy(u.proj, proj.constData(), sizeof(u.proj));
    // LA VISTA, a ogni fotogramma: verso chi guarda (curvedViewer: la
    // camera, o nella vista da fuori il centro della scena), nel mondo girato
    // dalle rotazioni dell'ambiente (curvedWorldCamera), come gli oggetti. In
    // S3 le coordinate non superano 1: il prodotto in float basta.
    latticeMatrixToFloats(S3::inverse(curvedViewer(curvedWorldCamera())), u.view);
    u.color[0] = float(m_sceneLatticeColor.redF());
    u.color[1] = float(m_sceneLatticeColor.greenF());
    u.color[2] = float(m_sceneLatticeColor.blueF());
    u.color[3] = 1.0f;
    u.params[0] = float(sphericalLatticeTubeRadius());   // in raggi, dallo spessore in unita' della scena
    // In S3 la lunghezza e' dell'istanza; qui lo spigolo piu' corto, la
    // grandezza delle celle per la gabbia uniforme.
    u.params[1] = float(piece.shortest);
    u.params[2] = m_objects.front()->lightIntensity;   // la luce dell'ambiente
    u.params[3] = outside ? 1.0f : 0.0f;
    u.screen[0] = 0.5f * float(outputSize.width());
    u.screen[1] = 0.5f * float(outputSize.height());
    u.screen[2] = kLatticeMinPixelRadius;
    u.screen[3] = m_sceneLatticeUniform ? float(uniformLatticePixelRadius(outputSize)) : 0.0f;
    u.sphere[0] = 1.0f;
    u.sphere[1] = float(images);
    u.sphere[2] = chart ? 1.0f : 0.0f;
    u.fog[0] = m_bgColor.x();
    u.fog[1] = m_bgColor.y();
    u.fog[2] = m_bgColor.z();
    u.fog[3] = float(m_s3FogDensity);
    updates->updateDynamicBuffer(m_latticeUbo, 0, sizeof(LatticeUbo), &u);
}

// --- IL RETICOLO DELLE SCENE 4D (un ipercubo diviso in celle) ---
// Dove la proiezione 4D ingrandisce troppo le linee vanno all'infinito: in
// prospettiva vicino all'osservatore (e oltre, dove le mesh si vedono
// rovesciate), in stereografica vicino al polo. Gli spigoli si tagliano dove
// l'ingrandimento e' il secondo numero, e sfumano dal primo. In stereografica
// e' la calotta delle mesh (stereoBeyondCap: rapporto 144, cioe' 72.5 volte).
static constexpr double kHyperLatticeFade[2] = { 8.0, 12.0 };
static constexpr double kHyperLatticeStereoFade[2] = { 30.0, 72.5 };

void GLWidget::setHyperLatticeParts(int parts)
{
    parts = std::clamp(parts, 1, kHyperLatticeMaxParts);
    if (parts == m_hyperLatticeParts) return;
    m_hyperLatticeParts = parts;
    update();
}

void GLWidget::setHyperLatticeSide(double sceneUnits)
{
    sceneUnits = std::clamp(sceneUnits, kFlatLatticeMinSide, kFlatLatticeMaxSide);
    if (sceneUnits == m_hyperLatticeSide) return;
    m_hyperLatticeSide = sceneUnits;
    update();
}

void GLWidget::prepareHyperLattice(QRhiResourceUpdateBatch *updates, const QSize &outputSize)
{
    if (curvedSpace() || !m_scene4D || !sceneLatticeShown() || m_isFlatView) return;
    if (!m_latticePipeline && !createLatticePipeline()) {
        releaseSceneLattice();
        m_sceneLattice = false;   // niente istanze su questo dispositivo: il reticolo resta spento
        return;
    }
    if (!m_latticeVboUploaded) {
        updates->uploadStaticBuffer(m_latticeVbo, m_latticeVertices.data());
        m_latticeVboUploaded = true;
    }
    m_flatOrthoKeyValid = false;
    m_latticeWholeDraw = false;

    struct Point { double c[4]; };
    // LE ROTAZIONI 4D, nell'ordine delle mesh (rotate4D di surface.vert): quella
    // della scena data dall'ambiente e quella del path, come per gli oggetti.
    const QVector3D angles = m_sceneRotation.angles4D + viewRotation4D();
    const double cs[3] = { std::cos(double(angles.x())), std::cos(double(angles.y())), std::cos(double(angles.z())) };
    const double sn[3] = { std::sin(double(angles.x())), std::sin(double(angles.y())), std::sin(double(angles.z())) };
    const int n = m_hyperLatticeParts;
    const double side = m_hyperLatticeSide / n;
    const auto corner = [&](const int at[4]) {
        Point p;
        for (int k = 0; k < 4; ++k) p.c[k] = at[k] * side - 0.5 * m_hyperLatticeSide;
        for (int k = 0; k < 3; ++k) {
            const double x = p.c[k], w = p.c[3];
            p.c[k] = x * cs[k] + w * sn[k];
            p.c[3] = -x * sn[k] + w * cs[k];
        }
        return p;
    };
    const bool stereo = projectionMode == PerspectiveWide4D;
    const bool central = projectionMode == Perspective4D;
    const double observer = m_observerPos.w();
    if (central && std::abs(observer) < 1.0e-6) {   // la prospettiva schiaccia tutto in un punto
        m_latticeDrawn = 0;
        m_latticeVerticesDrawn = 0;
        return;
    }
    // Un punto si disegna: in prospettiva (obs - w) / obs sopra 1 / limite; in
    // stereografica w sotto r (1 - 1 / limite), fuori da un cono attorno al polo.
    const double cone = 1.0 - 1.0 / kHyperLatticeStereoFade[1];
    const auto shown = [&](const Point &p) {
        if (central) return (observer - p.c[3]) / observer > 1.0 / kHyperLatticeFade[1];
        if (!stereo) return true;
        return p.c[3] < cone * std::sqrt(p.c[0] * p.c[0] + p.c[1] * p.c[1] + p.c[2] * p.c[2] + p.c[3] * p.c[3]) + 1.0e-9;
    };
    const auto between = [](const Point &a, const Point &b, double s) {
        Point p;
        for (int k = 0; k < 4; ++k) p.c[k] = a.c[k] + s * (b.c[k] - a.c[k]);
        return p;
    };
    // Dopo la proiezione la rotazione 3D della scena, come gli oggetti (placementPrefix).
    QMatrix4x4 toCamera = m_view;
    toCamera.rotate(m_sceneRotation.rotation);
    // DAL PIU' LONTANO AL PIU' VICINO: attorno alla camera le linee sfumano, e
    // una sfumata disegnata prima nasconderebbe quelle che ha dietro. La
    // distanza di uno spigolo e' la minore di cinque suoi punti proiettati
    // (hyperPoint del vertex shader).
    const auto cameraDistance = [&](const Point &p) {
        const double r = std::sqrt(p.c[0] * p.c[0] + p.c[1] * p.c[1] + p.c[2] * p.c[2] + p.c[3] * p.c[3]);
        const double k = central ? observer / (observer - p.c[3])
                       : stereo && r > 1.0e-6 ? r / std::max(r - p.c[3], 1.0e-6 * r) : 1.0;
        const QVector3D o = central ? m_observerPos.toVector3D() : QVector3D();
        const QVector3D x(float(p.c[0]), float(p.c[1]), float(p.c[2]));
        return toCamera.map(o + (x - o) * float(k)).length();
    };
    struct Edge { float distance; Point a, b; };
    std::vector<Edge> edges;
    const auto putEdge = [&](const Point &a, const Point &b) {
        // I tagli: dove lo spigolo attraversa il limite. Fra un taglio e
        // l'altro sta tutto da una parte, e lo dice il punto di mezzo.
        std::vector<double> cuts = { 0.0, 1.0 };
        const auto cut = [&cuts](double s) { if (s > 0.0 && s < 1.0) cuts.push_back(s); };
        if (central) {
            const double limit = observer * (1.0 - 1.0 / kHyperLatticeFade[1]);
            const double dw = b.c[3] - a.c[3];
            if (std::abs(dw) > 1.0e-12) cut((limit - a.c[3]) / dw);
        } else if (stereo) {
            double dd = 0.0, ad = 0.0, aa = 0.0;
            for (int k = 0; k < 4; ++k) {
                const double d = b.c[k] - a.c[k];
                dd += d * d;
                ad += a.c[k] * d;
                aa += a.c[k] * a.c[k];
            }
            const double dw = b.c[3] - a.c[3], c2 = cone * cone;
            const double qa = dw * dw - c2 * dd, qb = a.c[3] * dw - c2 * ad, qc = a.c[3] * a.c[3] - c2 * aa;
            const double disc = qb * qb - qa * qc;
            // Solo le radici dalla parte del polo: l'equazione vale anche per il cono opposto.
            if (std::abs(qa) > 1.0e-12 && disc >= 0.0)
                for (const double sign : { -1.0, 1.0 }) {
                    const double s = (-qb + sign * std::sqrt(disc)) / qa;
                    if (a.c[3] + s * dw > 0.0) cut(s);
                }
        }
        std::sort(cuts.begin(), cuts.end());
        for (size_t i = 0; i + 1 < cuts.size(); ++i)
            if (cuts[i + 1] - cuts[i] > 1.0e-6 && shown(between(a, b, 0.5 * (cuts[i] + cuts[i + 1])))) {
                Edge e{ 0.0f, between(a, b, cuts[i]), between(a, b, cuts[i + 1]) };
                e.distance = cameraDistance(e.a);
                for (int k = 1; k <= 4; ++k) e.distance = std::min(e.distance, cameraDistance(between(e.a, e.b, 0.25 * k)));
                edges.push_back(e);
            }
    };
    // Gli spigoli, da ogni vertice lungo i quattro assi, poi i vertici.
    std::vector<Point> vertices;
    int at[4];
    for (at[0] = 0; at[0] <= n; ++at[0])
        for (at[1] = 0; at[1] <= n; ++at[1])
            for (at[2] = 0; at[2] <= n; ++at[2])
                for (at[3] = 0; at[3] <= n; ++at[3]) {
                    const Point v = corner(at);
                    if (shown(v)) vertices.push_back(v);
                    for (int k = 0; k < 4; ++k) {
                        if (at[k] == n) continue;
                        int next[4] = { at[0], at[1], at[2], at[3] };
                        ++next[k];
                        putEdge(v, corner(next));
                    }
                }
    std::stable_sort(edges.begin(), edges.end(), [](const Edge &a, const Edge &b) { return a.distance > b.distance; });
    std::vector<float> instances;
    instances.reserve((edges.size() + vertices.size()) * 16);
    const auto put = [&instances](const Point &a, const Point &b) {
        for (const Point *p : { &a, &b })
            for (double v : p->c) instances.push_back(float(v));
        instances.insert(instances.end(), 8, 0.0f);
    };
    for (const Edge &e : edges) put(e.a, e.b);
    m_latticeDrawn = int(edges.size());
    for (int &end : m_latticeTierEnd) end = m_latticeDrawn;
    m_latticeVertexInstance = m_latticeDrawn;
    for (const Point &v : vertices) put(v, v);
    m_latticeVerticesDrawn = int(vertices.size());
    m_latticeVerticesFine = m_latticeVerticesDrawn;
    const quint32 bytes = quint32(std::max<size_t>(16, instances.size()) * sizeof(float));
    if (!m_latticeInstances || m_latticeInstances->size() < bytes) {
        delete m_latticeInstances;
        m_latticeInstances = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, bytes);
        if (!m_latticeInstances->create()) {
            releaseSceneLattice();
            m_sceneLattice = false;
            return;
        }
    }
    if (!instances.empty())
        updates->updateDynamicBuffer(m_latticeInstances, 0, quint32(instances.size() * sizeof(float)), instances.data());

    LatticeUbo u{};
    const QMatrix4x4 proj = rhi()->clipSpaceCorrMatrix() * m_projection;
    memcpy(u.proj, proj.constData(), sizeof(u.proj));
    memcpy(u.view, toCamera.constData(), sizeof(u.view));
    u.color[0] = float(m_sceneLatticeColor.redF());
    u.color[1] = float(m_sceneLatticeColor.greenF());
    u.color[2] = float(m_sceneLatticeColor.blueF());
    u.color[3] = 1.0f;
    u.params[0] = float(hyperLatticeTubeRadius());
    u.params[1] = float(side);
    u.params[2] = m_objects.front()->lightIntensity;
    u.params[3] = (projectionMode == Ortho4D) ? 1.0f : 0.0f;
    u.screen[0] = 0.5f * float(outputSize.width());
    u.screen[1] = 0.5f * float(outputSize.height());
    u.screen[2] = kLatticeMinPixelRadius;
    u.screen[3] = m_sceneLatticeUniform ? float(uniformLatticePixelRadius(outputSize)) : 0.0f;
    u.euclid[0] = 1.0f;   // dopo la proiezione e' R3: tubi euclidei, nessuna dissolvenza dalla camera
    const double *fade = stereo ? kHyperLatticeStereoFade : kHyperLatticeFade;
    u.hyper[0] = stereo ? 3.0f : central ? 2.0f : 1.0f;
    u.hyper[1] = float(fade[0]);
    u.hyper[2] = float(fade[1]);
    u.hyper[3] = 0.08f * std::clamp(m_cameraPos.length(), 0.1f, 4.0f);
    for (int k = 0; k < 4; ++k) u.observer[k] = m_observerPos[k];
    updates->updateDynamicBuffer(m_latticeUbo, 0, sizeof(LatticeUbo), &u);
}

void GLWidget::drawSceneLattice(QRhiCommandBuffer *cb, const QSize &outputSize)
{
    if (!sceneLatticeShown() || m_isFlatView || !m_latticePipeline || m_latticeDrawn <= 0) return;
    // Nella vista da fuori di H3 le istanze caricate una volta; in S3 le sue,
    // caricate quando cambiano.
    QRhiBuffer *instances = m_spherical        ? m_s3LatticeInstances
                          : m_latticeWholeDraw ? m_latticeWholeInstances
                                               : m_latticeInstances;
    if (!instances) return;
    cb->setGraphicsPipeline(m_latticePipeline);
    cb->setViewport(QRhiViewport(0, 0, outputSize.width(), outputSize.height()));
    cb->setShaderResources(m_latticeSrb);
    // In prospettiva un tubo solo; nella vista da fuori una maglia per fascia,
    // con meno anelli verso il bordo. Ogni maglia comincia al suo posto nel
    // VBO, le sue istanze al loro nel buffer delle istanze (in ordine di
    // distanza). Prima i tubi, poi le sfere dei vertici.
    // La gabbia uniforme: al posto di ogni tubo un nastro con gli stessi
    // tratti, al posto delle sfere un disco; sotto il pixel di raggio il disco
    // non serve (e dove le linee sfumano farebbe un puntino).
    const auto flatMesh = [](LatticeMeshKind kind) {
        switch (kind) {
        case LatticeTubeArc0: return LatticeRibbon32;
        case LatticeTubeArc1: return LatticeRibbon16;
        case LatticeTubeArc2:
        case LatticeTubeArc3: return LatticeRibbon8Thin;
        case LatticeTubeShort: return LatticeRibbon4;
        case LatticeSphereFine:
        case LatticeSphereCoarse: return LatticeDisc;
        default: return LatticeRibbon8;
        }
    };
    const bool discs = uniformLatticePixelRadius(outputSize) > 1.0;
    const auto drawMesh = [&](LatticeMeshKind kind, int firstInstance, int count) {
        if (count <= 0) return;
        if (m_sceneLatticeUniform) {
            kind = flatMesh(kind);
            if (kind == LatticeDisc && !discs) return;
        }
        const QRhiCommandBuffer::VertexInput inputs[] = {
            { m_latticeVbo, quint32(m_latticeMesh[kind].first * 3 * sizeof(float)) },
            { instances, quint32(firstInstance * 16 * sizeof(float)) } };
        cb->setVertexInput(0, 2, inputs);
        cb->draw(quint32(m_latticeMesh[kind].count), quint32(count));
    };
    if (m_spherical) {
        // S3: tutti gli spigoli con una maglia sola. Fitti, il tubo corto e le
        // sfere semplici; altrimenti in prospettiva il tubo di sempre (le
        // geodetiche sono rette sullo schermo) e da fuori quello ad arco piu'
        // fitto.
        drawMesh(m_s3LatticeDense ? LatticeTubeShort : m_latticeWholeDraw ? LatticeTubeArc0 : LatticeTubePerspective,
                 0, m_latticeDrawn);
        drawMesh(m_s3LatticeDense ? LatticeSphereCoarse : LatticeSphereFine, m_latticeVertexInstance,
                 m_latticeVerticesDrawn);
        return;
    }
    if (m_scene4D) {
        // L'ipercubo: in stereografica gli spigoli sono curvi, e in prospettiva
        // vicino all'osservatore si allungano: servono piu' anelli (meno dove le
        // parti sono gia' corte). In ortogonale sono dritti e corti.
        drawMesh(projectionMode == Ortho4D ? LatticeTubePerspective
                 : m_hyperLatticeParts <= 2 ? LatticeTubeArc0 : LatticeTubeArc1, 0, m_latticeDrawn);
        drawMesh(LatticeSphereFine, m_latticeVertexInstance, m_latticeVerticesDrawn);
        return;
    }
    if (m_latticeWholeDraw) {
        int begin = 0;
        for (int tier = 0; tier < 4; ++tier) {
            drawMesh(LatticeMeshKind(LatticeTubeArc0 + tier), begin, m_latticeTierEnd[tier] - begin);
            begin = m_latticeTierEnd[tier];
        }
    } else if (const int copies = flatLatticeCopies(); copies > 1) {
        // IL PANORAMA (prepareFlatLattice): le istanze in tre copie; i vicini
        // col tubo di 32 anelli, che si curva, gli altri con quello di 8.
        drawMesh(LatticeTubeArc0, 0, m_flatPanoramaNear * copies);
        drawMesh(LatticeTubePerspective, m_flatPanoramaNear * copies, (m_latticeDrawn - m_flatPanoramaNear) * copies);
        drawMesh(LatticeSphereFine, m_latticeVertexInstance, m_latticeVerticesFine * copies);
        return;
    } else {
        // Il {4,3,4} in ortogonale con molti spigoli: il tubo corto (le sfere
        // semplici le sceglie m_latticeVerticesFine).
        const bool dense = !curvedSpace() && projectionMode == Ortho4D && m_latticeDrawn > kFlatOrthoDenseEdges;
        drawMesh(dense ? LatticeTubeShort : LatticeTubePerspective, 0, m_latticeDrawn);
    }
    drawMesh(LatticeSphereFine, m_latticeVertexInstance, m_latticeVerticesFine);
    drawMesh(LatticeSphereCoarse, m_latticeVertexInstance + m_latticeVerticesFine,
             m_latticeVerticesDrawn - m_latticeVerticesFine);
}

void GLWidget::releaseSceneLattice()
{
    delete m_latticePipeline;
    m_latticePipeline = nullptr;
    delete m_latticeSrb;
    m_latticeSrb = nullptr;
    delete m_latticeUbo;
    m_latticeUbo = nullptr;
    delete m_latticeVbo;
    m_latticeVbo = nullptr;
    delete m_latticeInstances;
    m_latticeInstances = nullptr;
    m_flatOrthoKeyValid = false;
    delete m_latticeWholeInstances;
    m_latticeWholeInstances = nullptr;
    delete m_s3LatticeInstances;
    m_s3LatticeInstances = nullptr;
    m_s3LatticeInstanceImages = 0;
    m_latticeVboUploaded = false;
}


void GLWidget::zoomCamera(float delta, std::optional<QPointF> anchor) {
    // Con un oggetto della scena selezionato lo zoom e' il SUO: la scala, in
    // proporzione (avvicinare di 1 = +10%), cosi' rotella e pinch hanno lo
    // stesso passo a ogni grandezza.
    if (objectZoomActive()) {
        setObjectScale(m_obj->scale * std::exp(delta * 0.1f));
        emit objectScaleChangedByUser();
        return;
    }
    // Nella carta ortogonale di S3 lo zoom e' della carta, attorno al
    // puntatore: uno scatto di rotella (1.2) la ingrandisce del 15%, come la
    // vista 2D della texture. La camera non si muove.
    if (sphericalChartView()) {
        zoomSphericalChart(std::pow(1.15, double(delta) / 1.2), anchor);
        return;
    }
    // In H3 e in S3: avanti lungo la geodetica di vista (virtualMove, MoveForward).
    if (curvedSpace()) {
        moveCurvedCamera(curvedGeometry().translation({0.0, 0.0, -double(delta) * curvedK()}));
        return;
    }
    // Calcoliamo il vettore "Avanti" completo
    float radYaw = m_cameraYaw * M_PI / 180.0f;
    float radPitch = m_cameraPitch * M_PI / 180.0f;

    // Vettore direzione sguardo
    QVector3D front;
    front.setX(std::sin(radYaw) * std::cos(radPitch));
    front.setY(std::sin(radPitch));
    front.setZ(-std::cos(radYaw) * std::cos(radPitch));

    // Spostiamo la camera lungo questo vettore
    m_cameraPos += front * delta;

    update();
}

// YAW/PITCH EFFETTIVI: vedi il commento esteso in glwidget.h.
//
// Fuori dalla modalita' path i campi grezzi sono gia' la verita'. Dentro, la
// direzione di vista e' (m_pathTarget - m_cameraPos) e va convertita INVERTENDO
// esattamente la formula con cui paintGL costruisce "front":
//     front = ( sin(yaw)cos(pitch), sin(pitch), -cos(yaw)cos(pitch) )
// da cui  pitch = asin(front.y)  e  yaw = atan2(front.x, -front.z).
// Le due formule vanno tenute allineate: se cambia "front" in paintGL, cambia
// anche qui.
static void effectiveYawPitch(bool pathMode, const QVector3D &camPos,
                              const QVector3D &pathTarget,
                              float rawYaw, float rawPitch,
                              float *outYaw, float *outPitch)
{
    if (!pathMode) { *outYaw = rawYaw; *outPitch = rawPitch; return; }

    const QVector3D d = pathTarget - camPos;
    // Target coincidente con la camera: direzione indefinita, si tengono i
    // valori grezzi invece di produrre NaN.
    if (d.lengthSquared() < 1e-12f) { *outYaw = rawYaw; *outPitch = rawPitch; return; }

    const QVector3D f = d.normalized();
    *outPitch = qRadiansToDegrees(std::asin(qBound(-1.0f, f.y(), 1.0f)));
    *outYaw   = qRadiansToDegrees(std::atan2(f.x(), -f.z()));
}

float GLWidget::getEffectiveCameraYaw() const
{
    float y, p;
    effectiveYawPitch(m_isPathFollowing, m_cameraPos, m_pathTarget,
                      m_cameraYaw, m_cameraPitch, &y, &p);
    return y;
}

float GLWidget::getEffectiveCameraPitch() const
{
    float y, p;
    effectiveYawPitch(m_isPathFollowing, m_cameraPos, m_pathTarget,
                      m_cameraYaw, m_cameraPitch, &y, &p);
    return p;
}

void GLWidget::addCameraRotation(float dYaw, float dPitch) {
    m_cameraYaw += dYaw;
    m_cameraPitch += dPitch;

    if (m_cameraPitch > 89.0f) m_cameraPitch = 89.0f;
    if (m_cameraPitch < -89.0f) m_cameraPitch = -89.0f;

  //  update();
}

void GLWidget::resetTransformations()
{
    // =======================================================
    // FIX 1: SALVAVITA ZOOM 3D (Risolve l'effetto "Gigante")
    // =======================================================
    float current3DZoom = m_cameraPos.length();
    // Se la telecamera era dentro la figura (distanza < 2.5), la tiriamo indietro a 4.0
    if (std::isnan(current3DZoom) || std::isinf(current3DZoom) || current3DZoom < 2.5f) {
        current3DZoom = 4.0f;
    }

    // =======================================================
    // FIX 2: SALVAVITA PROIEZIONE 4D
    // =======================================================
    // Leggiamo la distanza dall'Osservatore fisso, NON dalla telecamera mobile!
    float current4DZoom = m_observerPos.w();
    if (std::isnan(current4DZoom) || std::isinf(current4DZoom) || std::abs(current4DZoom) < 1.5f) {
        current4DZoom = 4.0f;
    }

    Framing f;
    f.cameraPos = QVector3D(0.0f, 0.0f, current3DZoom);
    f.observerPos = QVector4D(0.0f, 0.0f, 0.0f, current4DZoom);
    // Quota del piano di sezione: azzerata davvero (a differenza di w, che e'
    // una DISTANZA e ha il salvavita zoom qui sopra). p=0 e' la sezione centrale,
    // quella da cui ogni superficie Cross Section deve ripartire.
    f.crossSectionP = 0.0f;
    resetFraming(f);

    // Orientamento neutro (angoli 4D al valore di Orientation, vedi glwidget.h).
    // Il marchio "ruotato a mano" non si tocca: qui non si rimette una posa
    // fotografata, si azzera.
    Orientation o;
    o.userRotated = m_obj->userRotatedManually;
    resetOrientation(o);

    // FOV al default: il reset della vista annulla anche lo "zoom" del FOV di
    // un path appena abbandonato (senza questo, dopo un path a FOV alto la
    // superficie resettata apparirebbe rimpicciolita). Se un path e' ANCORA in
    // corsa, il suo primo tick riapplica subito il proprio FOV (stesso schema
    // della posa): il default vale solo per la vista libera.
    m_cameraFov = 45.0f;
}

GLWidget::Framing GLWidget::framing() const
{
    Framing f;
    f.cameraPos = m_cameraPos;
    f.yaw = m_cameraYaw;
    f.pitch = m_cameraPitch;
    f.roll = m_cameraRoll;
    f.observerPos = m_observerPos;
    f.crossSectionP = m_crossSectionP;
    return f;
}

GLWidget::Orientation GLWidget::orientation() const
{
    Orientation o;
    o.rotation = m_obj->rotationQuat;
    const QVector3D angles = shownAngles4D(*m_obj);
    o.omega = angles.x();
    o.phi = angles.y();
    o.psi = angles.z();
    o.userRotated = m_obj->userRotatedManually;
    return o;
}

// La vista della camera libera: una sola formula per il render
// (euclideanView) e per il cambio di spazio (framingPlacement, e il suo
// inverso placementFraming).
static QMatrix4x4 freeCameraView(const QVector3D &pos, float yawDeg, float pitchDeg, float rollDeg)
{
    const float radYaw = yawDeg * M_PI / 180.0f;
    const float radPitch = pitchDeg * M_PI / 180.0f;
    const QVector3D front(std::sin(radYaw) * std::cos(radPitch), std::sin(radPitch),
                          -std::cos(radYaw) * std::cos(radPitch));
    QMatrix4x4 rollMat;
    rollMat.rotate(rollDeg, 0.0f, 0.0f, 1.0f);
    const QVector3D up = rollMat.map(QVector3D(0.0f, 1.0f, 0.0f));
    QMatrix4x4 view;
    view.lookAt(pos, pos + front, up);
    return view;
}

QMatrix4x4 GLWidget::euclideanView() const
{
    if (!m_isPathFollowing) return freeCameraView(m_cameraPos, m_cameraYaw, m_cameraPitch, m_cameraRoll);
    return pathLookAtView(m_cameraPos, m_pathTarget, m_pathUp, m_pathRoll);
}

QMatrix4x4 GLWidget::pathLookAtView(const QVector3D &pos, const QVector3D &target, const QVector3D &up,
                                    float rollDeg)
{
    QMatrix4x4 view;
    view.lookAt(pos, target, up);
    if (rollDeg != 0.0f) {
        QMatrix4x4 rollMat;
        rollMat.rotate(rollDeg, 0.0f, 0.0f, 1.0f);
        view = rollMat * view;
    }
    return view;
}

bool GLWidget::rawPathPlacement(QMatrix4x4 *placement) const
{
    if (!m_rawPathValid) return false;
    // L'alto grezzo e il rollio come li usa applyCameraPathPose.
    const QMatrix4x4 m = pathLookAtView(m_rawPathPos, m_rawPathTarget, kRawPathUp,
                                        qRadiansToDegrees(m_rawPathRoll)).inverted();
    // Bersaglio sulla camera o sguardo lungo l'alto: lookAt degenera.
    for (int c = 0; c < 3; ++c) {
        const QVector3D axis = m.column(c).toVector3D();
        if (!std::isfinite(axis.x()) || !std::isfinite(axis.y()) || !std::isfinite(axis.z())
            || std::abs(axis.lengthSquared() - 1.0f) > 1e-3f)
            return false;
    }
    *placement = m;
    return true;
}

void GLWidget::updateViewMatrix()
{
    m_view = euclideanView();
}

double GLWidget::curvedNearPlane() const
{
    // Come in euclideo, scalato con la distanza D della camera dal centro della
    // scena (in raggi), al piu' 0.01: vedi la prospettiva da dentro in render.
    double d = curvedGeometry().distance(Curved::Space::origin(), curvedCamera() * Curved::Space::origin());
    if (d < 0.1 * curvedK()) d = 4.0 * curvedK();   // come camDist in euclideo
    // LA GUIDA LIBERA, come in euclideo, al piu' 0.01 unita' della scena: un
    // terzo del raggio della camera negli urti (driveCurvedRadius), che cosi'
    // resta lo stesso dovunque voli.
    if (m_driveCamera) return std::min({ 0.0025 * d, 0.01, 0.01 * curvedK() });
    return std::min(0.0025 * d, 0.01);
}

QMatrix4x4 GLWidget::cameraPlacement() const
{
    return curvedSpace() ? curvedPlacement(curvedCamera()) : euclideanView().inverted();
}

QMatrix4x4 GLWidget::curvedPlacement(const Space4::Matrix &camera) const
{
    // La posizione: il vettore dal centro (logaritmo nell'origine), da raggi a
    // unita' della scena. L'orientamento: quello portato nel centro.
    const Curved::Space space = curvedGeometry();
    const Space4::Vec3 v = Curved::cameraPosition(space, curvedK(), camera);
    QMatrix4x4 placement = curvedRotationPart(space, camera);
    placement.setColumn(3, QVector4D(float(v.x), float(v.y), float(v.z), 1.0f));
    return placement;
}

Space4::Matrix GLWidget::curvedCameraFromPlacement(const QMatrix4x4 &placement) const
{
    const QVector3D pos = placement.column(3).toVector3D();
    double rotation[3][3];
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) rotation[i][j] = placement(i, j);
    // Il float del riferimento lo raddrizza Curved::cameraFromPlacement, come a ogni passo.
    return Curved::cameraFromPlacement(curvedGeometry(), curvedK(), rotation, {pos.x(), pos.y(), pos.z()});
}

QMatrix4x4 GLWidget::framingPlacement(const Framing &f)
{
    return freeCameraView(f.cameraPos, f.yaw, f.pitch, f.roll).inverted();
}

GLWidget::Framing GLWidget::placementFraming(const QMatrix4x4 &placement, const Framing &base)
{
    Framing f = base;
    f.cameraPos = placement.column(3).toVector3D();
    QVector3D front = -placement.column(2).toVector3D().normalized();
    QVector3D up = placement.column(1).toVector3D().normalized();
    // A PICCO la camera libera non guarda: il pitch si ferma a 89 gradi, e lo
    // yaw lo sceglie l'alto, cosi' la vista si inclina verso di lui e in alto
    // sullo schermo resta cio' che c'era (con roll 0: guardando in giu', alto
    // = verso dell'inclinazione; in su il contrario).
    constexpr float kMaxPitchDeg = 89.0f;
    const float maxSin = std::sin(qDegreesToRadians(kMaxPitchDeg));
    if (std::abs(front.y()) > maxSin) {
        const float s = front.y() < 0.0f ? 1.0f : -1.0f;
        f.yaw = (std::abs(up.x()) + std::abs(up.z()) > 1e-6f) ? qRadiansToDegrees(std::atan2(s * up.x(), -s * up.z()))
                                                             : 0.0f;
        f.pitch = front.y() < 0.0f ? -kMaxPitchDeg : kMaxPitchDeg;
    } else {
        // Le formule inverse di freeCameraView (come effectiveYawPitch).
        f.yaw = qRadiansToDegrees(std::atan2(front.x(), -front.z()));
        f.pitch = qRadiansToDegrees(std::asin(qBound(-1.0f, front.y(), 1.0f)));
    }
    // La direzione davvero disegnata, e l'alto perpendicolare a lei.
    const float radYaw = qDegreesToRadians(f.yaw), radPitch = qDegreesToRadians(f.pitch);
    front = QVector3D(std::sin(radYaw) * std::cos(radPitch), std::sin(radPitch), -std::cos(radYaw) * std::cos(radPitch));
    up -= QVector3D::dotProduct(up, front) * front;
    if (up.lengthSquared() < 1e-12f) { f.roll = 0.0f; return f; }
    up.normalize();
    // IL ROLL: l'alto della camera libera e' (-sin r, cos r, 0), che lookAt
    // raddrizza sulla vista. Da' l'alto voluto se sta nel piano di vista e
    // alto, cioe' e' perpendicolare al lato: -sin r * lato.x + cos r * lato.y = 0,
    // col verso dell'alto. Col lato lungo z ogni r va (vista e alto nel piano
    // xy): quello che e' l'alto stesso. Quasi lungo la vista (si guarda lungo x
    // con un rollio) lookAt non lo raddrizzerebbe: il piu' vicino all'alto.
    const QVector3D side = QVector3D::crossProduct(front, up);
    const auto upOf = [](float r) { return QVector3D(-std::sin(r), std::cos(r), 0.0f); };
    const auto closest = [&up]() {
        return (std::abs(up.x()) + std::abs(up.y()) > 1e-6f) ? std::atan2(-up.x(), up.y()) : 0.0f;
    };
    float r;
    if (std::hypot(side.x(), side.y()) < 1e-6f) {
        r = closest();
    } else {
        r = std::atan2(side.y(), side.x());
        if (QVector3D::dotProduct(upOf(r), up) < 0.0f) r += float(M_PI);
        if (QVector3D::dotProduct(upOf(r), up) < 1e-3f) r = closest();
    }
    f.roll = qRadiansToDegrees(std::remainder(r, 2.0f * float(M_PI)));
    return f;
}

bool GLWidget::freeCameraReaches(const QMatrix4x4 &placement)
{
    // Gli assi della camera libera piu' vicina contro quelli voluti.
    const QMatrix4x4 free = framingPlacement(placementFraming(placement, Framing()));
    for (int c = 0; c < 3; ++c)
        if ((free.column(c).toVector3D() - placement.column(c).toVector3D()).length() > 1e-4f) return false;
    return true;
}

void GLWidget::setEuclideanCameraPlacement(const QMatrix4x4 &placement)
{
    const Framing f = placementFraming(placement, framing());
    m_rawPathValid = false;
    m_cameraPos = f.cameraPos;
    m_cameraYaw = f.yaw;
    m_cameraPitch = f.pitch;
    m_cameraRoll = f.roll;
    if (freeCameraReaches(placement)) {
        // Libera: un path fermo lascia la sua modalita', come col RESET View,
        // e ripartendo scivola da qui (beginPathHandoff).
        m_isPathFollowing = false;
    } else {
        const QVector3D front = -placement.column(2).toVector3D().normalized();
        m_isPathFollowing = true;
        m_pathTarget = m_cameraPos + front * std::max(m_cameraPos.length(), 1.0f);
        m_pathUp = placement.column(1).toVector3D().normalized();
        m_pathRoll = 0.0f;
    }
    updateViewMatrix();
    update();
}

void GLWidget::carryCameraTo(const QMatrix4x4 &camera)
{
    // UN PATH DELLA CAMERA IN CORSA (non nella scivolata d'avvio, che il tick
    // riprende da se'): la camera e' la sua, la stessa posa nello spazio nuovo.
    if (m_isPathFollowing && m_rawPathValid && m_pathAnimating && !m_pathHandoffActive) {
        applyCameraPathPose(false);
    } else if (curvedSpace()) {
        curvedCameraRef() = curvedCameraFromPlacement(camera);
    } else {
        setEuclideanCameraPlacement(camera);
        return;
    }
    updateViewMatrix();
    update();
}

double GLWidget::distanceKeepingCentreSize(double d, SpaceKind from, double fromRadius, SpaceKind to,
                                           double toRadius)
{
    if (from == to && fromRadius == toRadius) return d;
    double spread = d;
    if (from == SpaceKind::Spherical && fromRadius > 0.0) spread = fromRadius * std::abs(std::sin(d / fromRadius));
    else if (from == SpaceKind::Hyperbolic && fromRadius > 0.0) spread = fromRadius * std::sinh(d / fromRadius);
    if (to == SpaceKind::Spherical && toRadius > 0.0) return toRadius * std::asin(std::min(spread / toRadius, 1.0));
    if (to == SpaceKind::Hyperbolic && toRadius > 0.0) return toRadius * std::asinh(spread / toRadius);
    return spread;
}

QMatrix4x4 GLWidget::placementKeepingCentreSize(const QMatrix4x4 &placement, SpaceKind from, double fromRadius,
                                                SpaceKind to, double toRadius)
{
    const QVector3D pos = placement.column(3).toVector3D();
    const double d = double(pos.length());
    if (d < 1e-9) return placement;
    const double scaled = distanceKeepingCentreSize(d, from, fromRadius, to, toRadius);
    QMatrix4x4 out = placement;
    out.setColumn(3, QVector4D(pos * float(scaled / d), 1.0f));
    return out;
}

void GLWidget::setCurvedStartPlacement(const QMatrix4x4 &start)
{
    if (!curvedSpace()) return;
    setCurvedStart(curvedCameraFromPlacement(start));
}

void GLWidget::resetFraming(const Framing &f)
{
    // Vista libera: la modalita' path si spegne (un path in corsa la riaccende
    // al suo prossimo tick, insieme alla propria camera).
    m_isPathFollowing = false;
    m_rawPathValid = false;

    m_cameraPos = f.cameraPos;
    m_cameraYaw = f.yaw;
    m_cameraPitch = f.pitch;
    m_cameraRoll = f.roll;

    // Osservatore 4D e camera 4D coincidono fuori dal path 4D.
    m_observerPos = f.observerPos;
    m_cameraPos4D = f.observerPos;
    m_crossSectionP = f.crossSectionP;

    // Reset dei vettori di mira
    m_pathTarget = QVector3D(0.0f, 0.0f, 0.0f);
    m_pathUp = QVector3D(0.0f, 1.0f, 0.0f);
    m_lastValidUp = QVector3D(0.0f, 1.0f, 0.0f);
    m_isFirstPathRun = true;

    m_flatPan = QVector2D(0.0f, 0.0f);
    m_bgPan = QVector2D(0.0f, 0.0f);

    // In H3 (sempre una scena) come nelle scene euclidee, MainWindow::resetView:
    // la camera d'apertura, zoom compreso (hyperbolicStartCamera: quella
    // d'avvio o del file, al raggio di adesso). Fino al 2026-11-11 la
    // direzione d'avvio alla distanza di adesso, come allora le scene
    // euclidee. La Framing e' della camera euclidea e qui non conta.
    if (curvedSpace())
        curvedCameraRef() = curvedStartCamera();
    // ...e la carta ortogonale di S3 torna alle due palle intere, col centro
    // della scena al centro della palla di sinistra.
    m_s3ChartZoom = 1.0;
    m_s3ChartCentre = QVector2D();
    m_s3ChartSlide = Space4::Matrix::identity();

    // Azzera le memorie di backup
    m_viewStates[0] = ViewState();
    m_viewStates[1] = ViewState();

    m_obj->meshNeedsUpdate = true;
    update();
}

void GLWidget::resetOrientation(const Orientation &o)
{
    setObjectOrientation(selectedObject(), o);
}

GLWidget::Orientation GLWidget::objectOrientation(int index) const
{
    Orientation o;
    if (index < 0 || index >= int(m_objects.size())) return o;
    const SurfaceObject &obj = *m_objects[index];
    o.rotation = obj.rotationQuat;
    const QVector3D angles = shownAngles4D(obj);
    o.omega = angles.x();
    o.phi = angles.y();
    o.psi = angles.z();
    o.userRotated = obj.userRotatedManually;
    return o;
}

void GLWidget::setObjectOrientation(int index, const Orientation &o)
{
    if (index < 0 || index >= int(m_objects.size())) return;
    SurfaceObject &obj = *m_objects[index];
    obj.precession = 0.0f;
    obj.nutation = 0.0f;
    obj.spin = 0.0f;

    obj.rotationQuat = o.rotation;
    setShownAngles4D(obj, o.omega, o.phi, o.psi);
    obj.userRotatedManually = o.userRotated;

    obj.meshNeedsUpdate = true;
    update();
}

bool GLWidget::anyClockAdvanced() const
{
    if (m_timeBg != 0.0f) return true;
    for (int k = 0; k < int(m_objects.size()); ++k)
        if (objectClocksAdvanced(k)) return true;
    return false;
}

bool GLWidget::objectClocksAdvanced(int index) const
{
    if (index < 0 || index >= int(m_objects.size())) return false;
    const SurfaceObject &o = *m_objects[index];
    if (o.timeGeom != 0.0f || o.timeTex != 0.0f || o.borderTimeTex != 0.0f
        || o.pathTime[0] != 0.0f || o.pathTime[1] != 0.0f)
        return true;
    if (o.engine)
        for (const MeshPart &mp : o.engine->getMeshParts())
            if (mp.timeTex != 0.0f) return true;
    return false;
}

void GLWidget::resetObjectClocks(int index)
{
    if (index < 0 || index >= int(m_objects.size())) return;
    SurfaceObject &o = *m_objects[index];
    o.timeGeom = 0.0f;
    o.timeTex = 0.0f;
    o.pathTime[0] = o.pathTime[1] = 0.0f;
    if (o.engine) {
        for (MeshPart &mp : o.engine->mutableMeshParts())
            mp.timeTex = 0.0f;
    }
    o.borderTimeTex = 0.0f;
    update();
}

void GLWidget::virtualMove(MoveDir dir, float speed3D, float speed4D)
{
    // speed3D e speed4D arrivano dagli slider e vanno da 0.001 a 0.1.
    // Li moltiplichiamo per dei "moltiplicatori base" per avere una buona sensibilità
    float speed     = speed3D * 5.0f;   // Spostamento 3D standard (Avanti, Indietro...)
    float rollSpeed = speed3D * 10.0f;  // Rollio della telecamera 3D
    float rotSpeed  = speed4D * 2.0f;   // Rotazioni 4D (Omega, Phi, Psi)
    float obsSpeed  = speed4D * 5.0f;   // Spostamento 4D lineare (X+, P-, ecc.)

    // QUOTA DEL PIANO DI SEZIONE (Cross Section): passo 10 volte piu' fine dello
    // spostamento 4D parametrico. Il moltiplicatore 5 di obsSpeed e' tarato sulla
    // scala della SCENA, dove si attraversano unita' intere; qui si muove la
    // quota di un taglio la cui estensione utile e' piccola -- sul T^3 di default
    // circa +-0.2 -- e con 5 anche il minimo dello slider (0.005/tick) copre il
    // 2.5% dell'intervallo a ogni scatto: si salta l'oggetto invece di esplorarlo.
    // Con 0.5: minimo 0.12% a scatto (controllo fine), default 1.25%, massimo
    // 12.5% (attraversa in 8 scatti, veloce ma senza saltare).
    const float kSectionPMul = 0.5f;
    float sectionSpeed = speed4D * kSectionPMul;

    bool updateNeeded = true;

    float radYaw = m_cameraYaw * M_PI / 180.0f;
    QVector3D front(sin(radYaw), 0, -cos(radYaw));
    QVector3D right(cos(radYaw), 0, sin(radYaw));

    // Tasti del dock 3D con un oggetto della scena selezionato: agiscono su di
    // lui e non sulla camera. Back/Forward la scala, come la rotella (zoomCamera);
    // gli altri negli assi dello schermo, letti dalla vista: valgono anche con la
    // camera girata e sul path. Il nome del tasto e' il verso dell'oggetto a
    // schermo, opposto a quello in cui la camera faceva scorrere la scena.
    if (objectZoomActive()) {
        // In H3 gli assi della camera trasportati nel centro della scena.
        const QVector3D screenRight = curvedSpace() ? curvedCameraRotation().column(0).toVector3D()
                                                   : m_view.row(0).toVector3D();
        const QVector3D screenUp = curvedSpace() ? curvedCameraRotation().column(1).toVector3D()
                                                : m_view.row(1).toVector3D();
        switch (dir) {
        case MoveForward: zoomCamera(speed); return;
        case MoveBack:    zoomCamera(-speed); return;
        case MoveLeft:    moveObjectOnScreen(-screenRight * speed); return;
        case MoveRight:   moveObjectOnScreen(screenRight * speed); return;
        case MoveUp:      moveObjectOnScreen(screenUp * speed); return;
        case MoveDown:    moveObjectOnScreen(-screenUp * speed); return;
        case RollLeft:    rollObjectOnScreen(rollSpeed); return;
        case RollRight:   rollObjectOnScreen(-rollSpeed); return;
        default: break;   // il dock 4D: sotto
        }
    }

    // In H3 e in S3 la camera si muove nel SUO riferimento: avanti e' -z, lungo
    // la geodetica di vista; il rollio gira attorno all'asse di vista.
    // Nella carta ortogonale di S3 avanti e indietro la ingrandiscono, gli
    // spostamenti la fanno scorrere (un passo = un quarto della finestra per
    // unita' di velocita'); il rollio gira ancora la camera, e con lei le palle.
    if (sphericalChartView()) {
        const double pan = 0.5 * double(speed);
        switch (dir) {
        case MoveForward: zoomCamera(speed); return;
        case MoveBack:    zoomCamera(-speed); return;
        case MoveLeft:    panSphericalChart(pan, 0.0); return;
        case MoveRight:   panSphericalChart(-pan, 0.0); return;
        case MoveUp:      panSphericalChart(0.0, -pan); return;
        case MoveDown:    panSphericalChart(0.0, pan); return;
        default: break;
        }
    }
    if (curvedSpace()) {
        const Curved::Space space = curvedGeometry();
        const double step = speed * curvedK();
        const double roll = qDegreesToRadians(double(rollSpeed));
        switch (dir) {
        case MoveForward: moveCurvedCamera(space.translation({0.0, 0.0, -step})); return;
        case MoveBack:    moveCurvedCamera(space.translation({0.0, 0.0, step})); return;
        case MoveLeft:    moveCurvedCamera(space.translation({-step, 0.0, 0.0})); return;
        case MoveRight:   moveCurvedCamera(space.translation({step, 0.0, 0.0})); return;
        case MoveUp:      moveCurvedCamera(space.translation({0.0, step, 0.0})); return;
        case MoveDown:    moveCurvedCamera(space.translation({0.0, -step, 0.0})); return;
        case RollLeft:    moveCurvedCamera(space.rotation({0.0, 0.0, 1.0}, roll)); return;
        case RollRight:   moveCurvedCamera(space.rotation({0.0, 0.0, 1.0}, -roll)); return;
        default: break;   // il dock 4D: sotto
        }
    }

    switch (dir) {
    case MoveForward: m_cameraPos += front * speed; break;
    case MoveBack:    m_cameraPos -= front * speed; break;
    case MoveLeft:    m_cameraPos -= right * speed; break;
    case MoveRight:   m_cameraPos += right * speed; break;
    case MoveUp:      m_cameraPos.setY(m_cameraPos.y() + speed); break;
    case MoveDown:    m_cameraPos.setY(m_cameraPos.y() - speed); break;
    case RollLeft:
    case RollRight: {
        // A PATH FERMO la camera resta in modalita' path (m_isPathFollowing: la
        // vista dal punto e nella direzione del path), e li' il rollio libero
        // m_cameraRoll non entra nella vista: sui record con un path, fermato
        // il moto, i due tasti non facevano nulla (segnalato dall'utente). Si
        // ruota allora il rollio del path, che il path riscrive al prossimo
        // tick quando riparte, scivolando da qui (beginPathHandoff).
        // Segno OPPOSTO: m_cameraRoll ruota il vettore "alto" della camera
        // (l'immagine gira nel verso contrario), m_pathRoll ruota direttamente
        // l'immagine. Cosi' Roll Left gira la vista nello stesso verso nei due
        // casi (verificato dal test degli scenari, sezione roll).
        const float d = (dir == RollLeft) ? rollSpeed : -rollSpeed;
        if (m_isPathFollowing) m_pathRoll -= d;
        else                   m_cameraRoll += d;
        break;
    }

    case ObsMoveXPos:
        m_cameraPos4D.setX(m_cameraPos4D.x() + obsSpeed);
        m_observerPos.setX(m_observerPos.x() + obsSpeed);
        break;
    case ObsMoveXNeg:
        m_cameraPos4D.setX(m_cameraPos4D.x() - obsSpeed);
        m_observerPos.setX(m_observerPos.x() - obsSpeed);
        break;

    case ObsMoveYPos:
        m_cameraPos4D.setY(m_cameraPos4D.y() + obsSpeed);
        m_observerPos.setY(m_observerPos.y() + obsSpeed);
        break;
    case ObsMoveYNeg:
        m_cameraPos4D.setY(m_cameraPos4D.y() - obsSpeed);
        m_observerPos.setY(m_observerPos.y() - obsSpeed);
        break;

    case ObsMoveZPos:
        m_cameraPos4D.setZ(m_cameraPos4D.z() + obsSpeed);
        m_observerPos.setZ(m_observerPos.z() + obsSpeed);
        break;
    case ObsMoveZNeg:
        m_cameraPos4D.setZ(m_cameraPos4D.z() - obsSpeed);
        m_observerPos.setZ(m_observerPos.z() - obsSpeed);
        break;

    case ObsMovePPos:
        // In RAY MARCHING i tasti P muovono la QUOTA DEL PIANO DI SEZIONE, non
        // l'osservatore 4D: li' u_observerPos non e' letta dal template, mentre
        // la quota decide quale fetta dell'ipersuperficie si vede. Anche
        // sull'ambiente di una scena 3D, che non ha superficie: la quota e'
        // quella delle sue Cross Section (cutsSection). In parametrico restano
        // quelli storici.
        if (cutsSection()) { m_crossSectionP += sectionSpeed; break; }
        m_cameraPos4D.setW(m_cameraPos4D.w() + obsSpeed);
        m_observerPos.setW(m_observerPos.w() + obsSpeed);
        break;
    case ObsMovePNeg:
        if (cutsSection()) { m_crossSectionP -= sectionSpeed; break; }
        m_cameraPos4D.setW(m_cameraPos4D.w() - obsSpeed);
        m_observerPos.setW(m_observerPos.w() - obsSpeed);
        break;

    case RotOmegaPos:
        rotateSelected4D(rotSpeed, 0.0f, 0.0f);
        break;
    case RotOmegaNeg:
        rotateSelected4D(-rotSpeed, 0.0f, 0.0f);
        break;

    case RotPhiPos:
        rotateSelected4D(0.0f, rotSpeed, 0.0f);
        break;
    case RotPhiNeg:
        rotateSelected4D(0.0f, -rotSpeed, 0.0f);
        break;

    case RotPsiPos:
        rotateSelected4D(0.0f, 0.0f, rotSpeed);
        break;
    case RotPsiNeg:
        rotateSelected4D(0.0f, 0.0f, -rotSpeed);
        break;

    default:
        updateNeeded = false;
        break;
    }

    update();
}

// La posizione dell'oggetto sta DENTRO la rotazione della scena
// (prepareObjectUniforms): lo spostamento visto a schermo va riportato li'.
void GLWidget::moveObjectOnScreen(const QVector3D &delta)
{
    placeObjectByUser(m_obj->position + placementRotation(*m_obj).conjugated().rotatedVector(delta));
}

void GLWidget::placeObjectByUser(const QVector3D &position)
{
    const float l = kObjectPositionLimit;
    setObjectPosition(QVector3D(std::clamp(position.x(), -l, l), std::clamp(position.y(), -l, l),
                                std::clamp(position.z(), -l, l)));
    emit objectPositionChangedByUser(m_obj->position);
}

H3::Vec4 GLWidget::objectCentreInView(int index)
{
    if (curvedSpace())
        return curvedGeometry().inverse(curvedViewer(curvedCamera()))
               * (curvedObjectPlacement(index) * Curved::Space::origin());
    // In euclideo w = 1: la carta (xyz / w, sotto) e' il punto della vista.
    const QVector3D v = m_view.map(objectPlacement(index).map(QVector3D()));
    return { double(v.x()), double(v.y()), double(v.z()), 1.0 };
}

bool GLWidget::objectScreenPoint(int index, QPointF *pixel)
{
    if (index < 0 || index >= int(m_objects.size())) return false;
    return viewPointOnScreen(objectCentreInView(index), pixel);
}

H3::Vec4 GLWidget::sceneCentreInView() const
{
    if (curvedSpace()) return curvedGeometry().inverse(curvedViewer(curvedCamera())) * Curved::Space::origin();
    const QVector3D v = m_view.map(QVector3D());
    return { double(v.x()), double(v.y()), double(v.z()), 1.0 };
}

bool GLWidget::sceneCentreScreenPoint(QPointF *pixel) const
{
    return viewPointOnScreen(sceneCentreInView(), pixel);
}

bool GLWidget::panoramaAngles(double x, double y, double z, double *lon, double *lat)
{
    const double d = std::sqrt(x * x + y * y + z * z);
    if (!(d > 1e-12)) return false;
    *lon = (std::abs(x) + std::abs(z) > 1e-12) ? std::atan2(x, -z) : 0.0;
    *lat = std::asin(std::clamp(y / d, -1.0, 1.0));
    return true;
}

H3::Vec4 GLWidget::panoramaMoved(const H3::Vec4 &p, double ndcX, double ndcY) const
{
    // Il punto alla stessa distanza dalla camera, nella direzione spostata di
    // (ndcX, ndcY): in longitudine e latitudine, i radianti per unita' NDC
    // della proiezione fittizia (panoramaFov). Oltre il giro la longitudine
    // continua dall'altra parte; la latitudine si ferma poco prima dei poli,
    // dove la longitudine non e' piu' definita.
    double lon = 0.0, lat = 0.0;
    if (!panoramaAngles(p.x, p.y, p.z, &lon, &lat)) return p;
    const double d = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    const double limit = 0.5 * M_PI - 1e-3;
    lon = std::remainder(lon + ndcX / double(m_projection(0, 0)), 2.0 * M_PI);
    lat = std::clamp(lat + ndcY / double(m_projection(1, 1)), -limit, limit);
    const double c = std::cos(lat);
    return { d * c * std::sin(lon), d * std::sin(lat), -d * c * std::cos(lon), p.w };
}

bool GLWidget::viewPointOnScreen(const H3::Vec4 &p, QPointF *pixel) const
{
    if (m_isFlatView || width() <= 0 || height() <= 0) return false;
    // NEL PANORAMA (scene R3 e superficie in ray marching) il punto va dove lo
    // porta la sua direzione, come in panoramaEyeClip: longitudine e
    // latitudine, coi radianti per unita' NDC della proiezione fittizia e lo
    // spostamento di una cattura. Si vede in ogni direzione, anche dietro.
    if (panoramaView() && curvedView() == CurvedView::None) {
        double lon = 0.0, lat = 0.0;
        if (!panoramaAngles(p.x, p.y, p.z, &lon, &lat)) return false;
        const double ndcX = double(m_projection(0, 0)) * lon - double(m_projection(0, 2));
        const double ndcY = double(m_projection(1, 1)) * lat - double(m_projection(1, 2));
        *pixel = QPointF((1.0 + ndcX) * 0.5 * width(), (1.0 - ndcY) * 0.5 * height());
        return true;
    }
    // La carta del vertex shader (hyperbolicClip): Klein, o il punto stesso
    // in euclideo, = xyz / w; Poincare' (o la stereografica di S3) nella
    // vista da fuori, xyz / (1 + w). In S3 in prospettiva conta la sola
    // direzione (sphericalClip), e un punto dietro la camera si vede davanti
    // con l'altra immagine, -p; nella carta ortogonale xyz nella palla della
    // sua semisfera, specchiato in quella di destra (sphericalChartPoint).
    Space4::Vec4 q = p;
    double d = q.w;
    switch (curvedView()) {
    case CurvedView::None:
        break;
    case CurvedView::Inside:
        if (m_spherical) {
            if (q.z > 0.0) q = { -q.x, -q.y, -q.z, -q.w };
            d = 1.0;
        }
        break;
    case CurvedView::OutsideBall:
        d = 1.0 + q.w;
        break;
    case CurvedView::TwoBalls:
        q.x = q.w >= 0.0 ? q.x - kS3ChartBallCentre : kS3ChartBallCentre - q.x;
        d = 1.0;
        break;
    case CurvedView::HalfSpace: {
        // (u, t, v) = (x, 1, z) / (w - y), halfSpaceProjection.
        const double s = q.w - q.y;
        if (!(s > 1e-300)) return false;
        q = { q.x / s, 1.0 / s, q.z / s, 1.0 };
        d = 1.0;
        break;
    }
    }
    const QVector4D clip = m_projection * QVector4D(float(q.x / d), float(q.y / d), float(q.z / d), 1.0f);
    if (!(clip.w() > 1e-6f)) return false;
    *pixel = QPointF((1.0 + double(clip.x() / clip.w())) * 0.5 * width(),
                     (1.0 - double(clip.y() / clip.w())) * 0.5 * height());
    return true;
}

// LO SPOSTAMENTO COL MOUSE: il centro dell'oggetto resta sotto il puntatore.
// Un pixel vale 2/W in NDC, e la proiezione da' x_ndc = (P00 x + P02 z) / w
// + P03 / w, con w = -z in prospettiva e 1 in ortogonale: a z fermo lo
// spostamento nella vista e' 2 dx w / (W P00). Senza passare dalla NDC z
// avanti e indietro: in float, a 50 unita', la profondita' riletta sbagliava
// di centesimi a ogni evento e l'oggetto scivolava in profondita'.
// - In euclideo (3D e 4D) sul piano dello schermo per il centro, alla stessa
//   profondita': lo spostamento dei tasti (moveObjectOnScreen), lungo.
// - In H3 in prospettiva alla STESSA DISTANZA dalla camera, nella direzione
//   del pixel nuovo: il piano dello schermo per il centro arriva all'infinito
//   dentro la vista (a 2 raggi circa al 40% della mezza larghezza), e
//   l'oggetto sarebbe sparito a meta' gesto. Cosi' segue il puntatore
//   ovunque, grande com'era.
// - Nella vista da fuori di H3 sul piano dello schermo della palla di
//   Poincare', fino al suo bordo (l'infinito, che li' si vede).
// In H3 il punto nuovo torna alla posizione dal centro della scena (mappa
// esponenziale, dentro le pose che precedono l'oggetto), path escluso.
bool GLWidget::dragObjectOnScreen(float dx, float dy)
{
    if (!objectDragActive() || m_isFlatView || width() <= 0 || height() <= 0) return false;
    const QMatrix4x4 &proj = m_projection;
    if (proj(0, 0) == 0.0f || proj(1, 1) == 0.0f) return false;
    const double ndcX = 2.0 * double(dx) / double(width());
    const double ndcY = -2.0 * double(dy) / double(height());   // lo schermo scende, la NDC sale
    const int k = selectedObject();
    H3::Vec4 p = objectCentreInView(k);
    // In S3 un centro dietro la camera si vede davanti con l'altra immagine
    // (-p): si sposta quella, poi si torna al punto.
    const bool antipodal = m_spherical && curvedView() == CurvedView::Inside && p.z > 0.0;
    if (antipodal) p = { -p.x, -p.y, -p.z, -p.w };

    H3::Vec4 moved;   // nella scena curva: il centro nuovo, nel riferimento di chi guarda
    if (!curvedSpace() && panoramaView()) {
        // NEL PANORAMA il centro resta alla sua distanza dalla camera e va
        // nella direzione del puntatore (panoramaMoved): anche di lato e
        // dietro, dove il piano dello schermo non c'e'.
        const H3::Vec4 q = panoramaMoved(p, ndcX, ndcY);
        const QVector3D delta(float(q.x - p.x), float(q.y - p.y), float(q.z - p.z));
        if (delta.isNull()) return false;
        moveObjectOnScreen(m_view.row(0).toVector3D() * delta.x() + m_view.row(1).toVector3D() * delta.y()
                           + m_view.row(2).toVector3D() * delta.z());
        return true;
    }
    if (!curvedSpace()) {
        const double w = double(proj(3, 2)) * p.z + double(proj(3, 3));
        if (!(w > 1e-9)) return false;   // dietro la camera
        const float sx = float(ndcX * w / double(proj(0, 0)));
        const float sy = float(ndcY * w / double(proj(1, 1)));
        if (sx == 0.0f && sy == 0.0f) return false;
        moveObjectOnScreen(m_view.row(0).toVector3D() * sx + m_view.row(1).toVector3D() * sy);
        return true;
    }
    const Curved::Space space = curvedGeometry();
    switch (curvedView()) {
    case CurvedView::None:
        return false;   // non c'e': curvedSpace() qui sopra
    case CurvedView::TwoBalls: {
        // LA CARTA ORTOGONALE (decisione dell'utente, 2026-12-02): il centro
        // segue il puntatore (m_s3ChartDrag), nella vista: x e y dello
        // schermo, la profondita' sua. Dentro una palla va sotto il
        // puntatore; fuori dalle palle aspetta sul bordo della sua, cioe'
        // sull'equatore; nell'altra palla ci passa. La palla di destra e'
        // specchiata (sphericalChartPoint di surface.vert): i due bordi che si
        // guardano sono lo stesso punto dell'equatore, e li' il passaggio e'
        // continuo in S3. Il centro resta a un millesimo dal bordo: w non
        // arriva a zero, e la semisfera resta certa anche coi float della
        // posizione.
        constexpr double kRim = 0.999;
        const double c = kS3ChartBallCentre;
        SphericalChartDrag &drag = m_s3ChartDrag;
        // Dove un centro sta nella carta: la palla (a destra se w < 0) e il
        // punto sullo schermo, x specchiato a destra.
        struct ChartSpot { bool right; double x, y; };
        const auto spotOf = [c](const H3::Vec4 &q) {
            const bool right = q.w < 0.0;
            return ChartSpot{ right, right ? c - q.x : q.x - c, q.y };
        };
        const ChartSpot now = spotOf(p);
        const ChartSpot was = spotOf(drag.centre);
        if (drag.object != k || now.right != was.right) {
            // Un altro oggetto, o un centro passato da se' nell'altra palla:
            // il puntatore riparte dal centro.
            drag.object = k;
            drag.right = now.right;
            drag.x = now.x;
            drag.y = now.y;
        } else {
            // Lo stesso oggetto. Se il centro si e' mosso da se' (un moto, la
            // scena che gira) il puntatore lo segue dello stesso tratto e
            // resta dov'era rispetto a lui: dentro la palla e' ancora il
            // centro, e l'oggetto che aspettava sul bordo continua ad
            // aspettare mentre il gesto prosegue. Prima il puntatore tornava
            // sul centro, e con la scena che girava l'oggetto spinto oltre il
            // bordo non arrivava mai all'altra palla (segnalazione
            // dell'utente, 2026-12-03, col pad).
            drag.x += now.x - was.x;
            drag.y += now.y - was.y;
        }
        drag.x += ndcX / double(proj(0, 0));
        drag.y += ndcY / double(proj(1, 1));
        const auto inside = [&](double centreX) {
            const double dx = drag.x - centreX;
            return dx * dx + drag.y * drag.y < kRim * kRim;
        };
        // Il centro nella carta della sua palla (prima dello specchio) e la palla.
        double bx = 0.0, by = 0.0, bz = 0.0;
        if (inside(-c) || inside(c)) {
            drag.right = inside(c);
            bx = drag.right ? c - drag.x : drag.x + c;
            by = drag.y;
            // La profondita' resta, dentro la palla.
            const double zMax = std::sqrt(std::max(0.0, kRim * kRim - bx * bx - by * by));
            bz = std::clamp(p.z, -zMax, zMax);
        } else {
            // Sul bordo della sua palla, dalla parte del puntatore.
            const double dx = drag.x - (drag.right ? c : -c);
            const double len = std::hypot(dx, drag.y);
            if (len < 1e-12) return false;
            bx = kRim * (drag.right ? -dx : dx) / len;
            by = kRim * drag.y / len;
        }
        const double w = std::sqrt(std::max(0.0, 1.0 - bx * bx - by * by - bz * bz));
        moved = { bx, by, bz, drag.right ? -w : w };
        break;
    }
    case CurvedView::OutsideBall: {
        const H3::Vec3 b = space.toOutsideChart(p);
        const H3::Vec3 b2{ b.x + ndcX / double(proj(0, 0)), b.y + ndcY / double(proj(1, 1)), b.z };
        if (!space.inOutsideChart(b2)) return false;   // oltre il bordo
        moved = space.fromOutsideChart(b2);
        break;
    }
    case CurvedView::HalfSpace: {
        // NEL SEMISPAZIO sul piano dello schermo per il centro, nella carta
        // (u, t, v): la destra e' u, l'alto (0, cos a, -sin a) (halfSpaceProjection);
        // le unita' per NDC dalla lunghezza delle due righe della proiezione.
        // Non sotto il pavimento, il bordo dello spazio.
        const double s = p.w - p.y;
        if (!(s > 1e-300)) return false;
        const double a = kHalfSpaceTilt * M_PI / 180.0;
        const double sx = ndcX / double(proj.row(0).toVector3D().length());
        const double sy = ndcY / double(proj.row(1).toVector3D().length());
        const double u = p.x / s + sx, t = 1.0 / s + sy * std::cos(a), v = p.z / s - sy * std::sin(a);
        if (!(t > 1e-6)) return false;
        const double b = t + (u * u + v * v) / t;
        moved = { u / t, 0.5 * (b - 1.0 / t), v / t, 0.5 * (b + 1.0 / t) };
        break;
    }
    case CurvedView::Inside: {
        // La direzione dalla camera: x/(-z), y/(-z) sono cio' che la
        // prospettiva moltiplica per P00 e P11. La distanza resta: sinh (sin in
        // S3) nella parte spaziale, cosh (cos) in w.
        const double s = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
        if (!(p.z < 0.0) || s < 1e-12) return false;   // dietro la camera, o nella camera
        const double ax = p.x / -p.z + ndcX / double(proj(0, 0));
        const double ay = p.y / -p.z + ndcY / double(proj(1, 1));
        const double n = std::sqrt(ax * ax + ay * ay + 1.0);
        moved = { s * ax / n, s * ay / n, -s / n, p.w };
        break;
    }
    }
    if (antipodal) moved = { -moved.x, -moved.y, -moved.z, -moved.w };
    SurfaceObject &o = *m_obj;
    const H3::Vec4 inScene = space.inverse(curvedPlacementPrefix(o)) * (curvedViewer(curvedCamera()) * moved);
    const H3::Vec3 t = space.logAtOrigin(inScene);
    const double unit = curvedK();
    if (!std::isfinite(t.x) || !std::isfinite(t.y) || !std::isfinite(t.z) || unit <= 0.0) return false;
    const QVector3D centre(float(t.x / unit), float(t.y / unit), float(t.z / unit));
    placeObjectByUser(o.position + (centre - effectivePosition(o)));
    // Il centro che il puntatore della carta ortogonale ha prodotto: al
    // prossimo passo, se e' ancora lui, il puntatore prosegue.
    if (sphericalChartView()) m_s3ChartDrag.centre = objectCentreInView(k);
    return true;
}

// LO SCORRIMENTO DELLA SCENA COL MOUSE: la camera scorre di lato, senza girare,
// e il centro della scena resta sotto il puntatore.
// - In euclideo (3D e 4D, che proietta in 3D prima della camera) il gemello
//   di dragObjectOnScreen: lo spostamento sul piano dello schermo per il
//   centro, alla sua profondita', ma della camera e nel verso opposto. A path
//   fermo la vista e' lookAt(m_cameraPos, m_pathTarget): scorrono tutti e due,
//   o la camera girerebbe. In ortogonale la distanza della camera dal centro
//   e' la mezza altezza della finestra (render), e scorrendo di lato
//   crescerebbe: la scena si rimpicciolirebbe a ogni gesto. Li' la profondita'
//   non si vede (raggi paralleli), e la camera torna alla distanza di prima
//   lungo l'asse di vista.
// - In H3 la camera trasla nel SUO riferimento, come i tasti Left/Right/Up/
//   Down del dock (virtualMove), di quanto serve perche' il centro si veda
//   nella direzione del puntatore. Non la traslazione lungo la geodetica fra
//   il centro e la sua posizione nuova: lontano dal centro sposterebbe la
//   camera di e^(2D) volte il passo (D la distanza), cioe' a salti di raggi
//   per pixel.
// - Nella vista da fuori di H3 la camera scorre nella palla di Poincare', alla
//   stessa distanza dal centro (panCurvedOutsideView). In S3 lo stesso.
// Il centro dietro la camera (superata coi tasti): conta un punto davanti alla
// sua distanza dal centro, per non bloccare il gesto.
bool GLWidget::dragSceneOnScreen(float dx, float dy)
{
    if (!sceneDragActive() || width() <= 0 || height() <= 0) return false;
    const QMatrix4x4 &proj = m_projection;
    if (proj(0, 0) == 0.0f || proj(1, 1) == 0.0f) return false;
    const double ndcX = 2.0 * double(dx) / double(width());
    const double ndcY = -2.0 * double(dy) / double(height());   // lo schermo scende, la NDC sale
    if (ndcX == 0.0 && ndcY == 0.0) return false;
    switch (curvedView()) {
    case CurvedView::None:
        break;
    case CurvedView::Inside:
        return panCurvedCamera(ndcX, ndcY);
    case CurvedView::OutsideBall:
        return panCurvedOutsideView(ndcX / double(proj(0, 0)), ndcY / double(proj(1, 1)));
    case CurvedView::HalfSpace: {
        // Il semispazio scorre con la vista Orthogonal da cui nasce
        // (halfSpaceProjection): lo spostamento sullo schermo nella carta, sul
        // piano verticale per il centro della finestra (l'alto dello schermo
        // vi sale di cos a), riportato nella palla col fattore conforme.
        const double k = halfSpaceWindow().scale;
        const double a = kHalfSpaceTilt * M_PI / 180.0;
        const double sx = ndcX / double(proj.row(0).toVector3D().length());
        const double sy = ndcY / double(proj.row(1).toVector3D().length()) / std::cos(a);
        return panCurvedOutsideView(sx / k, sy / k);
    }
    case CurvedView::TwoBalls:
        // La carta ortogonale scorre come una mappa (la camera non si vede).
        panSphericalChart(ndcX, ndcY);
        return true;
    }

    const QVector3D right = m_view.row(0).toVector3D();
    const QVector3D up = m_view.row(1).toVector3D();
    const QVector3D forward = -m_view.row(2).toVector3D();
    if (panoramaView()) {
        // NEL PANORAMA la camera scorre senza girare finche' il centro della
        // scena si vede nella direzione del puntatore, alla stessa distanza
        // (panoramaMoved, come l'oggetto). Il centro nella camera: un punto
        // davanti alla distanza di render().
        const QVector3D c = m_view.map(QVector3D());
        H3::Vec4 p{ double(c.x()), double(c.y()), double(c.z()), 1.0 };
        if (c.length() < 1e-3f) {
            double d = m_cameraPos.length();
            if (d < 0.1) d = 4.0;   // come camDist in render()
            p = { 0.0, 0.0, -d, 1.0 };
        }
        const H3::Vec4 q = panoramaMoved(p, ndcX, ndcY);
        const QVector3D step = -(right * float(q.x - p.x) + up * float(q.y - p.y) - forward * float(q.z - p.z));
        if (step.isNull()) return false;
        m_cameraPos += step;
        if (m_isPathFollowing) m_pathTarget += step;
        updateViewMatrix();
        update();
        return true;
    }
    // w = 1 in ortogonale, la profondita' del centro in prospettiva.
    double w = double(proj(3, 2)) * double(m_view.map(QVector3D()).z()) + double(proj(3, 3));
    if (!(w > 1e-3)) {
        w = m_cameraPos.length();
        if (w < 0.1) w = 4.0;   // come camDist in render()
    }
    QVector3D step = -(right * float(ndcX * w / double(proj(0, 0))) + up * float(ndcY * w / double(proj(1, 1))));
    if (projectionMode == Ortho4D) {
        // |m_cameraPos + step + forward t| = |m_cameraPos|, la radice piu' vicina
        // a 0. Oltre (spostamento di lato piu' lungo della distanza) si toglie
        // solo la componente lungo la vista: continuo, e la finestra cresce.
        const QVector3D p = m_cameraPos + step;
        const float b = QVector3D::dotProduct(p, forward);
        const float disc = b * b - p.lengthSquared() + m_cameraPos.lengthSquared();
        const float t = disc < 0.0f ? -b : (b >= 0.0f ? -b + std::sqrt(disc) : -b - std::sqrt(disc));
        step += forward * t;
    }
    m_cameraPos += step;
    if (m_isPathFollowing) m_pathTarget += step;
    updateViewMatrix();
    update();
    return true;
}

bool GLWidget::panCurvedCamera(double ndcX, double ndcY)
{
    const QMatrix4x4 &proj = m_projection;
    const Curved::Space space = curvedGeometry();
    H3::Vec4 p = sceneCentreInView();
    const double s = std::sqrt(p.x * p.x + p.y * p.y + p.z * p.z);
    if (!(p.z < 0.0) || s < 1e-9) {
        double d = space.distance(Curved::Space::origin(), curvedCamera() * Curved::Space::origin());
        if (d < 0.1 * curvedK()) d = 4.0 * curvedK();   // come camDist in render()
        p = space.expAtOrigin({ 0.0, 0.0, -d });
    }
    // La direzione voluta: x/(-z), y/(-z) sono cio' che la prospettiva
    // moltiplica per P00 e P11 (come in dragObjectOnScreen).
    const double ax = p.x / -p.z + ndcX / double(proj(0, 0));
    const double ay = p.y / -p.z + ndcY / double(proj(1, 1));
    // La traslazione l = (lx, ly, 0) della camera: il centro si vede in
    // T(-l) p. Newton sulle due componenti, derivate per differenze: il passo
    // di un evento e' piccolo e bastano due o tre iterazioni.
    const auto miss = [&](double lx, double ly, double *fx, double *fy) {
        const H3::Vec4 q = space.translation({ -lx, -ly, 0.0 }) * p;
        if (!(q.z < 0.0)) return false;
        *fx = q.x / -q.z - ax;
        *fy = q.y / -q.z - ay;
        return true;
    };
    double lx = 0.0, ly = 0.0, fx = 0.0, fy = 0.0;
    if (!miss(lx, ly, &fx, &fy)) return false;
    for (int i = 0; i < 12 && std::abs(fx) + std::abs(fy) > 1e-12; ++i) {
        constexpr double h = 1e-7;
        double fxa, fya, fxb, fyb;
        if (!miss(lx + h, ly, &fxa, &fya) || !miss(lx, ly + h, &fxb, &fyb)) return false;
        const double j11 = (fxa - fx) / h, j21 = (fya - fy) / h;
        const double j12 = (fxb - fx) / h, j22 = (fyb - fy) / h;
        const double det = j11 * j22 - j12 * j21;
        if (!(std::abs(det) > 1e-18)) return false;
        lx -= (j22 * fx - j12 * fy) / det;
        ly -= (j11 * fy - j21 * fx) / det;
        if (!miss(lx, ly, &fx, &fy)) return false;
    }
    if (!(std::abs(fx) + std::abs(fy) < 1e-9) || !std::isfinite(lx) || !std::isfinite(ly)) return false;
    const Space4::Matrix before = curvedCamera();
    moveCurvedCamera(space.translation({ lx, ly, 0.0 }));   // col limite di distanza
    return !sameMatrix(curvedCamera(), before);
}

// La vista da fuori: la camera euclidea ortogonale guarda la palla dal lato
// della camera iperbolica, centrata dove quella sta di lato (la finestra della
// proiezione, curvedOutsideOffset) e larga quanto dice la sua distanza dal
// centro (curvedOrthoHalfHeight). In S3 lo stesso nella stereografica. Il centro della palla a schermo segue il
// puntatore se la camera scorre di lato nella palla del verso opposto; la
// profondita' non si vede, e la camera vi torna alla sua distanza dal centro,
// cosi' la finestra resta grande uguale. L'orientamento portato nel centro
// resta: la vista non gira.
bool GLWidget::panCurvedOutsideView(double sx, double sy)
{
    const Curved::Space space = curvedGeometry();
    const H3::Matrix rc = Curved::transportedToCentre(space, curvedCamera());
    const H3::Vec3 b = space.toOutsideChart(curvedCamera() * Curved::Space::origin());
    const auto axis = [&](int c) { return H3::Vec3{ rc.m[0][c], rc.m[1][c], rc.m[2][c] }; };
    const H3::Vec3 e0 = axis(0), e1 = axis(1), e2 = axis(2);
    H3::Vec3 p{ b.x - e0.x * sx - e1.x * sy, b.y - e0.y * sx - e1.y * sy, b.z - e0.z * sx - e1.z * sy };
    const double pb = p.x * e2.x + p.y * e2.y + p.z * e2.z;
    const double disc = pb * pb - (p.x * p.x + p.y * p.y + p.z * p.z) + (b.x * b.x + b.y * b.y + b.z * b.z);
    const double t = disc < 0.0 ? -pb : (pb >= 0.0 ? -pb + std::sqrt(disc) : -pb - std::sqrt(disc));
    p = { p.x + e2.x * t, p.y + e2.y * t, p.z + e2.z * t };
    if (!space.inOutsideChart(p)) return false;   // oltre l'infinito
    const H3::Matrix moved = space.renormalized(space.translationTo(space.fromOutsideChart(p)) * rc);
    const double before = space.distance(Curved::Space::origin(), curvedCamera() * Curved::Space::origin());
    const double after = space.distance(Curved::Space::origin(), moved * Curved::Space::origin());
    if (after > space.maxCameraDistance() && after > before) return false;
    curvedCameraRef() = moved;
    update();
    return true;
}

// Attorno alla direzione di vista (la riga z della vista esce dallo schermo:
// angolo positivo = antiorario a schermo), portata dentro la rotazione della
// scena come la posizione. Gira attorno al centro dell'oggetto.
void GLWidget::rollObjectOnScreen(float angle)
{
    const QVector3D view = curvedSpace() ? curvedCameraRotation().column(2).toVector3D()   // H3, S3
                                        : m_view.row(2).toVector3D();
    const QVector3D axis = placementRotation(*m_obj).conjugated().rotatedVector(view);
    m_obj->rotationQuat = (QQuaternion::fromAxisAndAngle(axis, angle) * m_obj->rotationQuat).normalized();
    markUserRotated();
    emit rotationChanged();
    update();
}


// ==========================================================
// ANIMATION & MOTION CONTROL
// ==========================================================

void GLWidget::addObjectRotation(SurfaceObject &o, float dPrecession, float dNutation, float dSpin,
                                 const QMatrix4x4 &screenAxes)
{
    // --- ROTAZIONE BASATA SUGLI ASSI DELLO SCHERMO (Trackball Style) ---
    // Gli assi: quelli del mondo, o le colonne di screenAxes (H3, vedi glwidget.h).
    const bool world = screenAxes.isIdentity();
    const QVector3D ax = world ? QVector3D(1.0f, 0.0f, 0.0f) : screenAxes.column(0).toVector3D();
    const QVector3D ay = world ? QVector3D(0.0f, 1.0f, 0.0f) : screenAxes.column(1).toVector3D();
    const QVector3D az = world ? QVector3D(0.0f, 0.0f, 1.0f) : screenAxes.column(2).toVector3D();

    // 1. Mouse Destra/Sinistra (dPrecession) -> Ruota attorno all'asse Y verticale
    QQuaternion yRot = QQuaternion::fromAxisAndAngle(ay.x(), ay.y(), ay.z(), dPrecession);

    // 2. Mouse Su/Giù (dNutation) -> Ruota attorno all'asse X orizzontale
    QQuaternion xRot = QQuaternion::fromAxisAndAngle(ax.x(), ax.y(), ax.z(), dNutation);

    // 3. Spin (dSpin) -> Ruota attorno all'asse Z (profondità/vista)
    QQuaternion zRot = QQuaternion::fromAxisAndAngle(az.x(), az.y(), az.z(), dSpin);

    // 4. Applica le rotazioni: Ordine: Y * X * Z * VecchiaRotazione
    // Questo garantisce che la rotazione avvenga rispetto al punto di vista dell'osservatore
    o.rotationQuat = yRot * xRot * zRot * o.rotationQuat;

    // Normalizza per evitare errori di arrotondamento nel tempo
    o.rotationQuat.normalize();

    // L'ambiente gira tutta la scena: la stessa rotazione, sugli stessi assi
    // dello schermo, agli oggetti (sceneRotation).
    if (sceneFollowsEnvironment(o))
        m_sceneRotation.rotation = (yRot * xRot * zRot * m_sceneRotation.rotation).normalized();

    emit rotationChanged();
    update();
}

void GLWidget::rotateSelected4D(float dOmega, float dPhi, float dPsi)
{
    m_obj->omega += dOmega;
    m_obj->phi   += dPhi;
    m_obj->psi   += dPsi;
    if (sceneFollowsEnvironment(*m_obj)) m_sceneRotation.angles4D += QVector3D(dOmega, dPhi, dPsi);
}

bool GLWidget::isObjectRotating(int index) const
{
    if (index < 0 || index >= int(m_objects.size())) return false;
    return isObjectRotating(*m_objects[index]);
}

bool GLWidget::anyObjectRotating() const
{
    if (!rotationTimer || !rotationTimer->isActive()) return false;
    for (const auto &obj : m_objects)
        if (obj->rotating) return true;
    return false;
}

// Acceso: il timer (ri)parte, come il resumeMotion di sempre. Spento: il timer
// si ferma solo se nessun altro oggetto ruota.
bool GLWidget::objectHasRotationSpeed(int index) const
{
    if (index < 0 || index >= int(m_objects.size())) return false;
    const SurfaceObject &o = *m_objects[index];
    for (float v : { o.nutationSpeed, o.precessionSpeed, o.spinSpeed,
                     o.omegaSpeed, o.phiSpeed, o.psiSpeed })
        if (std::abs(v) > 0.001f) return true;
    return false;
}

void GLWidget::setObjectRotating(int index, bool on)
{
    if (index < 0 || index >= int(m_objects.size()) || !rotationTimer) return;
    if (m_objects[index]->fixed) on = false;   // un oggetto fisso non ha moti propri
    m_objects[index]->rotating = on;
    if (on) {
        rotationTimer->start();
        return;
    }
    for (const auto &obj : m_objects)
        if (obj->rotating) return;
    rotationTimer->stop();
}

GLWidget::ObjectMotionHold GLWidget::holdObjectMotion()
{
    ObjectMotionHold hold;
    for (const auto &obj : m_objects) {
        SurfaceObject &o = *obj;
        if (o.surfaceAnimating) hold.geometryClock.push_back(&o);
        o.surfaceClockHeld = o.surfaceAnimating;
        o.surfaceAnimating = false;
    }
    // Le rotazioni: fermo il tick, i GO restano (vedi ObjectMotionHold).
    if (rotationTimer) rotationTimer->stop();
    return hold;
}

void GLWidget::releaseObjectMotion(const ObjectMotionHold &hold)
{
    auto alive = [this](const SurfaceObject *p) -> SurfaceObject * {
        for (const auto &obj : m_objects)
            if (obj.get() == p) return obj.get();
        return nullptr;
    };
    resumeObjectRotations();   // chi ha il GO acceso riparte
    for (const auto &obj : m_objects) obj->surfaceClockHeld = false;
    bool anyClock = false;
    for (const SurfaceObject *p : hold.geometryClock)
        if (SurfaceObject *o = alive(p)) { o->surfaceAnimating = true; anyClock = true; }
    if (anyClock && m_animTimer && !m_animTimer->isActive()) {
        m_surfaceTimer.restart();   // azzera la base del dt: niente salti
        m_animTimer->start();
    }
}

void GLWidget::resumeObjectRotations()
{
    if (!rotationTimer || rotationTimer->isActive()) return;
    for (const auto &obj : m_objects)
        if (obj->rotating) { rotationTimer->start(); return; }
}

void GLWidget::pauseMotion() {
    setObjectRotating(selectedObject(), false);
}

void GLWidget::resumeMotion() {
    setObjectRotating(selectedObject(), true);
}

void GLWidget::startAnimationTimer() {
    if (m_animTimer && !m_animTimer->isActive()) {
        m_surfaceTimer.restart();   // azzera la base del dt: niente salti
        m_animTimer->start();
    }
}

// Ferma solo i TICK: gli orologi restano dove sono. Qui si scriveva
// m_manualTime = elapsed reale, una base sommata a TUTTI gli orologi: ogni
// stop/start (il Save Record, il menu della libreria) faceva saltare avanti le
// animazioni dei secondi trascorsi dall'ultimo start -- misurato: geometria da
// 3.97 a 8.10, texture FERMA da 0 a 4.09.
void GLWidget::stopAnimationTimer() {
    if (m_animTimer && m_animTimer->isActive()) m_animTimer->stop();
}

void GLWidget::stopAllTimers() {
    // Ferma la rotazione fisica
    if (rotationTimer->isActive()) rotationTimer->stop();

    // Ferma l'animazione shader (Shadertoy)
    if (m_animTimer->isActive()) m_animTimer->stop();
}

// Riporta all'origine i tre orologi globali (le fasce hanno i propri reset).
// Nessuna base da azzerare a parte: il tempo mostrato E' l'orologio, quindi
// non puo' piu' "resuscitare" da un timer esterno (il bug della sfera RM che
// nasceva a t=43 veniva da li').
void GLWidget::resetTime() {
    m_surfaceTimer.restart();
    m_lastRealTime = 0.0f;
    m_obj->timeGeom = 0.0f;
    m_obj->timeTex = 0.0f;
    m_timeBg = 0.0f;
    m_vol.time = 0.0f;   // il volume della scena (glwidget_volume.cpp)
    m_obj->volume.time = 0.0f;
    update();
}

// Riavvia dall'inizio il SOLO orologio indicato. Per la texture di SUPERFICIE
// colore e displacement leggono lo stesso clock (dummyZero.x), quindi basta
// azzerare timeTex; lo SFONDO ha il suo (m_timeBg).
// Non si passa da resetTime(): quella azzera anche timeGeom,
// cioe' la geometria, che un click sulla texture non riguarda -- fermerebbe la
// superficie animata insieme alla texture.
void GLWidget::resetTextureTime(bool background) {
    if (background) {
        m_timeBg = 0.0f;
    } else {
        m_obj->timeTex = 0.0f;
        // Anche gli orologi PER-MESH: appartengono allo stesso modulo texture e
        // il riclic lo riavvia tutto (il chiamante rilancia gia' le loro
        // animazioni con restartAnimatedMeshTextures). Lasciarli avanti
        // ripartirebbe la globale da zero e le fasce da meta' ciclo.
        if (m_obj->engine) {
            for (MeshPart &mp : m_obj->engine->mutableMeshParts())
                mp.timeTex = 0.0f;
        }
    }
    // NIENTE m_surfaceTimer.restart() qui: quel timer produce il dt CONDIVISO da
    // tutti e tre gli orologi (geometria, texture, sfondo), e ribasarlo farebbe
    // perdere a geometria e sfondo la frazione di tempo gia' trascorsa dal loro
    // ultimo tick. Il reset cade fra due tick, quindi il primo dt dopo di esso e'
    // quello normale di un frame: la texture riparte da ~0 senza scatti.
    update();
}

void GLWidget::resetAllClocks() {
    // Di tutti gli oggetti della scena: "ricomincia da t = 0" vale per tutti.
    for (const auto &obj : m_objects) {
        SurfaceObject &o = *obj;
        if (o.engine) {
            for (MeshPart &mp : o.engine->mutableMeshParts())
                mp.timeTex = 0.0f;
        }
        o.borderTimeTex = 0.0f;
        o.pathTime[0] = o.pathTime[1] = 0.0f;
        if (&o != m_obj) { o.timeGeom = 0.0f; o.timeTex = 0.0f; }
    }
    resetTime();
}

void GLWidget::setSurfaceAnimating(bool animating) {
    m_obj->surfaceAnimating = animating;
    if (animating && m_animTimer && !m_animTimer->isActive()) {
        m_surfaceTimer.restart();   // azzera la base del dt: niente salti
        m_animTimer->start();
    }
}

void GLWidget::setBackgroundTextureAnimating(bool animating)
{
    m_bgAnimating = animating;
    if (animating && m_animTimer && !m_animTimer->isActive()) {
        m_surfaceTimer.restart();
        m_animTimer->start();
    }
}

void GLWidget::setSurfaceTextureAnimating(bool animating) {
    m_obj->texAnimating = animating;
    if (animating && m_animTimer && !m_animTimer->isActive()) {
        m_surfaceTimer.restart();   // azzera la base del dt: niente salti
        m_animTimer->start();        // <-- avvia anche se il flag era già true
    }
}

// Unica implementazione dell'avanzamento degli orologi (vedi glwidget.h):
// la chiama il render col dt reale e il loop del recorder col dt del frame.
// Ogni orologio avanza SOLO col proprio flag: e' questo che tiene fermo un
// modulo fermato dall'utente, dal vivo come nel video. Se corrono insieme,
// avanzano dello stesso identico dt e restano in sincrono.
void GLWidget::advanceClocksBy(float dt) {
    // Gli orologi di ogni oggetto IN SCENA -- fuori dalla sua finestra un
    // oggetto resta fermo e quando entra parte da dove era --, poi quello
    // dello sfondo (della vista). T no: e' il tempo del path dell'ambiente.
    for (const auto &obj : m_objects)
        if (isOnStage(*obj)) advanceObjectClocksBy(*obj, dt);
    if (m_bgAnimating) m_timeBg += dt;
    if (m_vol.enabled && m_vol.animating) m_vol.time += dt;
}

bool GLWidget::isOnStage(const SurfaceObject &o) const
{
    if (&o == m_objects.front().get()) return true;   // l'ambiente c'e' sempre
    if (o.fixed) return true;                          // e cio' che ne fa parte
    if (o.windowIn > 0.0f && m_sceneTime < o.windowIn) return false;
    if (o.windowOut > 0.0f && m_sceneTime >= o.windowOut) return false;
    return true;
}

bool GLWidget::isObjectOnStage(int index) const
{
    if (index < 0 || index >= int(m_objects.size())) return false;
    return isOnStage(*m_objects[index]);
}

bool GLWidget::hasTimeline() const
{
    for (size_t k = 1; k < m_objects.size(); ++k)
        if (m_objects[k]->windowIn > 0.0f || m_objects[k]->windowOut > 0.0f) return true;
    return false;
}

void GLWidget::setObjectSphericalNative(int index, bool on)
{
    if (index <= 0 || index >= int(m_objects.size())) return;
    SurfaceObject &o = *m_objects[index];
    if (o.sphericalNative == on) return;
    o.sphericalNative = on;
    // Il punto entra in S3 in un altro modo (S3_NATIVE): si ricompila il suo shader.
    rebuildShader(o);
    update();
}

bool GLWidget::setObjectPath(int index, int kind, const QString &x, const QString &y, const QString &z,
                             const QString &p)
{
    if (index <= 0 || index >= int(m_objects.size()) || !m_objects[index]->engine) return false;
    SurfaceObject &o = *m_objects[index];
    const bool hadP = objectHasP(o);
    if (!o.engine->compileObjectPath(kind, x, y, z, p)) return false;
    // Il path in uso e' uno scritto, se ce n'e': il primo scritto, o l'altro
    // quando questo si svuota.
    const int other = 1 - o.pathKind;
    if (!o.engine->objectPathActive(o.pathKind) && o.engine->objectPathActive(other)) o.pathKind = other;
    // La P(t) entra o esce dallo shader (HAS_OBJECT_P): si ricompila il suo.
    if (objectHasP(o) != hadP) rebuildShader(o);
    // L'orologio del path avanza nel render: serve il tick dei fotogrammi.
    if (anyObjectPathRunning()) startAnimationTimer();
    update();
    return true;
}

void GLWidget::setObjectPathRunning(int index, bool on)
{
    if (index <= 0 || index >= int(m_objects.size())) return;
    if (m_objects[index]->fixed) on = false;   // un oggetto fisso non ha moti propri
    m_objects[index]->pathRunning = on;
    m_objects[index]->pathStoppedLeavingS3 = false;   // un comando: il ritorno in S3 non lo riavvia
    if (on && anyObjectPathRunning()) startAnimationTimer();
}

bool GLWidget::isObjectPathRunning(int index) const
{
    return objectHasPath(index) && m_objects[index]->pathRunning;
}

bool GLWidget::isObjectPathRunning(int index, int kind) const
{
    return isObjectPathRunning(index) && m_objects[index]->pathKind == kind;
}

int GLWidget::objectPathKind(int index) const
{
    return index >= 0 && index < int(m_objects.size()) ? m_objects[index]->pathKind : 0;
}

void GLWidget::setObjectPathKind(int index, int kind)
{
    if (index <= 0 || index >= int(m_objects.size())) return;
    m_objects[index]->pathKind = kind;
    update();
}

int GLWidget::objectPathSpeed(int index, int kind) const
{
    return index >= 0 && index < int(m_objects.size()) ? m_objects[index]->pathSpeed[kind]
                                                       : SurfaceObject::kPathSpeedDefault;
}

void GLWidget::setObjectPathSpeed(int index, int kind, int speed)
{
    if (index <= 0 || index >= int(m_objects.size())) return;
    m_objects[index]->pathSpeed[kind] = speed;
}

bool GLWidget::anyObjectPathRunning() const
{
    for (int k = 1; k < int(m_objects.size()); ++k)
        if (isObjectPathRunning(k)) return true;
    return false;
}

QStringList GLWidget::objectPath(int index, int kind) const
{
    if (index < 0 || index >= int(m_objects.size()) || !m_objects[index]->engine)
        return { QString(), QString(), QString(), QString() };
    return m_objects[index]->engine->objectPath(kind);
}

bool GLWidget::objectHasPath(int index) const
{
    return objectHasPath(index, objectPathKind(index));
}

bool GLWidget::objectHasPath(int index, int kind) const
{
    return index > 0 && index < int(m_objects.size()) && m_objects[index]->engine
           && m_objects[index]->engine->objectPathActive(kind);
}

bool GLWidget::objectPathCanRun(int index) const
{
    return objectHasPath(index) && !m_objects[index]->fixed;
}

float GLWidget::objectPathTime(int index) const
{
    if (index < 0 || index >= int(m_objects.size())) return 0.0f;
    return m_objects[index]->pathTime[m_objects[index]->pathKind];
}

QVector3D GLWidget::effectivePosition(SurfaceObject &o)
{
    return o.position + pathOffset(o).toVector3D();
}

QVector4D GLWidget::pathOffset(SurfaceObject &o)
{
    if (isEnvironment(o) || !o.engine || !o.engine->objectPathActive(o.pathKind)) return QVector4D();
    return o.engine->evaluateObjectPath(o.pathKind, o.pathTime[o.pathKind]);
}

QVector3D GLWidget::objectEffectivePosition(int index) const
{
    if (index < 0 || index >= int(m_objects.size())) return QVector3D();
    return const_cast<GLWidget *>(this)->effectivePosition(*m_objects[index]);
}

void GLWidget::setObjectWindow(int index, float in, float out)
{
    if (index <= 0 || index >= int(m_objects.size())) return;   // l'ambiente no
    if (m_objects[index]->fixed) return;                        // un oggetto fisso e' sempre in scena
    m_objects[index]->windowIn = std::max(0.0f, in);
    m_objects[index]->windowOut = std::max(0.0f, out);
    update();
}

float GLWidget::objectWindowIn(int index) const
{
    return index >= 0 && index < int(m_objects.size()) ? m_objects[index]->windowIn : 0.0f;
}

float GLWidget::objectWindowOut(int index) const
{
    return index >= 0 && index < int(m_objects.size()) ? m_objects[index]->windowOut : 0.0f;
}

bool GLWidget::objectFixed(int index) const
{
    return index > 0 && index < int(m_objects.size()) && m_objects[index]->fixed;
}

void GLWidget::setObjectFixed(int index, bool on)
{
    if (index <= 0 || index >= int(m_objects.size())) return;   // l'ambiente e' gia' l'ambiente
    SurfaceObject &o = *m_objects[index];
    if (o.fixed == on) return;
    // I riferimenti (cameraPathFrame, SurfaceObject::frame) non c'entrano: un
    // oggetto fa da riferimento fisso o mobile, e il blocco non tocca il suo.
    if (on) {
        // Fermo e sempre in scena: la finestra se ne va, GO e path si fermano e
        // le velocita' si azzerano. Le formule del path restano, inerti: tolto
        // il blocco, Departure le riavvia. Gli orologi (geometria, texture) no:
        // una superficie animata resta animata, come lo sfondo dell'ambiente.
        o.windowIn = o.windowOut = 0.0f;
        setObjectRotating(index, false);
        o.nutationSpeed = o.precessionSpeed = o.spinSpeed = 0.0f;
        o.omegaSpeed = o.phiSpeed = o.psiSpeed = 0.0f;
        o.pathRunning = false;
    }
    o.fixed = on;
    update();
}

void GLWidget::advanceObjectClocksBy(SurfaceObject &o, float dt) {
    // Il passo del frame serve anche alla sezione dei tubi (smorzamento degli
    // scatti): preso qui, che e' il punto comune a render live e REC.
    o.tubeFrameDt = dt;
    // Il tempo del path dell'oggetto: il suo orologio (fermo col master).
    if (o.pathRunning && o.engine && o.engine->objectPathActive(o.pathKind))
        o.pathTime[o.pathKind] += dt * float(o.pathSpeed[o.pathKind]) / float(SurfaceObject::kPathSpeedDefault);
    if (o.surfaceAnimating) o.timeGeom += dt;
    if (o.texAnimating)     o.timeTex  += dt;

    // OROLOGI PER-MESH DELLA TEXTURE: stesso dt dei globali, ogni parte col
    // proprio flag -- e' cio' che permette di fermarne una sola.
    if (o.engine) {
        for (MeshPart &mp : o.engine->mutableMeshParts())
            if (mp.texAnimating) mp.timeTex += dt;
    }

    // OROLOGIO DELLA TEXTURE DEL BORDO: stesso dt, proprio flag.
    if (o.borderTexAnimating) o.borderTimeTex += dt;
    // Il volume dentro l'oggetto (glwidget_volume.cpp).
    if (o.volume.enabled && o.volume.animating) o.volume.time += dt;
}

GLWidget::ClockTimes GLWidget::clockTimes(const SurfaceObject &o) const {
    return { kClockOrigin + o.timeGeom, kClockOrigin + o.timeTex, kClockOrigin + m_timeBg };
}


// ==========================================================
// UTILITIES
// ==========================================================

void GLWidget::setCaptureVerticalScale(float scale)
{
    m_captureVerticalScale = qBound(0.05f, scale, 1.0f);
}

void GLWidget::setCaptureLineWidth(int pixels)
{
    m_captureLineWidth = qBound(1, pixels, 64);
    ++m_captureSerial;   // nuova cattura: le strisce si ricostruiscono
    if (m_captureLineWidth > 1) return;
    // Cattura finita: 32 byte a segmento che a schermo non servono.
    for (const auto &o : m_objects) {
        delete o->wireQuadVbo;
        o->wireQuadVbo = nullptr;
    }
}

bool GLWidget::wireframeQuadsEligible() const
{
    if (m_isFlatView) return false;
    for (const auto &o : m_objects) {
        if (!objectShowsWireframe(*o)) continue;
        if (o->engineMode != SurfaceObject::ModeParametric || o->isCustomMesh || !o->engine) return false;
        if (o->engine->isTubeModeActive() && !o->engine->isScriptModeActive()) return false;
    }
    return true;
}

bool GLWidget::wireframeQuadsActive() const
{
    for (const auto &o : m_objects)
        if (objectShowsWireframe(*o) && !o->wireQuadPipeline) return false;
    return true;
}

// WIREFRAME A STRISCE DI TRIANGOLI (solo catture di immagini con spessore > 1).
// Le linee della GPU sono sempre larghe un pixel e senza bordo sfumato; qui ogni
// segmento diventa una striscia di due triangoli larga a piacere, con la
// copertura calcolata nel fragment. I vertici della superficie li valuta la GPU:
// per questo l'istanza porta i due estremi (come stanno nel buffer della
// superficie) e il vertex shader (HAS_WIRE_QUAD) valuta tutti e due.
// Due passate, come fra gli opachi: prima la profondita' del corpo delle linee, poi
// il colore. A ogni pixel passa solo la linea piu' vicina, quindi agli incroci non
// vince l'ultima disegnata e con alpha < 1 le giunzioni non si sommano.
// Non adatto a tubi e mesh custom (posizioni non valutabili dai soli estremi):
// quelli restano sulle linee native.
void GLWidget::prepareWireQuads(SurfaceObject &o, QRhiResourceUpdateBatch *resourceUpdates)
{
    if (m_captureLineWidth <= 1 || o.wireQuadSerial == m_captureSerial) return;
    o.wireQuadSerial = m_captureSerial;
    if (o.engineMode != SurfaceObject::ModeParametric || o.isCustomMesh || m_isFlatView) return;
    if (!o.wireframePipeline || o.wireframeIndices.size() < 2 || !objectShowsWireframe(o)) return;

    if (!o.wireQuadPipeline) {
        QString vsSource = createVertexShaderSource(o, o.eqX, o.eqY, o.eqZ, o.eqW);
        if (vsSource.contains(QLatin1String("#define IS_TUBE")) || vsSource.contains(QLatin1String("#define CUSTOM_MESH")))
            return;
        QString fsSource = createFragmentShaderSource(o, o.customFragmentCode);
        const QString define = QStringLiteral("#version 450\n#define HAS_WIRE_QUAD\n");
        QString fsDepthSource = fsSource;
        vsSource.replace(QStringLiteral("#version 450"), define);
        fsSource.replace(QStringLiteral("#version 450"), define);
        fsDepthSource.replace(QStringLiteral("#version 450"), define + QStringLiteral("#define WIRE_QUAD_DEPTH\n"));
        const QShader vs = bakeShader(vsSource.toUtf8(), QShader::VertexStage);
        const QShader fs = bakeShader(fsSource.toUtf8(), QShader::FragmentStage);
        const QShader fsDepth = bakeShader(fsDepthSource.toUtf8(), QShader::FragmentStage);
        if (!vs.isValid() || !fs.isValid() || !fsDepth.isValid()) return;

        QRhiVertexInputLayout layout;
        layout.setBindings({ QRhiVertexInputBinding(8 * sizeof(float), QRhiVertexInputBinding::PerInstance, 1) });
        layout.setAttributes({
            { 0, 0, QRhiVertexInputAttribute::Float4, 0 },
            { 0, 1, QRhiVertexInputAttribute::Float4, 4 * sizeof(float) }
        });
        QRhiGraphicsPipeline::TargetBlend blend;
        blend.enable   = true;
        blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
        blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        blend.srcAlpha = QRhiGraphicsPipeline::One;
        blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
        QRhiGraphicsPipeline::TargetBlend noColor;
        noColor.colorWrite = {};
        ensureDynamicBindings(o, o.surfaceTexture ? o.surfaceTexture : m_dummyTexture);
        auto makePipeline = [&](const QShader &frag, bool depthPass) -> QRhiGraphicsPipeline * {
            QRhiGraphicsPipeline *p = rhi()->newGraphicsPipeline();
            p->setTopology(QRhiGraphicsPipeline::Triangles);
            p->setVertexInputLayout(layout);
            p->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, frag } });
            p->setSampleCount(renderTarget()->sampleCount());
            p->setDepthTest(true);
            p->setDepthWrite(depthPass);
            p->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
            p->setCullMode(QRhiGraphicsPipeline::None);
            p->setTargetBlends({ depthPass ? noColor : blend });
            p->setShaderResourceBindings(o.bindingsDyn ? o.bindingsDyn : o.bindings);
            p->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
            if (p->create()) return p;
            qWarning() << "prepareWireQuads: create() fallita, si ricade sulle linee native.";
            delete p;
            return nullptr;
        };
        o.wireQuadDepthPipeline = makePipeline(fsDepth, true);
        if (!o.wireQuadDepthPipeline) return;
        o.wireQuadPipeline = makePipeline(fs, false);
        if (!o.wireQuadPipeline) {
            delete o.wireQuadDepthPipeline;
            o.wireQuadDepthPipeline = nullptr;
            return;
        }
    }

    // Le istanze: i due estremi di ogni segmento. In S3 una copia dei
    // segmenti per immagine (objectImageCount: le due immagini da dentro, le
    // due palle nella carta ortogonale), con l'immagine nella z degli
    // estremi, che nella griglia parametrica vale 0 (surface.vert,
    // sphericalImage). Prima le strisce disegnavano la sola immagine diretta
    // e la sola palla di sinistra: l'istanza e' il segmento, non l'immagine.
    const std::vector<Vertex> &vertices = o.engine->getVertices();
    const size_t segments = o.wireframeIndices.size() / 2;
    const quint32 images = objectImageCount(o);
    std::vector<float> data;
    data.reserve(segments * 8 * images);
    for (quint32 image = 0; image < images; ++image) {
        for (size_t k = 0; k < segments; ++k) {
            for (int e = 0; e < 2; ++e) {
                const unsigned int i = o.wireframeIndices[2 * k + e];
                const QVector4D p = i < vertices.size() ? vertices[i].position : QVector4D();
                data.insert(data.end(), { p.x(), p.y(), float(image), p.w() });
            }
        }
    }
    o.wireQuadSegments = int(segments);
    o.wireQuadImages = int(images);
    const quint32 bytes = quint32(data.size() * sizeof(float));
    if (!o.wireQuadVbo || o.wireQuadVbo->size() < bytes) {
        delete o.wireQuadVbo;
        o.wireQuadVbo = rhi()->newBuffer(QRhiBuffer::Static, QRhiBuffer::VertexBuffer, bytes);
        o.wireQuadVbo->create();
    }
    resourceUpdates->uploadStaticBuffer(o.wireQuadVbo, 0, bytes, data.data());
}

// Gli spostamenti (in pixel) della finestra con cui si ridisegna il wireframe per
// dargli lo spessore chiesto: una croce centrata sull'origine (2n-1 punti contro
// i ~0.8 n^2 di un disco). Una linea orizzontale prende lo spessore dai punti
// verticali e una verticale da quelli orizzontali; in diagonale resta almeno 0.7 n.
QVector<QPoint> GLWidget::wireframeOffsets() const
{
    QVector<QPoint> offs;
    const int n = m_captureLineWidth;
    const int lo = -((n - 1) / 2);
    offs.append(QPoint(0, 0));
    for (int k = lo; k < lo + n; ++k)
        if (k != 0) { offs.append(QPoint(k, 0)); offs.append(QPoint(0, k)); }
    return offs;
}

int GLWidget::maxTextureSize()
{
    return rhi() ? rhi()->resourceLimit(QRhi::TextureSizeMax) : 4096;
}

QVector4D GLWidget::captureViewWindow() const
{
    if (!m_hiResCapture) return QVector4D(1.0f, 1.0f, 0.0f, 0.0f);
    const QSize out = renderTarget() ? renderTarget()->pixelSize() : QSize();
    const float imageAspect = out.height() > 0 ? float(out.width()) / float(out.height()) : 1.0f;
    const float viewAspect = height() > 0 ? float(width()) / float(height()) : imageAspect;
    // Il campo orizzontale dell'immagine, in frazioni di quello della vista:
    // rapporto dell'immagine per la scala verticale, diviso il rapporto della
    // vista (1 per un'immagine piu' larga, che riduce il campo verticale).
    const float kx = std::min(1.0f, imageAspect * m_captureVerticalScale / viewAspect);
    const float ky = std::min(1.0f, m_captureVerticalScale);
    return QVector4D(kx, ky, m_captureShift.x(), m_captureShift.y());
}

float GLWidget::effectiveCameraFov() const
{
    // Nel Panorama il campo non e' quello dello slider: e' quello fittizio che
    // porta la finestra della sfera (panoramaFov), scalato allo stesso modo.
    const float fov = panoramaView() ? panoramaFov() : m_cameraFov;
    if (m_captureVerticalScale >= 0.9999f) return fov;
    const float halfRad = fov * 0.5f * float(M_PI) / 180.0f;
    return 2.0f * std::atan(std::tan(halfRad) * m_captureVerticalScale) * 180.0f / float(M_PI);
}

bool GLWidget::panoramaContext() const
{
    // La superficie sola in ray marching (in una scena l'ambiente e' sempre
    // parametrico, MainWindow::startScene), o una scena R3 (m_scene3D fuori da
    // H3 e S3), dove dal 2026-12-10 ci arriva anche il tasto Projection.
    if (curvedSpace()) return false;
    return m_scene3D || (m_objects.size() == 1 && m_objects.front()->engineMode == ModeImplicit);
}

float GLWidget::panoramaFov() const
{
    // 360 gradi sulla larghezza della VISTA, non dell'immagine di una cattura
    // (che ne mostra la parte sotto il riquadro guida): la mezza altezza vale
    // pi * h / w radianti, e la prospettiva fittizia la porta come tangente
    // del mezzo campo. Sotto i 180 gradi per ogni finestra non assurda (in
    // verticale sul telefono, h / w = 2.2, sono 164).
    // Nel VIDEO 360 (setPanorama360Capture) sulla larghezza dell'uscita: a 2:1
    // la mezza altezza e' pi / 2, i poli sul bordo alto e su quello basso.
    const bool output = m_panorama360Capture && m_hiResCapture && !m_captureOutputSize.isEmpty();
    const double w = std::max(1, output ? m_captureOutputSize.width() : width());
    const double h = std::max(1, output ? m_captureOutputSize.height() : height());
    return float(2.0 * std::atan(M_PI * h / w) * 180.0 / M_PI);
}

const QString &GLWidget::panoramaShaderCode()
{
    // Tutta la sfera delle direzioni attorno alla camera, equirettangolare come
    // i panorami 360: il centro della vista e' la direzione in cui la camera
    // guarda, la longitudine va sulla larghezza (sempre 360 gradi), la
    // latitudine in altezza con la stessa scala angolare. Una finestra piu'
    // larga di 2:1 taglia un poco i poli, una piu' stretta lascia il fondo
    // sopra e sotto.
    // IL PIXEL DIVENTA DUE ANGOLI linearmente: lon = ndc.x * kx, lat = ndc.y *
    // ky, ndc gia' riportato al centro della vista (meno lo spostamento di una
    // cattura). kx e ky, i radianti per unita' NDC, li porta la proiezione
    // fittizia (panoramaFov): 1 / |P[0][0]| e 1 / |P[1][1]|. Oltre il giro
    // (|lon| > pi) o oltre i poli (|lat| > pi/2) non c'e' direzione: li' il
    // fondo. La direzione e' nel riferimento della camera (che guarda verso
    // -Z, con Y in alto).
    // LA PROFONDITA' di un punto a distanza d dalla camera: quella che la
    // prospettiva proj da' al punto alla stessa distanza sull'asse, come la
    // vista da dentro di S3. Cresce con d in ogni direzione, anche dietro la
    // camera, dove la prospettiva vera non vale; se ne usa solo la z (con la w).
    // Le costanti scritte qui: chi include questo pezzo non ha sempre PI.
    static const QString code = QStringLiteral(
        "bool panoramaOutside(vec2 lonLat) {\n"
        "    return abs(lonLat.x) > 3.14159265 || abs(lonLat.y) > 1.57079633;\n"
        "}\n"
        "vec3 panoramaEyeDir(vec2 lonLat) {\n"
        "    float c = cos(lonLat.y);\n"
        "    return vec3(c * sin(lonLat.x), sin(lonLat.y), -c * cos(lonLat.x));\n"
        "}\n"
        "vec4 panoramaDepthClip(mat4 proj, float d) {\n"
        "    return proj * vec4(0.0, 0.0, -max(d, 1.0e-6), 1.0);\n"
        "}\n"
        // UN PUNTO DELL'OCCHIO sullo schermo (le mesh, surface.vert, e il
        // reticolo, createLatticePipeline): dove lo porta la sua direzione,
        // con la profondita' della distanza e w = 1 (la mappa non e'
        // proiettiva: i varying si interpolano lineari sullo schermo; un punto
        // piu' vicino del near ha la profondita' sotto lo zero, e la GPU lo
        // taglia come il piano vicino). copy: quale delle tre copie lo
        // disegna, per la cucitura dietro la camera (0 la vista, 1 e 2 la
        // stessa spostata di un giro a destra e a sinistra). In pano le
        // longitudini nei tre tagli e la copia, per panoramaWrongCopy
        // (panoramaFragmentShaderCode).
        "vec4 panoramaEyeClip(vec3 e, mat4 proj, float copy, out vec4 pano) {\n"
        "    float d = length(e);\n"
        "    vec3 dir = (d > 1.0e-12) ? e / d : vec3(0.0, 0.0, -1.0);\n"
        "    float lon = (abs(dir.x) + abs(dir.z) > 1.0e-9) ? atan(dir.x, -dir.z) : 0.0;\n"
        "    float lat = asin(clamp(dir.y, -1.0, 1.0));\n"
        "    float lonB = (lon < 0.0) ? lon + 6.28318531 : lon;\n"
        "    float lonC = (lon <= -1.57079633) ? lon + 6.28318531 : lon;\n"
        "    float lonDrawn = (copy < 0.5) ? lon : ((copy < 1.5) ? lonB : lonB - 6.28318531);\n"
        "    pano = vec4(lon, lonB, lonC, copy);\n"
        "    vec4 depth = panoramaDepthClip(proj, d);\n"
        "    return vec4(proj[0][0] * lonDrawn - proj[2][0], proj[1][1] * lat - proj[2][1],\n"
        "                depth.z / depth.w, 1.0);\n"
        "}\n");
    return code;
}

// LA PROFONDITA' DI S3 DA DENTRO. Era quella della prospettiva per un punto a
// quella distanza davanti alla camera (1 - near / distanza): dopo pi greco tutto
// finiva schiacciato contro 1. L'altra immagine di un oggetto vicino alla
// camera sta a quasi 2 pi, e due facce a 1e-4 raggi l'una dall'altra vi
// differivano di 6e-9, sotto il passo del depth buffer a 24 bit (6e-8): si
// contendevano i pixel a chiazze (scena dell'utente, Hurricane in scala 0.01
// accanto alla camera, 2026-12-18). Lineare nella distanza il passo e' 4e-7
// raggi su tutto il giro. Non e' affine sullo schermo: interpolata fra i vertici,
// accanto alla camera sbagliava l'ordine delle pareti (2026-12-27). Le mesh la
// scrivono pixel per pixel (surface.frag, sphericalAlong), come il ray marching;
// il reticolo (sphericalClipZ), a tratti corti, la interpola. Il taglio davanti
// alla camera, per le mesh, e' in sphericalClip (surface.vert).
QString GLWidget::sphericalDepthShaderCode() const
{
    const bool zeroToOne = !rhi() || rhi()->isClipDepthZeroToOne();
    return QStringLiteral(
        "float sphericalWindowDepth(float along) { return clamp(along / %1, 0.0, 1.0); }\n"
        "float sphericalClipZ(float along, float w) {\n"
        "    float d = sphericalWindowDepth(along);\n"
        "    return (%2 ? d : 2.0 * d - 1.0) * w;\n"
        "}\n")
        .arg(QString::number(kS3DepthFar, 'f', 9), zeroToOne ? QStringLiteral("true") : QStringLiteral("false"));
}

const QString &GLWidget::halfSpaceShaderCode()
{
    // Il semispazio superiore di Poincare' (CurvedView::HalfSpace, vedi
    // glwidget.h): dal punto P dell'iperboloide, nel riferimento della palla,
    // (u, t, v) = (x, 1, z) / (w - y). La proiezione (halfSpaceProjection, piu'
    // la correzione del backend) e' ortogonale: la sua prima riga va lungo la
    // destra dello schermo, la terza contro l'asse di vista (lo z del clip cala
    // verso chi guarda, con ogni backend), e la seconda puo' cambiare segno
    // (Vulkan): l'alto si ricava dalle altre due.
    static const QString code = QStringLiteral(
        "vec3 halfSpaceRight(mat4 proj) { return normalize(vec3(proj[0][0], proj[1][0], proj[2][0])); }\n"
        "vec3 halfSpaceBack(mat4 proj) { return -normalize(vec3(proj[0][2], proj[1][2], proj[2][2])); }\n"
        "vec3 halfSpaceUp(mat4 proj) { return cross(halfSpaceBack(proj), halfSpaceRight(proj)); }\n"
        "vec3 halfSpacePoint(vec4 P) { return vec3(P.x, 1.0, P.z) / (P.w - P.y); }\n"
        // Il differenziale della carta: un vettore tangente X in P. Conforme:
        // l'immagine di una normale e' normale all'immagine della superficie.
        "vec3 halfSpaceVector(vec4 P, vec4 X) {\n"
        "    float s = P.w - P.y;\n"
        "    return (vec3(X.x, 0.0, X.z) - vec3(P.x, 1.0, P.z) * ((X.w - X.y) / s)) / s;\n"
        "}\n"
        // La luce frontale sul modello: il coseno fra la normale nella carta e
        // l'asse di vista. pos = P.xyz (w si ricava), normal la normale 4D.
        "float halfSpaceViewCosine(mat4 proj, vec3 pos, vec4 normal) {\n"
        "    vec4 P = vec4(pos, sqrt(1.0 + dot(pos, pos)));\n"
        "    vec3 n = halfSpaceVector(P, normal);\n"
        "    return dot(n, halfSpaceBack(proj)) / max(length(n), 1.0e-30);\n"
        "}\n"
        // Il ritorno: (u, t, v) -> P, con w - y = 1 / t e w + y = t + (u^2 + v^2) / t.
        "vec4 halfSpaceToHyperboloid(vec3 h) {\n"
        "    float a = 1.0 / h.y;\n"
        "    float b = h.y + (h.x * h.x + h.z * h.z) / h.y;\n"
        "    return vec4(h.x * a, 0.5 * (b - a), h.z * a, 0.5 * (a + b));\n"
        "}\n"
        // Un punto del pavimento (t = 0, il bordo dello spazio) e' una direzione
        // del bordo della palla: la stereografica inversa.
        "vec3 halfSpaceBoundaryDirection(vec2 uv) {\n"
        "    float r2 = dot(uv, uv);\n"
        "    return vec3(2.0 * uv.x, r2 - 1.0, 2.0 * uv.y) / (r2 + 1.0);\n"
        "}\n");
    return code;
}

const QString &GLWidget::panoramaFragmentShaderCode()
{
    // QUALE COPIA TIENE IL TRIANGOLO (panoramaEyeClip: le tre copie per la
    // cucitura dietro la camera). Le longitudini del vertice variano sul
    // triangolo in modo lineare sullo schermo, coi gradienti costanti sul
    // triangolo. Quella che mette il triangolo al suo posto in questa copia (x
    // nella copia 0, y nelle copie 1 e 2) ha il gradiente della vista; l'altra
    // delle due ha lo STESSO gradiente se nessuna delle due salta di un giro fra
    // i vertici, cioe' se il triangolo non passa per una delle due cuciture,
    // dietro o davanti alla camera. Quale delle due lo dice la terza
    // longitudine, tagliata di lato e continua su tutte e due: vicino a pi,
    // dietro. (Confrontare solo le grandezze dei gradienti non basta: nelle
    // copie spostate un triangolo che passa davanti diventa una scheggia lunga
    // mezza vista, e il salto del giro finisce tutto nel gradiente verticale.)
    // Il triangolo che passa DIETRO lo tengono le copie 1 e 2, che lo disegnano
    // intero ai due bordi; la copia 0 lo disegnerebbe da un bordo all'altro.
    // Tutti gli altri li tiene la sola copia 0 (le copie 1 e 2 li disegnerebbero
    // due volte, o fuori dalla vista). Solo nei fragment (le derivate); da
    // chiamare in cima a main, in flusso uniforme: le derivate non si possono
    // prendere dopo un discard.
    static const QString code = QStringLiteral(
        "bool panoramaWrongCopy(vec4 pano) {\n"
        "    vec2 gLon = vec2(dFdx(pano.x), dFdy(pano.x));\n"
        "    vec2 gLonB = vec2(dFdx(pano.y), dFdy(pano.y));\n"
        "    bool copy0 = pano.w < 0.5;\n"
        "    vec2 gPlaced = copy0 ? gLon : gLonB;\n"
        "    vec2 gOther = gLonB - gLon;\n"
        "    bool seam = dot(gOther, gOther) > 0.25 * dot(gPlaced, gPlaced);\n"
        "    bool behind = seam && pano.z > 1.57079633;\n"
        "    return copy0 ? behind : !behind;\n"
        "}\n");
    return code;
}

QSize GLWidget::captureRenderSize(const QSize &out, float verticalScale) const
{
    if (out.isEmpty() || !m_captureResample) return out;
    const double viewH = double(height()) * devicePixelRatioF() * double(std::clamp(verticalScale, 0.05f, 1.0f));
    if (viewH <= 0.0 || double(out.height()) >= viewH * 0.999) return out;
    double f = viewH / double(out.height());
    // Il lato massimo della GPU (una vista enorme e un'uscita molto stretta).
    const int maxSide = rhi() ? rhi()->resourceLimit(QRhi::TextureSizeMax) : 0;
    if (maxSide > 0) f = std::min(f, double(maxSide) / double(std::max(out.width(), out.height())));
    if (f <= 1.0) return out;
    return QSize(int(std::lround(out.width() * f)), int(std::lround(out.height() * f)));
}

void GLWidget::beginHiResCapture(int w, int h) {
    if (w <= 0 || h <= 0) return;
    m_hiResCapture = true;
    m_captureOutputSize = QSize(w, h);
    // Fissa il color buffer offscreen di QRhiWidget alla risoluzione di export:
    // d'ora in poi render() disegna NATIVAMENTE a quella misura (renderTarget()->
    // pixelSize() diventa questa) e grabFramebuffer() restituisce pixel nitidi.
    // Un'uscita piu' piccola della vista si disegna alla scala della vista e
    // getFrameForVideo la riduce (captureRenderSize). La scala verticale delle
    // immagini va impostata prima (ImageCapture::render lo fa).
    setFixedColorBufferSize(captureRenderSize(QSize(w, h), m_captureVerticalScale));
    // La riconfigurazione del render target avviene al prossimo grab/render:
    // grabFramebuffer() in getFrameForVideo fa un render sincrono e raccoglie la
    // nuova dimensione. Niente processEvents (ignorato su iOS).
}

void GLWidget::endHiResCapture() {
    if (!m_hiResCapture) return;
    m_hiResCapture = false;
    m_captureOutputSize = QSize();
    // Torna a seguire la dimensione a schermo del widget (QSize() = dinamica).
    setFixedColorBufferSize(QSize());
    this->repaint();
}

QImage GLWidget::getFrameForVideo(int targetW, int targetH, bool useFbo) {
    // Mesh CUSTOM (flusso geodetico): i vertici correnti del motore sono la
    // griglia appena caricata da setCustomMesh (che alza meshNeedsUpdate per
    // il re-upload, fatto da render() durante il grab). computeMesh() qui la
    // SOVRASCRIVEREBBE con la valutazione parametrica delle equazioni — per
    // gli script metrici la display map, cioe' una lamina piatta nel video.
    // Il ricalcolo CPU pre-grab serve solo alla mesh parametrica.
    if (m_obj->meshNeedsUpdate && !m_obj->isCustomMesh) updateSurfaceData();

    // 1. Catturiamo il frame. grabFramebuffer() (QRhiWidget) esegue da sé un render
    //    SINCRONO e restituisce i PIXEL REALI del color buffer: non serve repaint()
    //    né processEvents (quest'ultimo con ExcludeUserInputEvents è IGNORATO su iOS
    //    e spammava il log, oltre a non forzare nulla). In modalità hi-res capture
    //    (FBO) il buffer è già fissato alla risoluzione di export -> nessun upscale.
    QImage img = this->grabFramebuffer();

    // Fallback anti-crash: se la cattura RHI fallisce, prova il vecchio grab().
    if (img.isNull()) {
        img = this->grab().toImage();
    }
    if (img.isNull()) {
        img = QImage(targetW > 0 ? targetW : 1920,
                     targetH > 0 ? targetH : 1080,
                     QImage::Format_RGBA8888);
        img.fill(Qt::black);
        return img;
    }

    // 2. Uscita piu' piccola della vista: disegnata alla scala della vista
    //    (captureRenderSize), si riduce qui alla misura chiesta. Ricampionamento
    //    morbido (media delle aree): e' la vista rimpicciolita.
    if (m_hiResCapture && !m_captureOutputSize.isEmpty() && img.size() != m_captureOutputSize) {
        img = img.scaled(m_captureOutputSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
        img.setDevicePixelRatio(1.0);
    }

    // 3. In hi-res capture il buffer è GIÀ alla risoluzione di export: NON riscalare
    //    (eviterebbe la nitidezza appena guadagnata). Negli altri casi (motore
    //    Screen Upscale con risoluzione fissa) la vista entra TUTTA nel formato
    //    del video, alla scala dello schermo, e le fasce che avanzano restano
    //    nere: ai lati se la vista e' piu' stretta del video, sopra e sotto se
    //    piu' larga. Stirandola (IgnoreAspectRatio) usciva deformata;
    //    ritagliandola cambiava la scala (con la Library aperta, vista quasi
    //    quadrata, il toro usciva ingrandito e tagliato). A riempire il formato
    //    di scena vera e' il motore FBO, che ridisegna con l'aspetto del video.
    //    Il video conta i PIXEL: grabFramebuffer porta il devicePixelRatio dello
    //    schermo (2 su Retina) e drawImage disegnava la vista a meta' misura, in
    //    un quarto del fotogramma.
    if (!m_hiResCapture && targetW > 0 && targetH > 0 &&
            (img.width() != targetW || img.height() != targetH)) {
        QImage fitted = img.scaled(targetW, targetH, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        fitted.setDevicePixelRatio(1.0);
        QImage framed(targetW, targetH, fitted.format());
        framed.fill(Qt::black);
        QPainter(&framed).drawImage((targetW - fitted.width()) / 2, (targetH - fitted.height()) / 2, fitted);
        img = framed;
    }

    return img;
}

bool GLWidget::validateAndApplyParametricShader(const QString &customLogic)
{
    // TOGLIERE il codice custom non puo' essere la causa di un errore: si
    // registra sempre, senza dry-run (un rifiuto lascerebbe nel motore la
    // texture di prima a texture ormai spenta). Stessa regola di
    // setTextureCode("") e setDisplacementCode("") per il Ray Marching.
    if (customLogic.trimmed().isEmpty()) {
        m_obj->customFragmentCode.clear();
        rebuildShader();
        return true;
    }

    // 1. DRY RUN FRAGMENT
    QString fsSource = createFragmentShaderSource(*m_obj, customLogic);
    {
        QShaderBaker baker;
        baker.setSourceString(fsSource.toUtf8(), QShader::FragmentStage);
        baker.setGeneratedShaderVariants({QShader::StandardShader});
        baker.setGeneratedShaders({ {QShader::SpirvShader, QShaderVersion(100)} });
        QShader shader = baker.bake();
        if (!shader.isValid()) {
            m_lastCompilationError = "FRAGMENT: " + baker.errorMessage();
            return false;
        }
    }

    // NIENTE prova del VERTEX: il codice della texture li' non c'e', e il
    // vertex si costruisce dalle equazioni del momento, gia' provate al loro
    // commit (setParametricEquations). A meta' load potevano non combaciare
    // ancora col vincolo (Oloid, vincolo in W: "'W' undeclared") e la texture
    // veniva rifiutata per un errore non suo. rebuildShader e' differito: la
    // pipeline si ricostruisce al frame dopo, con lo stato del load completo.
    // (In Ray Marching poi quel vertex non disegna nulla, e con uno script
    // implicito falliva sempre: la SDF su 'p' dentro getRawPosition.)

    // 2. APPLICA
    m_obj->customFragmentCode = customLogic;
    rebuildShader();
    return true;
}

bool GLWidget::validateAndApplyImplicitShader(const QString &eqF, const QString &texCode, const QString &dispCode,
                                              bool useCrossSection)
{
    // Salvataggio di emergenza dei vecchi parametri funzionanti
    QString oldEq = useCrossSection ? m_obj->eqCrossSectionF : m_obj->eqImplicitF;
    QString oldTex = m_obj->textureCode;
    QString oldDisp = m_obj->displacementCode;
    bool oldUsesCrossSection = m_obj->implicitUsesCrossSection;

    // Prepariamo i nuovi parametri per generare lo shader
    if (useCrossSection) {
        m_obj->eqCrossSectionF = eqF;
    } else {
        m_obj->eqImplicitF = eqF;
    }
    m_obj->implicitUsesCrossSection = useCrossSection;
    m_obj->textureCode = texCode;
    m_obj->displacementCode = dispCode;

    QString fsSource = createImplicitFragmentShader(*m_obj);

    // DRY RUN
    QShaderBaker baker;
    baker.setSourceString(fsSource.toUtf8(), QShader::FragmentStage);
    baker.setGeneratedShaderVariants({QShader::StandardShader});
    baker.setGeneratedShaders({ {QShader::SpirvShader, QShaderVersion(100)} });

    QShader shader = baker.bake();
    if (!shader.isValid()) {
        m_lastCompilationError = baker.errorMessage();

        // RIPRISTINO: Se la compilazione fallisce, rimettiamo tutto a posto!
        if (useCrossSection) {
            m_obj->eqCrossSectionF = oldEq;
        } else {
            m_obj->eqImplicitF = oldEq;
        }
        m_obj->implicitUsesCrossSection = oldUsesCrossSection;
        m_obj->textureCode = oldTex;
        m_obj->displacementCode = oldDisp;
        return false;
    }

    // Se compila, la pipeline prosegue sicura. Questo percorso setta eqImplicitF
    // direttamente (bypassa setImplicitEquation), quindi rileviamo qui il
    // condizionamento del campo per il fallback trasparenza (vedi implicitIllConditioned).
    detectImplicitConditioning(eqF);
    rebuildShader();
    return true;
}

bool GLWidget::validateAndApplyTextureDisplacement(const QString &texCode, const QString &dispCode)
{
    // Salvataggio di emergenza
    QString oldTex = m_obj->textureCode;
    QString oldDisp = m_obj->displacementCode;

    // Prepariamo i nuovi parametri per generare lo shader. eqImplicitF
    // resta invariato — è già valido (per i record script-mode è settato da
    // validateAndApplyImplicitScript).
    m_obj->textureCode = texCode;
    m_obj->displacementCode = dispCode;

    QString fsSource = createImplicitFragmentShader(*m_obj);

    // DRY RUN
    QShaderBaker baker;
    baker.setSourceString(fsSource.toUtf8(), QShader::FragmentStage);
    baker.setGeneratedShaderVariants({QShader::StandardShader});
    baker.setGeneratedShaders({ {QShader::SpirvShader, QShaderVersion(100)} });

    QShader shader = baker.bake();
    if (!shader.isValid()) {
        m_lastCompilationError = baker.errorMessage();
        // RIPRISTINO
        m_obj->textureCode = oldTex;
        m_obj->displacementCode = oldDisp;
        return false;
    }

    // Se compila, la pipeline prosegue
    rebuildShader();
    return true;
}

bool GLWidget::validateAndApplyBackgroundShader(const QString &scriptCode)
{
    // Genera la stessa stringa fsSource che produrrebbe rebuildBackgroundShader
    QString fsSource = createBackgroundFragmentShader(false, scriptCode);

    // DRY RUN con un baker locale: a differenza di bakeShader (la funzione del
    // widget che genera multi-target SPIR-V/GLSL/HLSL/MSL), qui generiamo solo
    // SPIR-V. Questo rende isValid() affidabile: se SPIR-V fallisce, sappiamo
    // che lo shader è rotto e blocchiamo prima di toccare la pipeline.
    QShaderBaker baker;
    baker.setSourceString(fsSource.toUtf8(), QShader::FragmentStage);
    baker.setGeneratedShaderVariants({QShader::StandardShader});
    baker.setGeneratedShaders({ {QShader::SpirvShader, QShaderVersion(100)} });

    QShader shader = baker.bake();
    if (!shader.isValid()) {
        m_lastCompilationError = baker.errorMessage();
        return false;
    }

    // OK: applichiamo davvero
    m_bgScriptCode = scriptCode;
    m_bgIsScript = true;
    m_useBackgroundTexture = true;
    rebuildBackgroundShader(false, scriptCode);
    update();
    return true;
}

bool GLWidget::validateAndApplyParametricScript(const QString &scriptCodeGLSL)
{
    // Salva lo stato attuale dello script per ripristinarlo se fallisce
    QString oldScript = m_obj->engine->getScriptCodeGLSL();
    QString oldCutout = m_obj->engine->getCutoutCodeGLSL();
    bool oldScriptMode = m_obj->engine->isScriptModeActive();
    // Lo script sostituisce un eventuale tubo.
    const bool oldTube = m_obj->engine->isTubeModeActive();

    // Applica temporaneamente per testare
    m_obj->engine->setScriptCodeGLSL(scriptCodeGLSL);
    m_obj->engine->setScriptMode(true);
    m_obj->engine->setTubeMode(false);

    // Genera il vertex shader con lo script applicato
    QString vsSource = createVertexShaderSource(*m_obj, "0", "0", "0", "0");

    // DRY RUN: solo SPIR-V con baker locale (vedi pattern background)
    QShaderBaker baker;
    baker.setSourceString(vsSource.toUtf8(), QShader::VertexStage);
    baker.setGeneratedShaderVariants({QShader::StandardShader});
    baker.setGeneratedShaders({ {QShader::SpirvShader, QShaderVersion(100)} });

    QShader shader = baker.bake();
    if (!shader.isValid()) {
        m_lastCompilationError = "VERTEX (script): " + baker.errorMessage();
        // RIPRISTINO: rimettiamo lo stato di prima
        m_obj->engine->setScriptCodeGLSL(oldScript);
        m_obj->engine->setCutoutCodeGLSL(oldCutout);
        m_obj->engine->setScriptMode(oldScriptMode);
        m_obj->engine->setTubeMode(oldTube);
        return false;
    }

    // DRY RUN FRAGMENT: valida anche l'eventuale sezione CUTOUT (già impostata
    // nell'engine da onRunScriptClicked prima di chiamare questa funzione).
    QString fsSource = createFragmentShaderSource(*m_obj, m_obj->customFragmentCode);
    QShaderBaker fragBaker;
    fragBaker.setSourceString(fsSource.toUtf8(), QShader::FragmentStage);
    fragBaker.setGeneratedShaderVariants({QShader::StandardShader});
    fragBaker.setGeneratedShaders({ {QShader::SpirvShader, QShaderVersion(100)} });

    QShader fragShader = fragBaker.bake();
    if (!fragShader.isValid()) {
        m_lastCompilationError = "FRAGMENT (cutout): " + fragBaker.errorMessage();
        m_obj->engine->setScriptCodeGLSL(oldScript);
        m_obj->engine->setCutoutCodeGLSL(oldCutout);
        m_obj->engine->setScriptMode(oldScriptMode);
        m_obj->engine->setTubeMode(oldTube);
        return false;
    }

    // OK: lo script è valido. Lo lasciamo applicato e schedula il rebuild.
    rebuildShader();
    return true;
}

bool GLWidget::validateAndApplyImplicitScript(const QString &scriptCodeGLSL)
{
    QString oldScript     = m_obj->engine->getScriptCodeGLSL();
    bool    oldScriptMode = m_obj->engine->isScriptModeActive();

    m_obj->engine->setScriptCodeGLSL(scriptCodeGLSL);
    m_obj->engine->setScriptMode(true);

    // createImplicitFragmentShader() inietta lo scriptCodeGLSL appena impostato
    QString fsSource = createImplicitFragmentShader(*m_obj);

    QShaderBaker baker;
    baker.setSourceString(fsSource.toUtf8(), QShader::FragmentStage);
    baker.setGeneratedShaderVariants({QShader::StandardShader});
    baker.setGeneratedShaders({ {QShader::SpirvShader, QShaderVersion(100)} });

    QShader shader = baker.bake();
    if (!shader.isValid()) {
        m_lastCompilationError = "FRAGMENT (script): " + baker.errorMessage();
        m_obj->engine->setScriptCodeGLSL(oldScript);   // rollback
        m_obj->engine->setScriptMode(oldScriptMode);
        return false;
    }

    // Le superfici da script usano GLSL grezzo (non un campo algebrico x,y,z che il
    // parser CPU possa valutare): la rilevazione "campo a prodotto" non si applica.
    // Azzeriamo il flag cosi' non resta stantio da un preset "Chain" caricato prima
    // (l'autore dello script e' responsabile della propria trasparenza).
    m_obj->implicitIllConditioned = false;
    rebuildShader();
    return true;
}


// ==========================================================
// RISORSE QRHI IMPLICIT (RAY MARCHING)
// ==========================================================

QRhiGraphicsPipeline *GLWidget::implicitPipelineFor(SurfaceObject &o, bool transparent)
{
    if (!transparent || !o.pipelineImplicit) return o.pipelineImplicit;
    if (o.pipelineImplicitSeeThrough && o.seeThroughGen == o.implicitPipelineGen)
        return o.pipelineImplicitSeeThrough;
    if (o.pipelineImplicitSeeThrough) {
        delete o.pipelineImplicitSeeThrough;
        o.pipelineImplicitSeeThrough = nullptr;
    }
    // Stessi shader e stato della pipeline di sempre, tranne la profondita':
    // la si confronta con gli opachi ma non la si scrive, cosi' un trasparente
    // disegnato dopo si vede anche dietro la prima faccia di questo.
    QRhiGraphicsPipeline *p = newImplicitNoDepthWritePipeline(o, o.implicitVs, o.implicitFs);
    if (!p) return o.pipelineImplicit;   // meglio la profondita' scritta che niente
    o.pipelineImplicitSeeThrough = p;
    o.seeThroughGen = o.implicitPipelineGen;
    return p;
}

QRhiGraphicsPipeline *GLWidget::newImplicitNoDepthWritePipeline(SurfaceObject &o, const QShader &vs, const QShader &fs)
{
    QRhiGraphicsPipeline *p = rhi()->newGraphicsPipeline();
    p->setTopology(QRhiGraphicsPipeline::Triangles);
    QRhiVertexInputLayout inputLayout;
    inputLayout.setBindings({ { sizeof(Vertex) } });
    inputLayout.setAttributes({
        { 0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, position) },
        { 0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, normal) },
        { 0, 2, QRhiVertexInputAttribute::Float2, offsetof(Vertex, texCoord) }
    });
    p->setVertexInputLayout(inputLayout);
    p->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
    p->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
    p->setSampleCount(renderTarget()->sampleCount());
    p->setDepthTest(true);
    p->setDepthWrite(false);
    p->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    p->setCullMode(QRhiGraphicsPipeline::None);
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    p->setTargetBlends({ blend });
    p->setShaderResourceBindings(o.bindings);
    if (!p->create()) {
        delete p;
        return nullptr;
    }
    return p;
}

bool GLWidget::implicitSplitPipelines(SurfaceObject &o, QRhiGraphicsPipeline *&front, QRhiGraphicsPipeline *&rest)
{
    if (!o.pipelineImplicit) return false;
    if (!(o.pipelineSplitFront && o.pipelineSplitRest && o.splitGen == o.implicitPipelineGen)) {
        delete o.pipelineSplitFront;
        o.pipelineSplitFront = nullptr;
        delete o.pipelineSplitRest;
        o.pipelineSplitRest = nullptr;
        // Le due parti dallo stesso template, con RM_SPLIT_PASS 1 e 2.
        const QShader fs1 = bakeShader(createImplicitFragmentShader(o, 1).toUtf8(), QShader::FragmentStage);
        const QShader fs2 = bakeShader(createImplicitFragmentShader(o, 2).toUtf8(), QShader::FragmentStage);
        if (!fs1.isValid() || !fs2.isValid()) return false;
        o.pipelineSplitFront = newImplicitNoDepthWritePipeline(o, o.implicitVs, fs1);
        o.pipelineSplitRest = newImplicitNoDepthWritePipeline(o, o.implicitVs, fs2);
        if (!o.pipelineSplitFront || !o.pipelineSplitRest) {
            delete o.pipelineSplitFront;
            o.pipelineSplitFront = nullptr;
            delete o.pipelineSplitRest;
            o.pipelineSplitRest = nullptr;
            return false;
        }
        o.splitGen = o.implicitPipelineGen;
    }
    front = o.pipelineSplitFront;
    rest = o.pipelineSplitRest;
    return true;
}

bool GLWidget::sceneHasOpaqueBesides(const SurfaceObject &o) const
{
    for (const auto &obj : m_objects) {
        if (obj.get() == &o || !isOnStage(*obj)) continue;
        if (obj->engineMode == ModeImplicit) {
            if ((obj->implicitIllConditioned ? 1.0f : obj->alpha) >= 0.999f) return true;
        } else if (obj->alpha >= 0.99f || (obj->engine && obj->engine->getMeshParts().size() > 1)) {
            return true;
        }
    }
    return false;
}

void GLWidget::buildImplicitPipeline(SurfaceObject &o)
{
    if (o.pipelineImplicit) {
        delete o.pipelineImplicit;
        o.pipelineImplicit = nullptr;
    }

    // 1. Assicuriamoci che il VBO dello schermo intero esista (sfruttiamo quello del background!)
    if (!m_bgVbo) {
        initBackgroundShader();
    }

    o.pipelineImplicit = rhi()->newGraphicsPipeline();
    o.pipelineImplicit->setTopology(QRhiGraphicsPipeline::Triangles);

    // 2. Diciamo alla GPU come leggere i vertici del quad
    QRhiVertexInputLayout inputLayout;
    inputLayout.setBindings({ { sizeof(Vertex) } });
    inputLayout.setAttributes({
        { 0, 0, QRhiVertexInputAttribute::Float3, offsetof(Vertex, position) },
        { 0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, normal) },
        { 0, 2, QRhiVertexInputAttribute::Float2, offsetof(Vertex, texCoord) }
    });
    o.pipelineImplicit->setVertexInputLayout(inputLayout);

    // 3. VERTEX SHADER (Adattato da raymarch.vert per QRhi)
    QString vsSource = "#version 450\n"
                       "layout(location=0) in vec3 position;\n"
                       "layout(location=1) in vec4 normal;\n"
                       "layout(location=2) in vec2 texCoord;\n"
                       "layout(location=0) out vec2 fragCoord;\n"
                       "void main() {\n"
                       "  // Passiamo le coordinate al Fragment Shader (da 0 a 1)\n"
                       "  fragCoord = texCoord;\n"
                       "  // Disegniamo il quadrato che copre tutto lo schermo\n"
                       "  gl_Position = vec4(position.xy, 0.999, 1.0);\n"
                       "}\n";

    // 4. FRAGMENT SHADER: Generiamo lo shader di Ray Marching con l'equazione corrente!
   QString fsSource = createImplicitFragmentShader(o);

    QShader vs = bakeShader(vsSource.toUtf8(), QShader::VertexStage);
    QShader fs = bakeShader(fsSource.toUtf8(), QShader::FragmentStage);

    if (!vs.isValid() || !fs.isValid()) {
        m_lastCompilationError = "Implicit pipeline: invalid shader stage.";
        delete o.pipelineImplicit;
        o.pipelineImplicit = nullptr;
        return;
    }

    o.pipelineImplicit->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
    o.implicitVs = vs;
    o.implicitFs = fs;
    ++o.implicitPipelineGen;   // la variante trasparente e' di una pipeline che non c'e' piu'
    o.pipelineImplicit->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());

    o.pipelineImplicit->setSampleCount(renderTarget()->sampleCount());

    // La profondita' la calcola lo shader (writeHitDepth, il punto colpito) e
    // la pipeline la confronta e la scrive come per le mesh: gli oggetti di una
    // scena si coprono per distanza, non per ordine di disegno. Lo sfondo non
    // scrive profondita', quindi con un oggetto solo il test passa sempre.
    o.pipelineImplicit->setDepthTest(true);
    o.pipelineImplicit->setDepthWrite(true);
    o.pipelineImplicit->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    o.pipelineImplicit->setCullMode(QRhiGraphicsPipeline::None);

    // --- TRASPARENZA ---
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    o.pipelineImplicit->setTargetBlends({ blend });

    // 5. Usiamo temporaneamente i bindings standard (che contengono il tuo UBO con la telecamera)
    o.pipelineImplicit->setShaderResourceBindings(o.bindings);

    if (!o.pipelineImplicit->create()) {
        m_lastCompilationError = "Implicit pipeline: create() failed.";
        delete o.pipelineImplicit;
        o.pipelineImplicit = nullptr;
        return;
    }
}


// ==========================================================
// IMPLICIT EQUATIONS STATE
// ==========================================================

QString GLWidget::createImplicitFragmentShader(SurfaceObject &o, int splitPass)
{
    const QString &activeEqF = o.implicitUsesCrossSection ? o.eqCrossSectionF : o.eqImplicitF;
    QString safeEqF = GlslTranslator::translateEquation(activeEqF);

    // Per garantire la compatibilità con script stile Shadertoy:
    safeEqF.replace(QRegularExpression("\\biTime\\b"), "t");

    // Fallback di sicurezza se la stringa e' vuota: un campo COSTANTE POSITIVO,
    // che il marcher non interseca mai -> scena vuota.
    // Era "x*x + y*y + z*z - 1.0", cioe' una SFERA: "niente" diventava una
    // superficie che nessuno aveva chiesto. In Cross Section si vedeva bene,
    // perche' quella sfera passa anche da %CROSS_SECTION_P% e veniva mostrata
    // come sezione ruotata in 4D -- una forma irriconoscibile comparsa dal
    // nulla. Il fallback deve essere NEUTRO: se non c'e' equazione non c'e'
    // superficie. Stesso valore che resetScene usa per la scena vuota
    // (MainWindow::kEmptyImplicitField), tenuto in sincrono a mano perche'
    // GLWidget non include mainwindow.h.
    if (safeEqF.trimmed().isEmpty()) safeEqF = "1.0";

    QString templateSource = loadShaderSource(":/shaders/raymarch_template.txt");
    templateSource.remove(QRegularExpression("^\\s*#version\\s+450\\s*\n?"));

    // MAX_FACES del ramo trasparente (raymarch_template.txt): ogni faccia costa 3
    // marchNextLayer (loop di marcia completi) per pixel. Su Android (GPU Adreno) a 8
    // facce, con un campo SDF pesante e alpha<1, il frame supera il timeout di rendering
    // -> GPU fault -> l'app viene terminata (verificato su Galaxy Tab S9 con N-Tours
    // trasparente). Riduciamo a 3 SOLO su mobile: la trasparenza resta (entrata+uscita+
    // un secondo guscio per le concavita'), ma il costo cala ~60%. Desktop invariato (8).
    // RETE DI SICUREZZA TRASPARENZA — MOBILE (desktop INVARIATO).
    // Il ramo trasparente costa MAX_FACES x 3 chiamate a marchNextLayer per pixel, e
    // ogni marchNextLayer e' un loop fino a MAX_LAYER_STEPS con 4 map() a passo. Su
    // mobile (anche superfici fisse RM trasparenti) questo supera il timeout GPU su
    // pannelli ad alta risoluzione (es. Galaxy Tab S9 Adreno) -> fault -> app killed.
    // Riduciamo ENTRAMBI i moltiplicatori; il ramo OPACO (una sola marchField, cappata
    // a u_raySteps) resta a piena qualita'. Android e' il caso peggiore osservato
    // (schermo grande + watchdog severo) -> piu' aggressivo; iOS un gradino sopra.
    // Desktop usa i valori pieni (8 facce, 2000 passi).
#if defined(Q_OS_ANDROID)
    templateSource.replace("%MAX_FACES%", "4");          // Android: 4 facce (era 8)
    templateSource.replace("%MAX_LAYER_STEPS%", "600");  // Android: tetto passi/strato (era 2000)
    templateSource.replace("%BISECT_ITERS%", "24");      // Android: bisezione piena
#elif defined(Q_OS_IOS)
    templateSource.replace("%MAX_FACES%", "4");           // iOS: 4 facce (era 8)
    // iOS: tetto passi/strato a 2000 (TEST). Ridurlo a 1000 NON ha eliminato il
    // glitch residuo in casi estremi su iPhone (non iPad), quindi quel tetto non
    // era il collo di bottiglia: i raggi del caso estremo escono prima di 1000.
    // Riportato a 2000 per isolare la vera causa altrove (probabilmente MAX_FACES
    // o il costo del campo map() con texture 3D + animazione insieme).
    templateSource.replace("%MAX_LAYER_STEPS%", "2000");
    templateSource.replace("%BISECT_ITERS%", "24");       // iOS: bisezione invariata
#else
    templateSource.replace("%MAX_FACES%", "8");
    templateSource.replace("%MAX_LAYER_STEPS%", "2000");
    templateSource.replace("%BISECT_ITERS%", "24");
#endif
    // Tetto del ciclo dei Ray Steps (marchField): il ciclo esce a u_raySteps,
    // e questo e' solo il massimo che il campo Steps accetta. Era 1000 fisso:
    // oltre, il valore scritto non avrebbe cambiato nulla.
    templateSource.replace("%MAX_RAY_STEPS%", QString::number(kRayStepsMax));
    // Profondita' del punto colpito (writeHitDepth): l'intervallo dell'NDC del
    // backend, lo stesso di u_mvpMatrix (che contiene clipSpaceCorrMatrix).
    templateSource.replace("%CLIP_Z_ZERO_TO_ONE%", rhi() && !rhi()->isClipDepthZeroToOne() ? "0" : "1");
    // Il centro delle due palle della carta ortogonale di S3 (ramo SPHERICAL),
    // lo stesso valore di surface.vert e del reticolo.
    templateSource.replace(QStringLiteral("%S3_CHART_BALL_CENTRE%"), QString::number(kS3ChartBallCentre, 'f', 6));
    templateSource.replace(QStringLiteral("%S3_DEPTH_CODE%"), sphericalDepthShaderCode());

    // safePow (pow sicura per basi negative) vive in common.glsl, iniettato qui sotto.
    QString commonCode = loadShaderSource(":/shaders/common.glsl");

    // Libreria solver (solveKerrR, kerr*SDF, ...): serve agli script ray marching
    // che usano la direttiva Inner:= (es. ergosfera di Kerr). Le sue funzioni sono
    // self-contained (prendono M/a come parametri, non leggono ubuf), quindi
    // possono precedere la dichiarazione dell'UBO nel template senza problemi.
    QString implicitLib = loadShaderSource(":/shaders/implicit.glsl");

    // Il disegno diviso del ray marching trasparente (splitPass 1 o 2) e' una
    // variante dietro #define: senza, lo shader e' quello di sempre.
    // splitPass 3 = la variante del depth peeling (PEEL): le due parti in strati diversi.
    const QString splitDefine = splitPass == 3 ? QStringLiteral("#define PEEL\n#define RM_SPLIT_PASS 2\n")
                              : splitPass > 0 ? QStringLiteral("#define RM_SPLIT_PASS %1\n").arg(splitPass)
                                              : QString();
    // Scena in H3: il raggio e la luce di H3 (raymarch_template.txt, ramo
    // HYPERBOLIC), con la posa delle mesh (hyperbolicObjectMatrices). In S3 lo
    // stesso (ramo SPHERICAL, sphericalObjectMatrices).
    const QString curvedDefine = hyperbolicObject(o) ? QStringLiteral("#define HYPERBOLIC\n")
                               : sphericalObject(o) ? QStringLiteral("#define SPHERICAL\n")
                                                    : QString();
    QString finalSource = "#version 450\n" + splitDefine + curvedDefine + "\n" + commonCode + "\n"
                          + panoramaShaderCode() + halfSpaceShaderCode() + implicitLib + "\n" + templateSource;

    // Variabili iniettate, condivise tra superficie esterna e interna.
    QString injectedVars = "    float t = ubuf.u_time;\n"
                           "    float iTime = ubuf.u_time;\n"
                           "    float A = ubuf.u_mathParams.x;\n"
                           "    float B = ubuf.u_mathParams.y;\n"
                           "    float C = ubuf.u_mathParams.z;\n"
                           "    float s = ubuf.u_mathParams.w;\n"
                           "    float S = ubuf.u_mathParams.w;\n"
                           "    float D = ubuf.u_mathParams2.x;\n"
                           "    float E = ubuf.u_mathParams2.y;\n"
                           "    float F = ubuf.u_mathParams2.z;\n"
                           "    float x = pos.x; float y = pos.y; float z = pos.z;\n";

    // Default: nessuna seconda superficie. Lo stub ritorna 1e9 (mai colpito) e
    // il flag resta false, così il main() segue il cammino storico opaco.
    o.raymarchHasInner = false;
    QString innerExpr = "1e9";

    // --- INIZIO NUOVA LOGICA SCRIPT MULTI-RIGA ---
    if (o.engine->isScriptModeActive()) {
        QString customCode = o.engine->getScriptCodeGLSL();

        // --- DIRETTIVA //INNER: (seconda superficie opaca interna) ---
        // Espressione SDF del campo interno; il resto dello script è la
        // superficie esterna. È una DIRETTIVA-COMMENTO (inizia con //): cruciale
        // perché il filtro direttive di mainwindow SCARTA ogni riga con ":=",
        // quindi una "Inner:=" sparirebbe prima di arrivare qui. Con "//INNER:"
        // (niente :=) la riga sopravvive intatta nel glslCode e la estraiamo noi.
        // ANCORATA A INIZIO RIGA (^ + MultilineOption).
        QRegularExpression innerRe("^[ \\t]*//[ \\t]*INNER[ \\t]*:[ \\t]*([^\\n;]+);?",
                                   QRegularExpression::CaseInsensitiveOption
                                   | QRegularExpression::MultilineOption);
        QRegularExpressionMatch innerMatch = innerRe.match(customCode);
        if (innerMatch.hasMatch()) {
            innerExpr = innerMatch.captured(1).trimmed();
            customCode.remove(innerMatch.capturedStart(), innerMatch.capturedLength());
            o.raymarchHasInner = true;
        }

        // Creiamo una funzione indipendente con il codice custom (esterna).
        //
        // ALIAS 'p' = PUNTO 3D. Gli script ray marching esistenti usano 'p' per il
        // punto (length(p), p*scale, ...): era il NOME DEL PARAMETRO di questa
        // funzione, "float getCustomImplicit(vec3 p)", finche' il sotto-tab Cross
        // Section non l'ha rinominato in 'pos' per liberare 'p' come quarta
        // variabile scalare. Il rename ha lasciato gli script senza 'p':
        // "'p' : undeclared identifier", lo shader NON compila, resta in piedi
        // quello precedente e la superficie SPARISCE senza alcun errore visibile
        // (regressione su Blistered Gyroid, Breathing Sphere e ogni altro record
        // RM da script che nomina 'p').
        //
        // L'alias vive SOLO qui dentro, dove 'p' ha sempre significato "punto 3D".
        // Non collide con la 'p' scalare del Cross Section, che e' una locale di
        // rawField(): funzioni diverse, scope diversi.
        QString newFunction = "float getCustomImplicit(vec3 pos) {\n"
                              "    vec3 p = pos;\n" + injectedVars + customCode + "\n}\n\n";

        // 1. Dichiariamo la nostra funzione custom ESATTAMENTE prima di rawField,
        // che e' dove vive %IMPLICIT_EQ%. L'ancora era "float map(vec3 pos) {" finche'
        // il placeholder stava in map(); ora rawField() e' stata estratta SOPRA map()
        // (serve a map() per campionare il gradiente del campo nel guscio, e GLSL non
        // ammette ricorsione). Ancorarsi ancora a map() metterebbe la definizione DOPO
        // il suo uso -> "getCustomImplicit : no matching function", shader non compilato.
        finalSource.replace("float rawField(vec3 pos) {", newFunction + "float rawField(vec3 pos) {");

        // 2. Sostituiamo il placeholder in rawField() delegando il calcolo alla nostra funzione
        finalSource.replace("%IMPLICIT_EQ%", "getCustomImplicit(pos)");

    } else {
        // Modalità classica: UI LineEdit (Singola Riga)
        finalSource.replace("%IMPLICIT_EQ%", safeEqF);
    }
    // --- FINE NUOVA LOGICA ---

    // Iniettiamo l'espressione del campo interno (o lo stub 1e9). Le variabili
    // x,y,z,A,B,... sono già dichiarate nel corpo di mapInner() nel template.
    finalSource.replace("%INNER_MAP%", innerExpr);

    // 4a variabile (x,y,z,p) del sotto-tab Cross Section: dichiarata SOLO
    // quando l'equazione attiva e' quella a 4 variabili, cosi' il tab 3D non
    // vede mai 'p' nello scope (equazione a 3 variabili, come da contratto).
    //
    // ROTAZIONI 4D. La telecamera vive SEMPRE nel piano p=0 del riferimento
    // MONDO: ogni punto che il ray marcher visita e' (x, y, z, 0). La superficie
    // ha un suo riferimento (O, x', y', z', p'), inizialmente coincidente con
    // quello della camera; ruotarla in 4D significa che il piano di sezione,
    // LETTO NEL RIFERIMENTO DELLA SUPERFICIE, non e' piu' p'=0 ma un piano
    // obliquo -- ed e' per questo che la sezione cambia forma.
    //
    // Quindi qui si applica la rotazione INVERSA: si porta il punto del mondo
    // dentro il riferimento della superficie, e la si valuta li'. E' l'opposto
    // del ramo parametrico (surface.vert ~222), dove la superficie e' GENERATA
    // in 4D e i suoi punti si trasformano in avanti; la stessa rotazione, letta
    // dal lato opposto. Con omega=phi=psi=0 le due terne coincidono e p' resta
    // 0: il comportamento storico e' esattamente il caso particolare.
    //
    // L'inversa di R = RzW(psi)*RyW(phi)*RxW(omega) (l'ordine in cui il vertex
    // shader le applica al punto) e' RxW(-omega)*RyW(-phi)*RzW(-psi): ordine
    // rovesciato e angoli negati. Le matrici sono ortogonali, quindi l'inversa
    // e' anche la trasposta -- verificato numericamente.
    //
    // TRASLAZIONE LUNGO p (la quota del piano di sezione). Il punto che il
    // marcher visita e' (x, y, z, p0), dove p0 NON e' piu' fisso a 0 ma la
    // quarta coordinata dell'osservatore -- quella che i tasti P+/P- del dock 4D
    // muovono (ObsMovePPos/Neg -> m_observerPos.w, gia' caricata nell'UBO).
    //
    // E' la traslazione che da' senso alla feature: ruotando si cambia
    // l'INCLINAZIONE del piano di sezione, spostando p si cambia la sua QUOTA,
    // cioe' si scorre l'ipersuperficie da un capo all'altro vedendo la sezione
    // trasformarsi. Senza, si vede sempre e solo la fetta centrale.
    //
    // La traslazione si applica PRIMA della rotazione inversa: p0 e' misurato
    // nel riferimento MONDO (e' dove sta l'osservatore), e va portato dentro il
    // riferimento della superficie insieme a x, y, z.
    //
    // x, y, z dell'osservatore NON entrano qui: in 3D la posizione della
    // telecamera e' gia' governata dalla matrice di vista (m_cameraPos, il
    // rayPos del marcher), e sommarli una seconda volta sposterebbe la scena due
    // volte. La quarta coordinata e' l'unica che la matrice di vista non
    // rappresenta, ed e' l'unica che serve qui.
    //
    // La rotazione resta attorno all'ORIGINE: le due terne condividono O.
    static const QString kCrossSectionRot = QStringLiteral(
        "    vec4 q4 = vec4(pos, ubuf.u_dummyZero.z);\n"
        "    {\n"
        "        float co, si;\n"
        "        co = cos(-ubuf.u_psi);   si = sin(-ubuf.u_psi);\n"
        "        q4 = vec4(q4.x, q4.y, q4.z*co + q4.w*si, -q4.z*si + q4.w*co);\n"
        "        co = cos(-ubuf.u_phi);   si = sin(-ubuf.u_phi);\n"
        "        q4 = vec4(q4.x, q4.y*co + q4.w*si, q4.z, -q4.y*si + q4.w*co);\n"
        "        co = cos(-ubuf.u_omega); si = sin(-ubuf.u_omega);\n"
        "        q4 = vec4(q4.x*co + q4.w*si, q4.y, q4.z, -q4.x*si + q4.w*co);\n"
        "    }\n"
        "    x = q4.x; y = q4.y; z = q4.z;\n"
        "    float p = q4.w;\n");
    // IN UNA SCENA S3 TAGLIA LA SFERA: S3 sta in R4, e la sezione e'
    // l'ipersuperficie F = 0 intersecata con la sfera UNITARIA, non con
    // l'iperpiano p = p0. Il centro dell'oggetto e' il polo (0, 0, 0, 1). La
    // quota p0 (P+/P-) sposta la forma lungo p, come in R3; le rotazioni 4D sono
    // spente (selectedRotates4D).
    // LA GRANDEZZA (2026-12-19). In S3 non ci sono similitudini: la sezione, cosi'
    // com'e', e' grande come lo spazio (il toro di Clifford sta fra pi/4 e 3 pi/4
    // dal centro). Il prototipo del 15 dicembre scalava la forma 4D contro la
    // sfera: cambiava la sezione, non la grandezza, e fu tolto. Qui la Scale e' la
    // trasformazione CONFORME di S3 che tiene fermi il polo e il suo antipodo:
    //   tan(angolo sulla sezione / 2) = tan(distanza dal centro / 2) / lambda,
    // cioe' un'omotetia della proiezione stereografica dall'antipodo. Gli angoli
    // restano, le sfere restano sfere, e la sezione si fa piccola quanto si vuole.
    // lambda = sigma / 2 (sigma = raggi per unita' del modello, in u_dummyZero.w):
    // per un oggetto piccolo il punto del modello E' la stereografica del punto
    // della sezione, con l'equatore (p = 0) a distanza 1 dal centro, dove una
    // unita' dell'equazione vale una del modello. A lambda = 1 (scala = due raggi
    // di curvatura) e' la sezione vera, ed e' la piu' grande: oltre non cresce.
    // Il taglio attorno all'antipodo lo fanno i limiti (sphericalSectionLimit).
    // Il campo resta una funzione di pos (il logaritmo nel centro dell'oggetto,
    // s3RayAt): marcia, normali, guscio, volume e sonda degli urti non cambiano.
    static const QString kCrossSectionS3 = QStringLiteral(
        "    float s3k = ubuf.u_dummyZero.w;\n"
        "    float s3len = length(pos);\n"
        "    float s3a = sin(0.5 * s3k * s3len);\n"
        "    float s3b = min(0.5 * s3k, 1.0) * cos(0.5 * s3k * s3len);\n"
        "    float s3n = s3a * s3a + s3b * s3b;\n"
        "    vec4 q4 = vec4(pos * ((s3len > 1.0e-6) ? 2.0 * s3a * s3b / (s3n * s3len) : s3k / min(0.5 * s3k, 1.0)),\n"
        "                   (s3b * s3b - s3a * s3a) / s3n);\n"
        "    q4.w += ubuf.u_dummyZero.z;\n"
        "    x = q4.x; y = q4.y; z = q4.z;\n"
        "    float p = q4.w;\n");
    finalSource.replace("%CROSS_SECTION_P%",
                        !o.implicitUsesCrossSection ? QString()
                        : sphericalObject(o)        ? kCrossSectionS3
                                                    : kCrossSectionRot);

    if (o.textureEnabled) {
        QString texCodeRemapped = o.textureCode;
        texCodeRemapped.replace("ubuf.u_time", "ubuf.u_dummyZero.x");
        // COSTANTI A..F/S anche nel COLORE. Il template le dichiara come LOCALI
        // di map() (~31) e mapInner() (~75), ma questo codice finisce in
        // shadeSurface(), un'altra funzione: da li' non erano visibili e uno
        // script colore che citava 'A' NON COMPILAVA ("'A' : undeclared
        // identifier"), lasciando in piedi lo shader precedente. Il
        // DISPLACEMENT non aveva il problema perche' viene iniettato dentro
        // map(), dove le locali ci sono gia' -- l'asimmetria fra i due campi
        // del modulo texture RM era solo un effetto del punto di iniezione.
        // Si dichiarano QUI, nello scope del wrapper, come si fa gia' per t e
        // iTime: nessun simbolo globale, nessuna #define, e uno script che
        // dichiarasse una propria 'float A' la ombreggerebbe in uno scope
        // interno senza conflitto (oggi quello script non compila affatto).
        QString texWrap = "{\n  float t = ubuf.u_dummyZero.x;\n  float iTime = ubuf.u_dummyZero.x;\n"
                          "  float A = ubuf.u_mathParams.x;\n"
                          "  float B = ubuf.u_mathParams.y;\n"
                          "  float C = ubuf.u_mathParams.z;\n"
                          "  float S = ubuf.u_mathParams.w;\n"
                          "  float s = ubuf.u_mathParams.w;\n"
                          "  float D = ubuf.u_mathParams2.x;\n"
                          "  float E = ubuf.u_mathParams2.y;\n"
                          "  float F = ubuf.u_mathParams2.z;\n"
                          + texCodeRemapped + "\n}\n";
        finalSource.replace("%TEXTURE_CODE%", texWrap);

        // Il displacement appartiene al MODULO TEXTURE: il suo 't' deve leggere
        // l'orologio texture (dummyZero.x), non quello geometria (u_time del map()).
        // Lo avvolgiamo in uno scope che fa SHADOW del 't' esterno, come il colore
        // texture qui sopra. Senza questo, un 't' nudo nel displacement leggeva il
        // 'float t = ubuf.u_time' del template (orologio geometria), creando
        // l'interazione incrociata col dock Equations. Il blocco { } ridichiara
        // solo 't'/'iTime' (shadow): d_surf, pModel, p restano quelli esterni e
        // le assegnazioni del displacement (d_surf -= ...) li modificano davvero.
        QString dispRemapped = o.displacementCode;
        dispRemapped.replace("ubuf.u_time", "ubuf.u_dummyZero.x");   // STESSO orologio della texture
        QString dispWrap = "{\n  float t = ubuf.u_dummyZero.x;\n  float iTime = ubuf.u_dummyZero.x;\n"
                           + dispRemapped + "\n}\n";
        finalSource.replace("%DISPLACEMENT_CODE%", dispWrap);
    } else {
        finalSource.replace("%TEXTURE_CODE%", "");
        finalSource.replace("%DISPLACEMENT_CODE%", "");
    }

    return finalSource;
}

// LE COSTANTI A..F e S DENTRO mainImage (ramo Shadertoy di sfondo e superficie).
// Negli altri rami lo script e' il corpo della funzione generata, che le
// dichiara come locali; qui invece lo script e' una funzione a parte
// (mainImage), chiamata dalla generata: le locali non le arrivano e una
// lettera citata dava "undeclared identifier". Intanto updateConstantsUIState
// contava la lettera come uso e sbloccava lo slider: rilevazione e compilazione
// non coincidevano (la texture Nebula, letti D/E/F da ubuf, aveva gli slider
// bloccati; nominandoli non compilava).
// Si fanno GLOBALI, una per riga ("float D;": il rinominatore per mesh le
// raccoglie come le altre globali dello script), assegnate in testa alla
// funzione generata. Una lettera che lo script dichiara gia' (con qualunque
// tipo o come struct, a qualunque livello: "vec2 F = fragCoord", "out vec4 O,
// vec2 C") o definisce come macro resta sua: non e' la costante, come per
// glslUsesConstant, e una globale omonima colliderebbe con la sua.
// La locale omonima che `helpers` dichiara va tolta (removeFrom), altrimenti
// l'assegnazione colpirebbe lei e non la globale.
static void addShadertoyConstantGlobals(const QString &code, QString &globals, QString &inits,
                                        QString &removeFrom)
{
    static const struct { const char *letter; const char *field; } kConsts[] = {
        {"A", "ubuf.u_mathParams.x"}, {"B", "ubuf.u_mathParams.y"}, {"C", "ubuf.u_mathParams.z"},
        {"S", "ubuf.u_mathParams.w"},
        {"D", "ubuf.u_mathParams2.x"}, {"E", "ubuf.u_mathParams2.y"}, {"F", "ubuf.u_mathParams2.z"},
    };
    for (const auto &k : kConsts) {
        const QString letter = QLatin1String(k.letter);
        const QRegularExpression reOwn(
            "\\b(?:float|int|uint|bool|[biu]?vec[234]|mat[234](?:x[234])?|sampler\\w*|void|struct)\\s+"
            + letter + "\\b|#\\s*define\\s+" + letter + "\\b");
        if (code.contains(reOwn)) continue;
        globals += "float " + letter + ";\n";
        inits += "    " + letter + " = " + QLatin1String(k.field) + ";\n";
        removeFrom.remove("    float " + letter + " = " + QLatin1String(k.field) + ";\n");
    }
}

QString GLWidget::createBackgroundFragmentShader(bool isTextureMode, const QString &customCode)
{
    QString fsSource;
    QString header = "#version 450\n";

    QString uboBlock = "layout(std140, binding=0) uniform SceneUBO {\n"
                       "    mat4 u_mvpMatrix; mat4 u_mvMatrix; mat4 u_mMatrix;\n"
                       "    vec4 u_dummyZero; vec4 u_observerPos; vec4 u_cameraPos4D; vec4 u_mathParams; vec4 u_mathParams2;\n"
                       "    vec3 color; float alpha;\n"
                       "    vec3 u_col1; float u_lightIntensity;\n"
                       "    vec3 u_col2; float u_zoom;\n"
                       "    vec2 u_center; float u_rotation; float u_omega;\n"
                       "    float u_phi; float u_psi; float u_time; int u_projMode;\n"
                       "    int u_lightingMode; int u_renderMode; int u_isFlat; int useTexture;\n"
                       "    int useSpecular; float u_min; float u_max; float v_min;\n"
                       "    float v_max; int u_hasExplicitW; float x_min; float x_max;\n"
                       "    float y_min; float y_max; float z_min; float z_max;\n"
                       "} ubuf;\n";

    // COORDINATA DI BASE DELLO SFONDO, unica per i rami che la usano: tutti
    // partivano da v_texCoord (posizione sullo SCHERMO), e questa funzione la
    // sostituisce con la DIREZIONE di vista quando lo sfondo e' solidale con la
    // scena. Zoom/pan/rotazione 2D si applicano DOPO, come sempre: agiscono
    // sull'immagine, che poi viene avvolta sul cielo.
    //
    // La matrice e' in u_mvpMatrix di questa copia dell'UBO (vedi render()): il
    // 3x3 porta il pixel (ndc.x, ndc.y, 1) alla direzione nel mondo, [3][3] e' la
    // modalita' (GLWidget::BgSkyMode) e [3][1] le proporzioni dell'immagine.
    //   FISSO    -- la posizione sullo schermo; [0][0] e' la larghezza del
    //               dominio sulla vista (1 per l'immagine, che si stira; per uno
    //               script le proporzioni della vista intera, vedi
    //               setFullViewAspect), centrata: l'altezza resta 0..1.
    // La forma decide solo come le DIREZIONI diventano coordinate d'immagine:
    //   SFERA    -- equirettangolare: longitudine su u, latitudine su v. Il
    //               formato dei panorami 360 (2:1); stirata ai poli.
    //   CILINDRO -- stessa longitudine su u; su v l'altezza su un cilindro di
    //               raggio 1 (tan della latitudine), scalata con le proporzioni
    //               dell'immagine: l'intera larghezza copre il giro (2 pi), quindi
    //               l'altezza vale 2 pi / (L/A) e l'immagine non si deforma.
    //               Aperto sopra e sotto: oltre la fascia il campionatore
    //               (Repeat) ripete l'immagine verso il punto di fuga.
    //   CUBO     -- la faccia e' l'asse dominante della direzione, e sulla faccia
    //               la proiezione e' piatta (gnomonica): nessuna deformazione. La
    //               stessa immagine su tutte e sei, DRITTA sulle quattro laterali
    //               (u segue la destra dello schermo guardando quella faccia, v
    //               l'alto). Sopra e sotto u resta +X e v segue il verso in cui
    //               l'alto dello schermo punta alzando/abbassando lo sguardo dal
    //               fronte: attraversato lo spigolo l'immagine continua come una
    //               piastrella, invece di ribaltarsi.
    //   PALLA DI POINCARE' -- il cielo di H3 visto da un osservatore p dentro
    //               la palla (u_mvpMatrix[0..2][3], vedi render()). Il bordo
    //               della palla e' l'infinito: guardando nella direzione d si
    //               vede il punto in cui la GEODETICA da p in direzione d tocca
    //               il bordo (bgBallUV). E' la traslazione di Moebius che porta
    //               0 in p applicata a d, p (+) d = (2(1+p.d) p + (1-|p|^2) d) /
    //               (1 + 2 p.d + |p|^2): il suo differenziale in 0 e' un multiplo
    //               dell'identita' (la palla e' conforme), quindi la retta da 0 in
    //               direzione d va nella geodetica da p nella STESSA direzione. Il
    //               denominatore e' positivo e il risultato sta sulla sfera
    //               unitaria: basta normalizzare il numeratore, che vicino al
    //               bordo evita il rapporto fra due numeri minuscoli. Sul punto
    //               la stessa equirettangolare della sfera; con p = 0 e' Sphere.
    // VERSO: il quad ha v_texCoord.y = 1 in ALTO (e' li' che l'immagine fissa
    // appare dritta), quindi l'alto dello schermo e l'alto del cielo (+Y del
    // mondo) si mappano entrambi su v = 1. Ricavato da cio' che si vede, non dal
    // backend: se lo sfondo fisso e' dritto, lo e' anche il cielo.
    // PANORAMA (GLWidget::panoramaView, il terzo posto di Projection sulle
    // implicite): il pixel diventa una longitudine e una latitudine, e la
    // direzione e' quella di panoramaEyeDir (panoramaShaderCode, la stessa dei
    // raggi del ray marching), girata con la rotazione della vista. La finestra
    // della sfera arriva in u_cameraPos4D (radianti per unita' NDC, spostamento
    // di una cattura; vedi render()); oltre i poli o il giro il colore di fondo.
    // Per questo panoramaShaderCode sta PRIMA di questa funzione in entrambi i
    // rami.
    // HYPERBOLIC_SKY (solo nelle scene H3): in ortogonale, la vista da
    // fuori, il cielo e' l'emisfero di fondo della palla di Poincare' (punto
    // della palla = pixel per la mezza altezza in [3][0], le proporzioni in
    // [3][2], piu' lo spostamento laterale in [0][3], [1][3]); il punto
    // all'infinito visto dal centro, quindi la sfera senza osservatore. Fuori
    // dalla palla si scarta (colore di fondo). Vedi render().
    const QString bgBaseUVFunc =
        "vec2 bgBallUV(vec3 _d) {\n"
        "    vec3 _p = vec3(ubuf.u_mvpMatrix[0][3], ubuf.u_mvpMatrix[1][3], ubuf.u_mvpMatrix[2][3]);\n"
        "    float _pd = dot(_p, _d);\n"
        "    vec3 _x = normalize(2.0 * (1.0 + _pd) * _p + (1.0 - dot(_p, _p)) * _d);\n"
        "    return vec2(atan(_x.x, -_x.z) * 0.15915494 + 0.5, asin(clamp(_x.y, -1.0, 1.0)) * 0.31830989 + 0.5);\n"
        "}\n"
        "vec2 bgBaseUV() {\n"
        "    float _mode = ubuf.u_mvpMatrix[3][3];\n"
        "    if (_mode < 0.5) {\n"
        "        vec2 _v = ((v_texCoord * 2.0 - 1.0) - vec2(ubuf.u_mvpMatrix[2][0], ubuf.u_mvpMatrix[2][1]))\n"
        "                  * vec2(ubuf.u_mvpMatrix[1][0], ubuf.u_mvpMatrix[1][1]) * 0.5 + 0.5;\n"
        "        return vec2((_v.x - 0.5) * ubuf.u_mvpMatrix[0][0] + 0.5, _v.y);\n"
        "    }\n"
        "    vec2 _ndc = v_texCoord * 2.0 - 1.0;\n"
        "#ifdef HYPERBOLIC_SKY\n"
        // Il semispazio: il pavimento sotto il pixel (render(), skyRay).
        "    if (ubuf.u_mvpMatrix[3][0] < 0.0) {\n"
        "        vec2 _e = vec2(_ndc.x * ubuf.u_mvpMatrix[3][2], _ndc.y) * -ubuf.u_mvpMatrix[3][0];\n"
        "        vec2 _uv = vec2(ubuf.u_mvpMatrix[0][3] + _e.x, -(ubuf.u_mvpMatrix[1][3] + _e.y) / ubuf.u_mvpMatrix[2][3]);\n"
        "        vec3 _x = normalize(mat3(ubuf.u_mvpMatrix) * halfSpaceBoundaryDirection(_uv));\n"
        "        return vec2(atan(_x.x, -_x.z) * 0.15915494 + 0.5, asin(clamp(_x.y, -1.0, 1.0)) * 0.31830989 + 0.5);\n"
        "    }\n"
        "    if (ubuf.u_mvpMatrix[3][0] > 0.0) {\n"
        "        vec2 _k = vec2(_ndc.x * ubuf.u_mvpMatrix[3][2], _ndc.y) * ubuf.u_mvpMatrix[3][0]\n"
        "                + vec2(ubuf.u_mvpMatrix[0][3], ubuf.u_mvpMatrix[1][3]);\n"
        "        float _r2 = dot(_k, _k);\n"
        "        if (_r2 >= 1.0) discard;\n"
        "        vec3 _x = normalize(mat3(ubuf.u_mvpMatrix) * vec3(_k, -sqrt(1.0 - _r2)));\n"
        "        return vec2(atan(_x.x, -_x.z) * 0.15915494 + 0.5, asin(clamp(_x.y, -1.0, 1.0)) * 0.31830989 + 0.5);\n"
        "    }\n"
        "#endif\n"
        "    vec3 _d;\n"
        "    if (ubuf.u_cameraPos4D.x > 0.0) {\n"
        "        vec2 _a = (_ndc - ubuf.u_cameraPos4D.zw) * ubuf.u_cameraPos4D.xy;\n"
        "        if (panoramaOutside(_a)) discard;\n"
        "        _d = mat3(ubuf.u_mvpMatrix) * panoramaEyeDir(_a);\n"
        "    } else {\n"
        "        _d = normalize(mat3(ubuf.u_mvpMatrix) * vec3(_ndc, 1.0));\n"
        "    }\n"
        "    if (_mode > 3.5) return bgBallUV(_d);\n"
        "    if (_mode > 2.5) {\n"
        "        vec3 _a = abs(_d);\n"
        "        vec2 _f;\n"
        "        if (_a.z >= _a.x && _a.z >= _a.y) _f = vec2(_d.z < 0.0 ? _d.x : -_d.x, _d.y) / _a.z;\n"
        "        else if (_a.x >= _a.y)            _f = vec2(_d.x > 0.0 ? _d.z : -_d.z, _d.y) / _a.x;\n"
        "        else                              _f = vec2(_d.x, _d.y > 0.0 ? _d.z : -_d.z) / _a.y;\n"
        "        return _f * 0.5 + 0.5;\n"
        "    }\n"
        "    float _u = atan(_d.x, -_d.z) * 0.15915494 + 0.5;\n"
        "    if (_mode > 1.5) {\n"
        "        float _h = _d.y / max(length(_d.xz), 1e-4);\n"
        "        return vec2(_u, _h * ubuf.u_mvpMatrix[3][1] * 0.15915494 + 0.5);\n"
        "    }\n"
        "    return vec2(_u, asin(clamp(_d.y, -1.0, 1.0)) * 0.31830989 + 0.5);\n"
        "}\n";

    if (!customCode.isEmpty() && customCode.contains("#version")) {
        fsSource = customCode;
    }
    else if (isTextureMode) {
        fsSource = header +
                   "layout(binding=1) uniform sampler2D tex;\n"
                   + uboBlock +
                   "layout(location=0) in vec2 v_texCoord;\n"
                   "layout(location=0) out vec4 fragColor;\n"
                   + panoramaShaderCode() + halfSpaceShaderCode()
                   + bgBaseUVFunc +
                   "void main() {\n"
                   "  float rad = radians(ubuf.u_rotation);\n"
                   "  float c = cos(rad); float s = sin(rad);\n"
                   "  vec2 centered = bgBaseUV() - 0.5;\n"
                   "  vec2 rot = vec2(centered.x * c - centered.y * s, centered.x * s + centered.y * c) + 0.5;\n"
                   "  float scale = 1.0 / ubuf.u_zoom;\n"
                   "  vec2 shift = ubuf.u_center * 0.5;\n"
                   "  vec2 uv = (rot - 0.5) * scale + 0.5 + shift;\n"
                   "  fragColor = texture(tex, uv);\n"
                   "}\n";
    } else {
        QString commonCode = loadShaderSource(":/shaders/common.glsl");

        QString safeCode = customCode;
        safeCode.remove(QRegularExpression("#ifdef GL_ES[\\s\\S]*?#endif"));
        safeCode.remove(QRegularExpression("precision\\s+(highp|mediump|lowp)\\s+float\\s*;"));
        safeCode.remove(QRegularExpression("//SOUND_BEGIN.*?//SOUND_END", QRegularExpression::DotMatchesEverythingOption));

        // FIX: Rinominiamo gl_FragColor per non collidere con i parametri di Shadertoy!
        safeCode.replace("gl_FragColor", "out_FragColor");

        QString helpers = "    float _rad = radians(ubuf.u_rotation);\n"
                          "    float _c = cos(_rad); float _s = sin(_rad);\n"
                          "    vec2 _centered = in_uv - 0.5;\n"
                          "    vec2 _rot = vec2(_centered.x * _c - _centered.y * _s, _centered.x * _s + _centered.y * _c) + 0.5;\n"
                          "    float _scale = 1.0 / ubuf.u_zoom;\n"
                          "    vec2 _shift = ubuf.u_center * 0.5;\n"
                          "    vec2 uv = (_rot - 0.5) * _scale + 0.5 + _shift;\n"
                          "    bool u_isFlat = (ubuf.u_isFlat != 0);\n";

        if (!safeCode.contains(QRegularExpression("\\bfloat\\s+t\\b"))) helpers += "    float t = ubuf.u_time;\n";
        if (!safeCode.contains(QRegularExpression("\\bfloat\\s+A\\b"))) helpers += "    float A = ubuf.u_mathParams.x;\n";
        if (!safeCode.contains(QRegularExpression("\\bfloat\\s+B\\b"))) helpers += "    float B = ubuf.u_mathParams.y;\n";
        if (!safeCode.contains(QRegularExpression("\\bfloat\\s+C\\b"))) helpers += "    float C = ubuf.u_mathParams.z;\n";
        if (!safeCode.contains(QRegularExpression("\\bfloat\\s+S\\b"))) helpers += "    float S = ubuf.u_mathParams.w;\n";
        if (!safeCode.contains(QRegularExpression("\\bfloat\\s+s\\b"))) helpers += "    float s = ubuf.u_mathParams.w;\n";
        if (!safeCode.contains(QRegularExpression("\\bfloat\\s+D\\b"))) helpers += "    float D = ubuf.u_mathParams2.x;\n";
        if (!safeCode.contains(QRegularExpression("\\bfloat\\s+E\\b"))) helpers += "    float E = ubuf.u_mathParams2.y;\n";
        if (!safeCode.contains(QRegularExpression("\\bfloat\\s+F\\b"))) helpers += "    float F = ubuf.u_mathParams2.z;\n";
        if (!safeCode.contains(QRegularExpression("\\bvec3\\s+u_col1\\b"))) helpers += "    vec3 u_col1 = ubuf.u_col1;\n";
        if (!safeCode.contains(QRegularExpression("\\bvec3\\s+u_col2\\b"))) helpers += "    vec3 u_col2 = ubuf.u_col2;\n";

        QString dynamicBody;

        if (safeCode.contains("mainImage")) {
            // Molti shader Shadertoy ignorano il parametro 'fragCoord' di mainImage e
            // leggono direttamente gl_FragCoord (posizione del pixel sullo schermo).
            // gl_FragCoord scavalca la nostra trasformazione (zoom/pan/rotazione di
            // u_center/u_zoom/u_rotation), così la texture di SFONDO non rispondeva ai
            // comandi (a differenza della stessa texture su superficie, dove il fix
            // c'e' gia' in createFragmentShaderSource). Lo rimappiamo su una globale
            // _st_fragCoord impostata al fragCoord TRASFORMATO prima di mainImage.
            safeCode.replace(QRegularExpression("\\bgl_FragCoord\\b"), "_st_fragCoord");

            // FIX: Vere variabili globali invece di macro!
            QString stHelpers = "vec3 iResolution;\n"
                                "float iTime;\n"
                                "float iTimeDelta;\n"
                                "int iFrame;\n"
                                "vec4 iMouse;\n"
                                "vec4 iDate;\n"
                                "vec4 _st_fragCoord;\n"
                                "#define iChannel0 tex\n"
                                "#define iChannel1 tex\n"
                                "#define iChannel2 tex\n"
                                "#define iChannel3 tex\n";

            if (!safeCode.contains(QRegularExpression("\\bvec3\\s+u_col1\\b"))) stHelpers += "vec3 u_col1;\n";
            if (!safeCode.contains(QRegularExpression("\\bvec3\\s+u_col2\\b"))) stHelpers += "vec3 u_col2;\n";

            // Le inizializziamo dinamicamente all'interno della funzione
            QString initVars = "    iResolution = vec3(1024.0, 1024.0, 1.0);\n"
                               "    iTime = ubuf.u_time;\n"
                               "    iTimeDelta = 0.016;\n"
                               "    iFrame = int(ubuf.u_time * 60.0);\n"
                               "    iMouse = vec4(0.0);\n"
                               "    iDate = vec4(0.0);\n";

            if (!safeCode.contains(QRegularExpression("\\bvec3\\s+u_col1\\b"))) initVars += "    u_col1 = ubuf.u_col1;\n";
            if (!safeCode.contains(QRegularExpression("\\bvec3\\s+u_col2\\b"))) initVars += "    u_col2 = ubuf.u_col2;\n";

            // Le helpers locali ridichiarano u_col1/u_col2: rimuovile per non fare
            // shadowing delle globali assegnate in initVars (vedi stesso accorgimento
            // in createFragmentShaderSource), altrimenti gli slider colore non agiscono.
            QString stLocalHelpers = helpers;
            stLocalHelpers.remove("    vec3 u_col1 = ubuf.u_col1;\n");
            stLocalHelpers.remove("    vec3 u_col2 = ubuf.u_col2;\n");
            addShadertoyConstantGlobals(safeCode, stHelpers, initVars, stLocalHelpers);

            dynamicBody = stHelpers + safeCode + "\n"
                                                 "vec3 getCustomColor(vec2 in_uv) {\n"
                          + stLocalHelpers + initVars +
                          "    vec2 _st_coord = uv * iResolution.xy;\n"
                          "    _st_fragCoord = vec4(_st_coord, 0.0, 1.0);\n"
                          "    vec4 fragColor_out;\n"
                          "    mainImage(fragColor_out, _st_coord);\n"
                          "    return fragColor_out.rgb;\n"
                          "}\n"
                          "void main() {\n"
                          "  out_FragColor = vec4(getCustomColor(bgBaseUV()), ubuf.alpha);\n"
                          "}\n";
        }
        else if (safeCode.contains("void main()")) {
            QString extHelpers = "#define iResolution vec3(1.0, 1.0, 1.0)\n#define iTime ubuf.u_time\n";
            extHelpers += "#define A ubuf.u_mathParams.x\n#define B ubuf.u_mathParams.y\n#define C ubuf.u_mathParams.z\n#define S ubuf.u_mathParams.w\n";
            extHelpers += "#define D ubuf.u_mathParams2.x\n#define E ubuf.u_mathParams2.y\n#define F ubuf.u_mathParams2.z\n";
            if (!safeCode.contains(QRegularExpression("\\bvec3\\s+u_col1\\b"))) extHelpers += "#define u_col1 ubuf.u_col1\n";
            if (!safeCode.contains(QRegularExpression("\\bvec3\\s+u_col2\\b"))) extHelpers += "#define u_col2 ubuf.u_col2\n";
            dynamicBody = extHelpers + safeCode + "\n";
        }
        else if (safeCode.contains("getCustomColor")) {
            // Lo snippet definisce GIA' la propria getCustomColor(vec2 in_uv) — e' il
            // formato dei preset texture parametrica/superficie. Senza questo ramo
            // ricadeva nel fallback che lo ri-avvolgeva in un'altra getCustomColor,
            // producendo una funzione annidata (illegale in GLSL) -> "unexpected
            // LEFT_BRACE". Lo iniettiamo cosi' com'e' (come fa createFragmentShaderSource),
            // mappando iTime/u_col1/u_col2, e gli forniamo noi la void main() perche'
            // nel background non preesiste.
            QString extHelpers = "#define iResolution vec3(1.0, 1.0, 1.0)\n#define iTime ubuf.u_time\n";
            if (!safeCode.contains(QRegularExpression("\\bvec3\\s+u_col1\\b"))) extHelpers += "#define u_col1 ubuf.u_col1\n";
            if (!safeCode.contains(QRegularExpression("\\bvec3\\s+u_col2\\b"))) extHelpers += "#define u_col2 ubuf.u_col2\n";

            // TRASFORMAZIONE 2D anche qui. Iniettando lo script tale e quale la
            // funzione riceveva v_texCoord GREZZO: zoom, pan e rotazione del
            // mouse non toccavano la texture di SFONDO (caso "Animated
            // Gradient"). E' lo stesso difetto gia' corretto per la texture di
            // SUPERFICIE in buildTextureFunction, dove il rimedio e' identico:
            // si rinomina la funzione dell'utente e le si mette davanti un
            // wrapper col nome atteso, che trasforma le coordinate e la chiama.
            // Il corpo del codice utente non si tocca.
            //
            // Le due trappole di quel fix valgono anche qui: NON passare
            // `helpers` intero al wrapper (dichiara le locali u_col1/u_col2, che
            // in questo ramo sono #define -> "unexpected DOT"), e ordine
            // obbligato -- funzione utente PRIMA, wrapper dopo, perche' in GLSL
            // non c'e' hoisting.
            safeCode.replace(QRegularExpression("\\bgetCustomColor\\b"), "getCustomColor_user");

            const QString uvTransform =
                "    float _rad = radians(ubuf.u_rotation);\n"
                "    float _c = cos(_rad); float _s = sin(_rad);\n"
                "    vec2 _centered = in_uv - 0.5;\n"
                "    vec2 _rot = vec2(_centered.x * _c - _centered.y * _s, _centered.x * _s + _centered.y * _c) + 0.5;\n"
                "    float _scale = 1.0 / ubuf.u_zoom;\n"
                "    vec2 _shift = ubuf.u_center * 0.5;\n"
                "    vec2 uv = (_rot - 0.5) * _scale + 0.5 + _shift;\n";

            dynamicBody = extHelpers + safeCode + "\n"
                          "vec3 getCustomColor(vec2 in_uv) {\n"
                          + uvTransform +
                          "    return getCustomColor_user(uv);\n"
                          "}\n"
                          "void main() {\n"
                          "  out_FragColor = vec4(getCustomColor(bgBaseUV()), ubuf.alpha);\n"
                          "}\n";
        }
        else {
            if (!safeCode.contains("return")) {
                safeCode += "\n    return vec3(u, v, 0.2);\n";
            }
            dynamicBody = "vec3 getCustomColor(vec2 in_uv) {\n"
                          + helpers +
                          "    float u = uv.x;\n"
                          "    float v = uv.y;\n"
                          + safeCode + "\n"
                                       "}\n"
                                       "void main() {\n"
                                       "  out_FragColor = vec4(getCustomColor(bgBaseUV()), ubuf.alpha);\n"
                                       "}\n";
        }

        // OUTPUT GLOBALE RINOMINATO A "out_FragColor"
        // bgBaseUV subito dopo l'UBO (le serve ubuf) e prima del codice utente.
        // Il ramo con la "void main()" dell'utente non la chiama: quello script
        // legge v_texCoord da se', e resta fisso anche in modalita' solidale.
        fsSource = "#version 450\n"
                   "layout(location=0) in vec2 v_texCoord;\n"
                   "layout(location=0) out vec4 out_FragColor;\n"
                   "layout(binding=1) uniform sampler2D tex;\n"
                   + uboBlock + "\n" + panoramaShaderCode() + halfSpaceShaderCode() + bgBaseUVFunc + "\n" + commonCode + "\n" + dynamicBody;
    }
    // Scena H3: il cielo dell'ortogonale (bgBaseUV). Fuori da H3 lo
    // sfondo compila esattamente come prima.
    if (m_hyperbolic) fsSource.replace(QStringLiteral("#version 450"), QStringLiteral("#version 450\n#define HYPERBOLIC_SKY"));

    return fsSource;
}


// ==========================================================
// PRIVATE HELPER METHODS
// ==========================================================

// --- Geometry & Mesh Builders ---

void GLWidget::buildWireframeGeometry() {
    // Zero indici è legittimo quando l'engine non ha ancora vertici (reset/init/
    // flat-view): la mesh arriva subito dopo e il wireframe si rigenera. Nessun
    // warning: era una diagnostica residua di un vecchio bug, ormai solo rumore.
    m_obj->wireframeIndices = GeometryBuilder::buildWireframe(m_obj->engine.get(), m_obj->wfStepU, m_obj->wfStepV,
                                                         &m_obj->wireframeRanges,
                                                         m_obj->meshAppearanceUniform);
    m_obj->wireframeIndexCount = m_obj->wireframeIndices.size();
    m_obj->wireframeNeedsUpdate = true;
}

 // --- Shader Generation & Compilation ---

// La riga che accende il codice del bordo nel vertex (createVertexShaderSource)
// e che buildPipeline toglie per ricavarne il sorgente del compute dei lati
// coperti. Lo stesso testo nei due punti, a capo iniziale compreso: togliendo
// solo "#define HAS_BORDER\n" restava un a capo in piu', il compute risultava
// diverso da quello a bordo spento e si ricompilava a ogni accensione (con la
// sonda del bordo ripartita da capo).
static const QLatin1String kBorderDefineLine("\n#define HAS_BORDER\n");

QString GLWidget::createVertexShaderSource(SurfaceObject &o, const QString &xEq, const QString &yEq, const QString &zEq, const QString &wEq)
{
    // 1. Carica il template
    QString vertexTemplate = loadShaderSource(":/shaders/surface.vert");
    QString commonCode = loadShaderSource(":/shaders/common.glsl");
    // Libreria di solver per variabili implicite (Kerr, Kruskal, ...): la stessa
    // iniettata nel flusso geodetico. Resa disponibile anche alle superfici
    // PARAMETRICHE così i campi x/y/z possono chiamare kerrRadius/kerrEmbedZ ecc.
    // (es. imbuto equatoriale di Kerr come superficie di rivoluzione).
    QString implicitCode = loadShaderSource(":/shaders/implicit.glsl");

    // 2. RIMUOVE QUALSIASI INTESTAZIONE ESISTENTE
    QRegularExpression headerCleanup("^\\s*(#version|precision).*\n", QRegularExpression::MultilineOption);
    vertexTemplate.remove(headerCleanup);
    vertexTemplate.remove(QRegularExpression("^\\s*#ifdef GL_ES[\\s\\S]*?#endif", QRegularExpression::MultilineOption));

    QString header = "#version 450\n";

    // safePow (pow sicura per basi negative) è definita in common.glsl, iniettato qui
    // sotto prima del template: il traduttore riscrive pow(->safePow( nelle equazioni.
    QString source = header + "\n" + commonCode + "\n" + panoramaShaderCode() + implicitCode + "\n" + vertexTemplate;

    auto sanitizeEq = [](const QString &s) {
        // 1. Traduce potenze e costanti (pi, e)
        QString translated = GlslTranslator::translateEquation(s);

        // 2. Wrap di sicurezza finale (Niente più "replace" manuali del tempo!)
        if (translated.trimmed().isEmpty()) return QString("0.0");
        return "float(" + translated + ")";
    };

    // --- SOSTITUZIONE LOGICA ---
    // Mai sulla mesh custom (stessa guardia di IS_TUBE piu' sotto): li'
    // getRawPosition restituisce il vertice del buffer, e sostituirla con la
    // curva faceva sparire la superficie.
    if (drawsAsTube(o)) {
        // TUBO attorno alla curva C(u) = (X, Y, Z, P), sotto-tab Tubes: dalle
        // equazioni o da uno script (tubeCurveFunction). Qui getRawPosition
        // restituisce il solo punto della CURVA; il tubo lo costruisce il
        // template (emitTubeVertex, con IS_TUBE) nello spazio 3D finale, dopo
        // rotazioni 4D e proiezione, cosi' la sezione resta rotonda anche
        // quando la curva ruota in 4D. Una sola chiamata a tubeCurve nel
        // sorgente: gli shader parametrici enormi fanno cadere il compilatore
        // Mali.
        const QString tubeFunction =
            tubeCurveFunction(o.engine->tubeX(), o.engine->tubeY(), o.engine->tubeZ(), o.engine->tubeP(),
                              o.engine->tubeScriptBody()) +
            "vec4 getRawPosition(float u, float v, float w) {\n"
            "    return sanitizePos(tubeCurve(u, 0.0, 0.0));\n"
            "}";
        QRegularExpression regEx("vec4 getRawPosition\\(float u, float v, float w\\)\\s*\\{[\\s\\S]*?\\}");
        // Sostituzione per posizione, non con replace(regex, testo): il testo
        // della curva viene da uno script e un "\\1" li' sarebbe preso per un
        // rimando alla regex.
        const QRegularExpressionMatch rawMatch = regEx.match(source);
        if (rawMatch.hasMatch())
            source.replace(rawMatch.capturedStart(), rawMatch.capturedLength(), tubeFunction);
        source.replace("%X_EQ%", "0.0");
        source.replace("%Y_EQ%", "0.0");
        source.replace("%Z_EQ%", "0.0");
        source.replace("%W_EQ%", "0.0");

    } else if (o.engine->isScriptModeActive()) {
        QString customCode = o.engine->getScriptCodeGLSL();
        if (customCode.trimmed().isEmpty()) customCode = "return vec4(0.0, 0.0, 0.0, 0.0);";

        // Pulizia interi anche nello script custom
        QRegularExpression regInt("(?<=[^a-zA-Z0-9_.]|^)([0-9]+)(?=[^a-zA-Z0-9_.]|$)");
        customCode.replace(regInt, "\\1.0");

        QRegularExpression regEx("vec4 getRawPosition\\(float u, float v, float w\\)\\s*\\{[\\s\\S]*?\\}");

        // INIEZIONE VARIABILI DI SUPPORTO
        QString injectedVars = generateGlslHelperVars(customCode);

        QString newFunction = "vec4 getRawPosition(float u, float v, float w) {\n" +
                              injectedVars +
                              customCode +
                              "\n}";

        source.replace(regEx, newFunction);

        // Pulisci placeholder non usati
        source.replace("%X_EQ%", "0.0");
        source.replace("%Y_EQ%", "0.0");
        source.replace("%Z_EQ%", "0.0");
        source.replace("%W_EQ%", "0.0");

    } else {
        // Parametric Mode: Applica sanitizzazione a ogni equazione
        source.replace("%X_EQ%", sanitizeEq(xEq));
        source.replace("%Y_EQ%", sanitizeEq(yEq));
        source.replace("%Z_EQ%", sanitizeEq(zEq));
        source.replace("%W_EQ%", sanitizeEq(wEq));
    }

    // --- GESTIONE VINCOLI ---
    SurfaceEngine::ConstraintMode mode = o.engine->getConstraintMode();
    QString explicitEq = o.engine->getActiveExplicitEquation();
    if (explicitEq.trimmed().isEmpty()) explicitEq = "0.0";

    // Applica sanitize anche al vincolo
    QString explicitEqSafe = sanitizeEq(explicitEq);

    // PARAMETRI SOLO MAIUSCOLI (a e b minuscoli sotto rimangono perché sono le coordinate U,V della funzione)
    QString params = "float A=ubuf.u_mathParams.x; "
                     "float B=ubuf.u_mathParams.y; "
                     "float C=ubuf.u_mathParams.z; "
                     "float S=ubuf.u_mathParams.w; float s=S; "
                     "float D=ubuf.u_mathParams2.x; "
                     "float E=ubuf.u_mathParams2.y; "
                     "float F=ubuf.u_mathParams2.z; "
                     "float t=ubuf.u_time; ";

    QString explicitBody;
    if (mode == SurfaceEngine::ConstraintU) {
        explicitBody = params + "float v=a; float w=b; return (" + explicitEqSafe + ");";
    } else if (mode == SurfaceEngine::ConstraintV) {
        explicitBody = params + "float u=a; float w=b; return (" + explicitEqSafe + ");";
    } else {
        explicitBody = params + "float u=a; float v=b; return (" + explicitEqSafe + ");";
    }

    source.replace("%EXPLICIT_BODY%", explicitBody);
    source.replace("%CONSTRAINT_MODE%", QString::number((int)mode));

    if (o.isCustomMesh) {
        source.replace("#version 450", "#version 450\n#define CUSTOM_MESH\n");
    }

    // Bordo (Border Thickness > 0): il ramo che costruisce i tubi sui lati del
    // dominio (emitBorderVertex) esiste solo con HAS_BORDER, come il CUTOUT:
    // una superficie senza bordo compila lo shader di sempre. Sulla mesh
    // custom i vertici sono posizioni, non parametri: i punti dei lati li
    // legge dalla texture dei lati (borderSupported).
    if (drawsBorder(o)) {
        source.replace(QStringLiteral("#version 450"), QStringLiteral("#version 450") + kBorderDefineLine);
    }
    // Tubo: il template lo costruisce nella scena (emitTubeVertex).
    if (drawsAsTube(o)) {
        source.replace("#version 450", "#version 450\n#define IS_TUBE\n");
    }
    // P(t) del path dell'oggetto (rotate4D): solo per chi ce l'ha, cosi' ogni
    // altra superficie compila lo shader di sempre (vedi setObjectPath).
    if (objectHasP(o)) {
        source.replace("#version 450", "#version 450\n#define HAS_OBJECT_P\n");
    }
    // Scena in H3: la posa iperbolica (sceneClip e compagne nel template).
    if (hyperbolicObject(o)) {
        source.replace("#version 450", "#version 450\n#define HYPERBOLIC\n");
    }
    // Scena in S3: la posa sferica e la doppia immagine.
    if (sphericalObject(o)) {
        source.replace("#version 450", "#version 450\n#define SPHERICAL\n");
    }
    // Una superficie di S3 nella scena S3: il suo punto e' gia' di S3 (S3_NATIVE).
    if (sphericalNativeObject(o)) {
        source.replace("#version 450", "#version 450\n#define S3_NATIVE\n");
    }
    // Il centro delle palle della carta ortogonale di S3 (sphericalChartPoint):
    // dal codice, un valore solo con lo shader del reticolo e il clic.
    source.replace(QStringLiteral("%S3_CHART_BALL_CENTRE%"), QString::number(kS3ChartBallCentre, 'f', 6));

#ifdef Q_OS_WIN
    // Lo spareggio di profondita' 4D e' misurato su una profondita' da 0 a 1. In
    // OpenGL va da -1 a 1: lo stesso numero varrebbe meta', e dove due falde
    // coincidono (Klein Bottle) se ne vedrebbe un'altra parte. Quello delle scene
    // curve (curvedDepthTieBreak) vale gia' lo stesso nelle due convenzioni.
    if (rhi() && !rhi()->isClipDepthZeroToOne()) {
        source.replace(QStringLiteral("* 0.0005 * clip.w"), QStringLiteral("* 0.001 * clip.w"));
        source.replace(QStringLiteral("* 0.0005 * pos.w"), QStringLiteral("* 0.001 * pos.w"));
    }
#endif

    return source;
}

// Corpo di UNA funzione texture procedurale, col nome che le viene dato.
// Estratta da createFragmentShaderSource per poterla generare piu' volte nello
// stesso shader (una per mesh con texture propria, vedi il dispatcher li'):
// duplicare i tre rami di iniezione (Shadertoy / getCustomColor esterno / corpo
// semplice) avrebbe creato due copie destinate a divergere, che in questo
// progetto e' la famiglia di bug piu' ricorrente.
// funcName e' il nome da generare; con "getCustomColor" il risultato e'
// byte-identico a quello che la funzione produceva prima di questa estrazione.
QString GLWidget::buildTextureFunction(const QString &customLogic, const QString &funcName)
{
    QString safeLogic = customLogic;
    safeLogic.remove(QRegularExpression("//SOUND_BEGIN.*?//SOUND_END", QRegularExpression::DotMatchesEverythingOption));
    safeLogic.remove(QRegularExpression("#ifdef GL_ES[\\s\\S]*?#endif"));
    safeLogic.remove(QRegularExpression("precision\\s+(highp|mediump|lowp)\\s+float\\s*;"));
    safeLogic.replace("gl_FragColor", "fragColor");

    QString helpers = "    float _rad = radians(ubuf.u_rotation);\n"
                      "    float _c = cos(_rad); float _s = sin(_rad);\n"
                      "    vec2 _centered = in_uv - 0.5;\n"
                      "    vec2 _rot = vec2(_centered.x * _c - _centered.y * _s, _centered.x * _s + _centered.y * _c) + 0.5;\n"
                      "    float _scale = 1.0 / ubuf.u_zoom;\n"
                      "    vec2 _shift = ubuf.u_center * 0.5;\n"
                      "    vec2 uv = (_rot - 0.5) * _scale + 0.5 + _shift;\n"
                      "    bool u_isFlat = (ubuf.u_isFlat != 0);\n";

    helpers += generateGlslHelperVars(safeLogic);
    helpers.replace("ubuf.u_time", "ubuf.u_dummyZero.x");

    if (!safeLogic.contains(QRegularExpression("\\bvec3\\s+u_col1\\b"))) helpers += "    vec3 u_col1 = ubuf.u_col1;\n";
    if (!safeLogic.contains(QRegularExpression("\\bvec3\\s+u_col2\\b"))) helpers += "    vec3 u_col2 = ubuf.u_col2;\n";

    // VISTA 2D DI UNO SCRIPT: il dominio a schermo e' alto 1 e largo quanto
    // le proporzioni della vista intera (u_mvMatrix[0][0], scritta solo in
    // vista 2D: vedi prepareObjectUniforms e setFullViewAspect), centrato.
    // Prima di zoom/pan/rotazione, che cosi' agiscono su coordinate a misura
    // e la rotazione non deforma. Sulla superficie (u_isFlat 0) niente cambia.
    // L'immagine (codice vuoto, ramo qui sotto) no: si stira sulla vista.
    const QString scriptFlatDomain =
        "    if (ubuf.u_isFlat != 0) in_uv.x = (in_uv.x - 0.5) * ubuf.u_mvMatrix[0][0] + 0.5;\n";
    const QString imageHelpers = helpers;
    helpers.prepend(scriptFlatDomain);

    QString codeToInject;

    // NB: la dichiarazione del sampler NON sta qui. E' una uniform di modulo e
    // va emessa UNA volta sola: generandola per funzione, uno shader con piu'
    // texture per-mesh la ridichiarerebbe N volte ("redefinition"). La emette
    // createFragmentShaderSource prima di tutte le funzioni.
    if (customLogic.isEmpty()) {
        // _st_sampleTex e non texture(tex, uv): senza immagine caricata questo
        // ramo campionava la texture tappabuchi, cioe' un colore piatto. Ora
        // cade sulla scacchiera procedurale mix(u_col1,u_col2), coerente col
        // ramo Shadertoy e con gli slider Color 1/2 che la governano.
        codeToInject = "vec3 " + funcName + "(vec2 in_uv) {\n" +
                       imageHelpers +
                       "\n    return _st_sampleTex(uv).rgb;\n}";
    }
    else if (safeLogic.contains("mainImage")) {
        // Supporto Shadertoy

        // Molti shader Shadertoy ignorano il parametro 'fragCoord' di mainImage e
        // leggono direttamente gl_FragCoord (la posizione del pixel sullo schermo).
        // gl_FragCoord scavalca la nostra trasformazione flat (zoom/pan/rotazione),
        // così la texture in vista 2D non rispondeva al mouse. La rimappiamo su una
        // variabile globale che impostiamo al fragCoord trasformato prima di mainImage.
        safeLogic.replace(QRegularExpression("\\bgl_FragCoord\\b"), "_st_fragCoord");

        // FALLBACK "NESSUNA IMMAGINE": le chiamate texture(iChannelN, uv[, bias])
        // passano da _st_sampleTex, che senza immagine caricata restituisce una
        // scacchiera mix(u_col1,u_col2) invece dei pixel della texture tappabuchi
        // (che darebbero una mesh piatta e monocroma). Si riscrive la CHIAMATA,
        // come qui sopra per gl_FragCoord, e non si tocca il #define iChannelN:
        // una "#define texture(...)" di modulo verrebbe raccolta dal rinominatore
        // per-mesh piu' sotto (reDef legge OGNI #define) e finirebbe rinominata,
        // rompendo lo shader. Il terzo argomento (bias di mip, usato da "Squished
        // Coordinates") sopravvive alla sostituzione, quindi _st_sampleTex e'
        // OVERLOADED anche a 2 parametri: senza, quella chiamata non compilerebbe.
        safeLogic.replace(
            QRegularExpression(R"(\btexture\s*\(\s*iChannel[0-3]\s*,)"),
            "_st_sampleTex(");

        QString stHelpers = "vec3 iResolution;\n"
                            "float iTime;\n"
                            "float iTimeDelta;\n"
                            "int iFrame;\n"
                            "vec4 iMouse;\n"
                            "vec4 iDate;\n"
                            "vec4 _st_fragCoord;\n"
                            "#define iChannel0 tex\n"
                            "#define iChannel1 tex\n"
                            "#define iChannel2 tex\n"
                            "#define iChannel3 tex\n";

        if (!safeLogic.contains(QRegularExpression("\\bvec3\\s+u_col1\\b"))) stHelpers += "vec3 u_col1;\n";
        if (!safeLogic.contains(QRegularExpression("\\bvec3\\s+u_col2\\b"))) stHelpers += "vec3 u_col2;\n";

        QString initVars = "    iResolution = vec3(1024.0, 1024.0, 1.0);\n"
                           "    iTime = ubuf.u_dummyZero.x;\n"               // <- SOLO l'orologio della texture!
                           "    iTimeDelta = 0.016;\n"
                           "    iFrame = int(ubuf.u_dummyZero.x * 60.0);\n"  // <- Anche iFrame usa l'orologio texture
                           "    iMouse = vec4(0.0);\n"
                           "    iDate = vec4(0.0);\n";

        if (!safeLogic.contains(QRegularExpression("\\bvec3\\s+u_col1\\b"))) initVars += "    u_col1 = ubuf.u_col1;\n";
        if (!safeLogic.contains(QRegularExpression("\\bvec3\\s+u_col2\\b"))) initVars += "    u_col2 = ubuf.u_col2;\n";

        // Nel ramo Shadertoy u_col1/u_col2 sono GLOBALI (lette da mainImage) e
        // vengono assegnate in initVars. Le dichiarazioni LOCALI aggiunte da
        // `helpers` farebbero shadowing: mainImage leggerebbe le globali rimaste
        // a vec3(0) e gli slider colore non avrebbero effetto. Le rimuoviamo qui.
        QString stLocalHelpers = helpers;
        stLocalHelpers.remove("    vec3 u_col1 = ubuf.u_col1;\n");
        stLocalHelpers.remove("    vec3 u_col2 = ubuf.u_col2;\n");
        addShadertoyConstantGlobals(safeLogic, stHelpers, initVars, stLocalHelpers);

        QString stBody = stHelpers + safeLogic + "\n"
                         "vec3 " + funcName + "(vec2 in_uv) {\n"
                         + stLocalHelpers + initVars +
                         "    vec2 _st_coord = uv * iResolution.xy;\n"
                         "    _st_fragCoord = vec4(_st_coord, 0.0, 1.0);\n"
                         "    vec4 fragColor_out;\n"
                         "    mainImage(fragColor_out, _st_coord);\n"
                         "    return fragColor_out.rgb;\n"
                         "}\n";

        // NOMI DI MODULO RESI UNICI PER FUNZIONE.
        // Questo ramo dichiara a livello GLOBALE iResolution, iTime, iFrame,
        // mainImage, _st_fragCoord...: con due mesh Shadertoy nello stesso
        // shader quei simboli collidono ("redefinition") e la compilazione
        // fallisce -> resta in piedi lo shader precedente, cioe' la texture
        // nuova non compare e la vecchia sembra "congelarsi".
        // Con funcName di default (texture globale) NON si rinomina nulla: il
        // sorgente resta byte-identico a prima.
        if (funcName != QLatin1String("getCustomColor")) {
            // funcName e' "getCustomColor_<k>": il suffisso e' gia' "_<k>".
            // NB: non anteporre un altro '_', o si otterrebbe "__<k>": i doppi
            // underscore sono RISERVATI in GLSL e il compilatore puo' rifiutarli.
            const QString sfx = QString(funcName).remove("getCustomColor");
            static const char *kSyms[] = {
                "iResolution", "iTime", "iTimeDelta", "iFrame", "iMouse",
                "iDate", "_st_fragCoord", "mainImage", "u_col1", "u_col2"
            };
            for (const char *s : kSyms) {
                // (?<!\.) esclude i CAMPI DELL'UBO: "ubuf.u_col1" e' un membro
                // del blocco uniform e rinominarlo dà "no such field in
                // structure 'ubuf'". Va rinominata solo la GLOBALE omonima che
                // questo ramo dichiara, non l'accesso qualificato che la
                // inizializza.
                stBody.replace(QRegularExpression(QString("(?<!\\.)\\b%1\\b").arg(s)),
                               QString(s) + sfx);
            }
            // Le #define iChannelN puntano al sampler `tex`, che e' unico e NON
            // va rinominato: il replace sopra le ha gia' lasciate intatte
            // (iChannel0..3 non sono nell'elenco), ma i loro nomi vanno resi
            // unici come gli altri, o la seconda definizione collide.
            for (int c = 0; c < 4; ++c) {
                const QString ch = QString("iChannel%1").arg(c);
                stBody.replace(QRegularExpression("\\b" + ch + "\\b"), ch + sfx);
            }

            // SIMBOLI DICHIARATI DALLO SCRIPT (#define e funzioni).
            // Finora si rinominavano solo i simboli NOTI (iTime, mainImage...),
            // ma uno script Shadertoy dichiara anche i propri: due mesh con lo
            // STESSO script davano "'#define' : Macro redefined" o la
            // ridefinizione di una funzione -> lo shader non compilava,
            // rebuildShader lasciava in piedi il precedente e **la superficie
            // spariva**. Stesso effetto fra script DIVERSI che condividono un
            // nome, e fra i preset in libreria ce ne sono gia' parecchi
            // (map, palette, rot, noise, wave, calcNormal...).
            // Si raccolgono i nomi DICHIARATI e si rinominano ovunque: una
            // sostituzione cieca su nomi corti (N, R, g...) colpirebbe anche
            // parole altrui, quindi si parte sempre dalla DICHIARAZIONE.
            QSet<QString> declared;
            // #define NOME  /  #define NOME(args)
            QRegularExpression reDef(R"(^[ \t]*#define[ \t]+(\w+))",
                                     QRegularExpression::MultilineOption);
            auto itD = reDef.globalMatch(stBody);
            while (itD.hasNext()) declared.insert(itD.next().captured(1));
            // tipo NOME(  a inizio riga: definizione o prototipo di funzione
            QRegularExpression reFn(
                R"(^[ \t]*(?:const[ \t]+)?(?:float|vec2|vec3|vec4|int|uint|void|mat2|mat3|mat4|bool)[ \t]+(\w+)[ \t]*\()",
                QRegularExpression::MultilineOption);
            auto itF = reFn.globalMatch(stBody);
            while (itF.hasNext()) declared.insert(itF.next().captured(1));
            // VARIABILI GLOBALI: "float NOME = ...;" / "const int NOME = ...;"
            // a livello di modulo. Diverse dalle funzioni per il '=' al posto
            // della parentesi. Diversi preset le usano come pannello di
            // impostazioni in testa allo script (ZGESize, MAX_STEPS, scale...).
            // I CAMPI DI STRUCT hanno la stessa forma ("float distance;") ma NON
            // vanno rinominati: sono nomi qualificati (v.distance) e toccarli da'
            // "no such field in structure". Si cerca percio' sul testo ripulito
            // dai corpi delle struct.
            QString bodyNoStructs = stBody;
            bodyNoStructs.replace(
                QRegularExpression(R"(struct[ \t]+\w+[ \t]*\{[^}]*\})",
                                   QRegularExpression::DotMatchesEverythingOption),
                QString());
            QRegularExpression reVar(
                R"(^[ \t]*(?:const[ \t]+)?(?:float|vec2|vec3|vec4|int|uint|mat2|mat3|mat4|bool)[ \t]+(\w+)[ \t]*(?:=|;))",
                QRegularExpression::MultilineOption);
            auto itV = reVar.globalMatch(bodyNoStructs);
            while (itV.hasNext()) declared.insert(itV.next().captured(1));
            // STRUCT: il nome del tipo collide come qualunque altro simbolo.
            QRegularExpression reSt(R"(^[ \t]*struct[ \t]+(\w+))",
                                    QRegularExpression::MultilineOption);
            auto itS = reSt.globalMatch(stBody);
            QSet<QString> userTypes;
            while (itS.hasNext()) {
                const QString ty = itS.next().captured(1);
                declared.insert(ty);
                userTypes.insert(ty);
            }
            // FUNZIONI CHE RITORNANO UN TIPO STRUCT ("sVoronoi voronoi(...)"):
            // reFn cerca solo i tipi base, quindi queste sfuggivano e restavano
            // col nome originale -> "overloaded functions must have the same
            // return type" (il tipo di ritorno era stato rinominato, il nome no).
            for (const QString &ty : userTypes) {
                QRegularExpression reFnU(
                    QString(R"(^[ \t]*%1[ \t]+(\w+)[ \t]*\()").arg(QRegularExpression::escape(ty)),
                    QRegularExpression::MultilineOption);
                auto itU = reFnU.globalMatch(stBody);
                while (itU.hasNext()) declared.insert(itU.next().captured(1));
            }

            for (const QString &name : declared) {
                // GIA' RINOMINATI DAI DUE PASSAGGI SOPRA: la raccolta avviene
                // DOPO, quindi qui "mainImage" si presenta gia' come
                // "mainImage_<k>". Senza questo controllo verrebbe suffissato una
                // seconda volta ("mainImage_1_1") e la chiamata dal wrapper non
                // troverebbe piu' la funzione: "no matching overloaded function".
                if (name.endsWith(sfx)) continue;
                if (name.startsWith("iChannel")) continue;
                bool known = false;
                for (const char *s : kSyms)
                    if (name == QLatin1String(s)) { known = true; break; }
                if (known) continue;
                // main non esiste in questo ramo (il corpo e' mainImage), ma
                // se comparisse rinominarlo romperebbe l'entry point.
                if (name == QLatin1String("main")) continue;
                // (?<!\.) come sopra: mai toccare un accesso qualificato
                // (ubuf.qualcosa, o un campo di struct omonimo).
                stBody.replace(QRegularExpression(
                                   QString("(?<!\\.)\\b%1\\b").arg(QRegularExpression::escape(name))),
                               name + sfx);
            }
        }
        codeToInject = stBody;
    }
    else if (safeLogic.contains("getCustomColor")) {
        QString extHelpers;

        extHelpers += "#define iResolution vec3(1.0, 1.0, 1.0)\n"
                      "#define iTime ubuf.u_dummyZero.x\n";

        if (!safeLogic.contains(QRegularExpression("\\bvec3\\s+u_col1\\b"))) extHelpers += "#define u_col1 ubuf.u_col1\n";
        if (!safeLogic.contains(QRegularExpression("\\bvec3\\s+u_col2\\b"))) extHelpers += "#define u_col2 ubuf.u_col2\n";
        // TRASFORMAZIONE 2D (zoom / pan / rotazione del mouse in vista flat).
        // Questo ramo iniettava lo script dell'utente TALE E QUALE: gli helpers
        // che calcolano 'uv' non venivano emessi, quindi la funzione riceveva
        // in_uv GREZZO e la texture non rispondeva al mouse in 2D (caso
        // "Animated Gradient", che dichiara getCustomColor(vec2 in_uv) invece di
        // essere uno snippet su u/v -- il ramo snippet gli helpers ce li ha).
        // Non si tocca il CORPO della funzione dell'utente: la si rinomina e le
        // si mette davanti un wrapper col nome atteso, che trasforma le
        // coordinate e la chiama. Cosi' vale per qualunque script di questa
        // forma, presenti e futuri, e il codice utente resta intatto.
        const QString innerName = funcName + "_user";
        safeLogic.replace(QRegularExpression("\\bgetCustomColor\\b"), innerName);

        // SOLO le righe della trasformazione, NON `helpers` intero: quello
        // dichiara anche le LOCALI u_col1/u_col2, che qui sono #define -> si
        // espanderebbero in `vec3 ubuf.u_col1 = ...` ("unexpected DOT") e lo
        // shader non compilerebbe, facendo sparire la superficie. E' la trappola
        // gia' nota del leak delle #define.
        const QString uvTransform =
            scriptFlatDomain +
            "    float _rad = radians(ubuf.u_rotation);\n"
            "    float _c = cos(_rad); float _s = sin(_rad);\n"
            "    vec2 _centered = in_uv - 0.5;\n"
            "    vec2 _rot = vec2(_centered.x * _c - _centered.y * _s, _centered.x * _s + _centered.y * _c) + 0.5;\n"
            "    float _scale = 1.0 / ubuf.u_zoom;\n"
            "    vec2 _shift = ubuf.u_center * 0.5;\n"
            "    vec2 uv = (_rot - 0.5) * _scale + 0.5 + _shift;\n";

        QString wrapper = "vec3 " + funcName + "(vec2 in_uv) {\n"
                        + uvTransform +
                          "    return " + innerName + "(uv);\n"
                          "}\n";
        // CHIUSURA DELLO SCOPE DELLE MACRO. Le #define qui sopra NON hanno
        // scope di funzione: valgono fino a fine file, quindi si espandono
        // dentro le funzioni generate DOPO questa. Il caso rotto: texture
        // globale su questo ramo (che definisce u_col1) + texture per-mesh sul
        // ramo "corpo" (che dichiara `vec3 u_col1 = ubuf.u_col1;` come locale)
        // -> la macro riscriveva la locale in `vec3 ubuf.u_col1 = ...`, cioe'
        // "syntax error, unexpected DOT": lo shader non compilava e la
        // superficie spariva TUTTA. Le rimuoviamo appena il codice che le usa
        // e' stato emesso: dentro safeLogic hanno gia' fatto il loro lavoro.
        QString undefs = "\n#undef iResolution\n#undef iTime\n";
        if (extHelpers.contains("#define u_col1")) undefs += "#undef u_col1\n";
        if (extHelpers.contains("#define u_col2")) undefs += "#undef u_col2\n";
        // Ordine obbligato: la funzione dell'utente (rinominata) PRIMA, poi il
        // wrapper che la chiama -- in GLSL non c'e' hoisting, una funzione va
        // dichiarata prima dell'uso. Gli #undef restano ULTIMI, o le macro
        // sparirebbero prima che il wrapper le abbia usate.
        codeToInject = extHelpers + safeLogic + "\n" + wrapper + undefs;
    }
    else {
        if (!safeLogic.contains("return")) {
            safeLogic += "\n    return vec3(u, v, 0.2); // Fallback\n";
        }
        codeToInject = "vec3 " + funcName + "(vec2 in_uv) {\n"
                       + helpers +
                       "    float u = uv.x;\n"
                       "    float v = uv.y;\n"
                       + safeLogic + "\n"
                                     "}\n";
    }

    return codeToInject;
}

QString GLWidget::createFragmentShaderSource(SurfaceObject &o, const QString &customLogic, bool forBorder)
{
    QString fragmentTemplate = loadShaderSource(":/shaders/surface.frag");
    QString commonCode = loadShaderSource(":/shaders/common.glsl");

    QRegularExpression versionRegex("^\\s*#version\\s+[0-9]+(\\s+es|\\s+core)?\\s*\n?");
    fragmentTemplate.remove(versionRegex);

    QString header = "#version 450\n";

    // safePow (pow sicura per basi negative) è in common.glsl, iniettato qui sotto.
    // Il test delle copie del Panorama PRIMA di common.glsl: le sue macro
    // dFdx/dFdy leggono ubuf, che qui si dichiara dopo, nel template.
    QString fullSource = header + "\n" + panoramaFragmentShaderCode() + halfSpaceShaderCode() + commonCode + "\n"
                         + fragmentTemplate;

    // DICHIARAZIONE FONDAMENTALE DELLA TEXTURE PER RHI. Emessa QUI, una volta
    // sola, prima di tutte le funzioni texture: e' una uniform di modulo e
    // ridichiararla per funzione sarebbe un errore di compilazione.
    QString codeToInject = "layout(binding=1) uniform sampler2D tex;\n";

    // FALLBACK "NESSUNA IMMAGINE" PER iChannel0.
    // Gli script che campionano iChannel0 (famiglia "Animated Images": rimostrano
    // l'immagine caricata deformandola) senza alcuna immagine leggevano la texture
    // tappabuchi. Ora, quando u_noImage vale 1, restituiamo una SCACCHIERA
    // PROCEDURALE costruita su u_col1/u_col2: identica per aspetto e per contratto
    // alla scacchiera di default (TextureCode::defaultMeshCode), quindi i
    // picker Color1/Color2 agiscono davvero invece di essere decorativi.
    // Si intercetta la CHIAMATA texture(), non il sampler: i preset la usano sia a
    // 2 argomenti sia a 3 (Squished Coordinates passa il bias di mip), e una macro
    // variadica copre entrambe le arita' senza toccarne il corpo.
    // Il define e' emesso una sola volta a livello di modulo, come il sampler.
    codeToInject +=
        "vec4 _st_sampleTex(vec2 uv) {\n"
        "    if (ubuf.u_noImage != 0) {\n"
        "        vec2 g = floor(uv * 8.0);\n"
        "        float c = mod(g.x + g.y, 2.0);\n"
        "        return vec4(mix(ubuf.u_col1, ubuf.u_col2, c), 1.0);\n"
        "    }\n"
        "    return texture(tex, uv);\n"
        "}\n"
        // Overload col bias di mip: alcuni preset Shadertoy chiamano
        // texture(iChannel0, uv, bias) e la riscrittura conserva il terzo
        // argomento. Sul fallback procedurale il bias non ha senso e si ignora.
        "vec4 _st_sampleTex(vec2 uv, float bias) {\n"
        "    if (ubuf.u_noImage != 0) return _st_sampleTex(uv);\n"
        "    return texture(tex, uv, bias);\n"
        "}\n";

    // Texture GLOBALE della superficie: la funzione che il frag chiama sempre,
    // identica a prima di questa modifica.
    //
    // ECCEZIONE, con texture per-mesh in gioco: se la superficie non ha MAI
    // avuto una texture globale, customLogic e' vuoto e il ramo di default di
    // buildTextureFunction genera `texture(tex, uv)`, cioe' campiona il
    // sampler. Con nessuna immagine caricata li' c'e' m_dummyTexture, che e'
    // 1x1 e non viene mai riempita -> NERO. Le mesh senza texture propria
    // cadono su questa funzione e uscivano nere.
    // In quel caso la neutralizziamo a bianco: bianco e' l'elemento neutro
    // della composizione (finalRGB = ubuf.color * texture), quindi la parte si
    // disegna col proprio colore, che e' esattamente "nessuna texture".
    // AMBITO "ALL": la superficie si comporta come UNA SOLA, quindi vale solo
    // la texture GLOBALE e le texture per-mesh sono SOSPESE (non cancellate:
    // restano nelle MeshPart e tornano passando a "Mesh", come gia' avviene per
    // colore/alpha/luce/wireframe). Percio' in All non si genera alcun
    // dispatcher e ogni parte usa getCustomColor.
    const bool perMeshTextures = !o.meshAppearanceUniform;

    QString globalLogic = customLogic;
    if (globalLogic.trimmed().isEmpty() && o.engine && perMeshTextures) {
        for (const MeshPart &mp : o.engine->getMeshParts()) {
            if (!mp.textureCode.trimmed().isEmpty()) {
                globalLogic = QStringLiteral("return vec3(1.0);");
                break;
            }
        }
    }
    codeToInject += buildTextureFunction(globalLogic, "getCustomColor");

    // ==========================================================
    // TEXTURE PER-MESH (procedurali)
    // ==========================================================
    // Ogni parte con codice proprio ottiene la sua getCustomColor_<k> nello
    // STESSO shader, e un dispatcher sceglie su u_meshIndex. Non servono ne'
    // binding ne' pipeline aggiuntive: le mesh gia' si distinguono per blocco
    // UBO (dynamic offset), e u_meshIndex e' costante su tutto il draw di una
    // parte, quindi il branch e' uniforme e non divergente.
    // Le parti SENZA codice proprio cadono sul default, cioe' la texture
    // globale: una superficie che non usa la feature genera esattamente lo
    // shader di prima, dispatcher incluso ma con un solo ramo.
    QString dispatch;
    if (o.engine && perMeshTextures) {
        const std::vector<MeshPart> &tparts = o.engine->getMeshParts();
        for (size_t k = 0; k < tparts.size(); ++k) {
            const QString code = tparts[k].textureCode.trimmed();
            if (code.isEmpty()) continue;
            const QString fn = QString("getCustomColor_%1").arg(k);
            // SOLA IMMAGINE (lo script e' il solo tag //IMG:): la funzione di
            // default, che campiona lo slot 1 -- dove questa fascia ha la sua
            // immagine. Passando il tag come codice, buildTextureFunction ne
            // farebbe una funzione senza return (ripiego a colori u/v).
            const bool imageOnly = textureCodeIsImageOnly(code);
            codeToInject += "\n" + buildTextureFunction(imageOnly ? QString() : tparts[k].textureCode, fn);
            // Confronto su float: u_meshIndex e' un indice piccolo esatto in
            // float32, ma restiamo sulla soglia 0.5 come il resto del progetto.
            dispatch += QString("    if (abs(ubuf.u_meshIndex - %1.0) < 0.5) return %2(in_uv);\n")
                            .arg(k).arg(fn);
        }
    }

    if (!dispatch.isEmpty()) {
        codeToInject += "\nvec3 getMeshColor(vec2 in_uv) {\n"
                        + dispatch +
                        "    return getCustomColor(in_uv);\n"
                        "}\n";
    }

    // Il frag chiama getMeshColor SOLO se esiste almeno una texture per-mesh;
    // altrimenti resta la chiamata diretta di sempre.
    QString entryPoint = dispatch.isEmpty() ? QStringLiteral("getCustomColor")
                                            : QStringLiteral("getMeshColor");

    // TEXTURE DEL BORDO: getCustomColor_border, scelta dal flag dei blocchi del
    // bordo (u_isBorder) davanti a tutto il resto. Solo col bordo acceso e una
    // texture: senza, lo shader e' quello di prima. Il suffisso "_border" fa
    // rinominare a buildTextureFunction i simboli di modulo degli script
    // Shadertoy, come per le fasce: la stessa texture su superficie e bordo
    // non collide.
    if (o.borderRadius > 0.0f && !o.borderTexCode.trimmed().isEmpty() && borderSupported(o)) {
        // Sola immagine: la funzione di default, che campiona lo slot 1, dove
        // il bordo ha la sua immagine.
        const bool imageOnly = textureCodeIsImageOnly(o.borderTexCode);
        codeToInject += "\n" + buildTextureFunction(imageOnly ? QString() : o.borderTexCode,
                                                     QStringLiteral("getCustomColor_border"));
        codeToInject += "\nvec3 getSceneColor(vec2 in_uv) {\n"
                        "    if (ubuf.u_isBorder != 0) return getCustomColor_border(in_uv);\n"
                        "    return " + entryPoint + "(in_uv);\n"
                        "}\n";
        entryPoint = QStringLiteral("getSceneColor");
    }

    fullSource.replace("%CUSTOM_CODE%", codeToInject);

    // PUNTO D'INGRESSO DELLA TEXTURE NEL TEMPLATE.
    // Il template chiama getCustomColor() direttamente (le vecchie
    // `texture(textureSampler, ...)` non esistono piu' nel .frag): quando ci
    // sono texture per-mesh dobbiamo dirottare quelle chiamate sul dispatcher.
    // Si sostituiscono SOLO le chiamate del template (vista 2D in main(),
    // superficie in surfaceTextureColor()), non la definizione delle funzioni
    // appena generate, che vivono in codeToInject ed e' gia' stato inserito: il
    // replace mirato sulle due forme letterali presenti nel template lascia
    // intatte le definizioni.
    if (entryPoint != QLatin1String("getCustomColor")) {
        fullSource.replace("vec3 texColor = getCustomColor(v_texCoord);",
                           "vec3 texColor = " + entryPoint + "(v_texCoord);");
        fullSource.replace("c += wk * getCustomColor(uv);",
                           "c += wk * " + entryPoint + "(uv);");
    }

    // Taglio pareti interne (sezione //CUTOUT_BEGIN..//CUTOUT_END dello script
    // dock Script): vuoto = nessun taglio. HAS_CUTOUT è iniettato SOLO quando
    // serve davvero, così il branch discard in surface.frag (sotto #ifdef) non
    // esiste nemmeno per le superfici senza cutout: costo zero, non solo "sempre
    // false" (misurato: senza questo #ifdef erano comunque 4 istruzioni scalari
    // extra per pixel su OGNI superficie parametrica, anche senza cutout).
    QString cutoutBody = o.engine ? o.engine->getCutoutCodeGLSL() : QString();
    QString cutoutCode;
    bool hasCutout = !cutoutBody.trimmed().isEmpty();
    if (!hasCutout) {
        cutoutCode = "bool cutHere(float u, float v) { return false; }";
    } else {
        QString cutoutHelpers = generateGlslHelperVars(cutoutBody);
        cutoutCode = "bool cutHere(float u, float v) {\n" + cutoutHelpers + cutoutBody + "\n}";
    }
    fullSource.replace("%CUTOUT_CODE%", cutoutCode);

    if (hasCutout) {
        fullSource.replace("#version 450", "#version 450\n#define HAS_CUTOUT\n");
    }
    // Bordo acceso: il fragment DEL BORDO scarta i tratti coperti dei suoi lati
    // (borderFragmentCovered), con la stessa condizione del vertex. Solo il
    // suo: in quello della superficie il discard spegnerebbe lo scarto
    // anticipato dei frammenti nascosti (vedi borderPipelineOpaque).
    if (forBorder && drawsBorder(o)) {
        fullSource.replace("#version 450", "#version 450\n#define HAS_BORDER\n");
    }

    if (o.isCustomMesh) {
        fullSource.replace("#version 450", "#version 450\n#define CUSTOM_MESH\n");
    }
    // Scena in H3: la luce sta sulla camera e arriva lungo la geodetica.
    if (hyperbolicObject(o)) {
        fullSource.replace("#version 450", "#version 450\n#define HYPERBOLIC\n");
    }
    // Scena in S3: lo stesso lungo il cerchio massimo.
    if (sphericalObject(o)) {
        fullSource.replace("#version 450", "#version 450\n#define SPHERICAL\n");
    }
    // La profondita' di S3 da dentro, esatta nel pixel (sphericalAlong).
    fullSource.replace(QStringLiteral("%S3_DEPTH_CODE%"), sphericalDepthShaderCode());

    return fullSource;
}

QString GLWidget::generateGlslHelperVars(const QString& sourceCode) {
    QString vars;
    if (!sourceCode.contains(QRegularExpression("\\bfloat\\s+t\\b"))) vars += "    float t = ubuf.u_time;\n";
    if (!sourceCode.contains(QRegularExpression("\\bfloat\\s+A\\b"))) vars += "    float A = ubuf.u_mathParams.x;\n";
    if (!sourceCode.contains(QRegularExpression("\\bfloat\\s+B\\b"))) vars += "    float B = ubuf.u_mathParams.y;\n";
    if (!sourceCode.contains(QRegularExpression("\\bfloat\\s+C\\b"))) vars += "    float C = ubuf.u_mathParams.z;\n";
    if (!sourceCode.contains(QRegularExpression("\\bfloat\\s+S\\b"))) vars += "    float S = ubuf.u_mathParams.w;\n";
    if (!sourceCode.contains(QRegularExpression("\\bfloat\\s+s\\b"))) vars += "    float s = ubuf.u_mathParams.w;\n";
    if (!sourceCode.contains(QRegularExpression("\\bfloat\\s+D\\b"))) vars += "    float D = ubuf.u_mathParams2.x;\n";
    if (!sourceCode.contains(QRegularExpression("\\bfloat\\s+E\\b"))) vars += "    float E = ubuf.u_mathParams2.y;\n";
    if (!sourceCode.contains(QRegularExpression("\\bfloat\\s+F\\b"))) vars += "    float F = ubuf.u_mathParams2.z;\n";
    // MULTI-MESH: indice della parte in corso di disegno, per distinguere il ramo
    // (0 se la superficie e' a mesh singola). Nome esposto allo script: mesh.
    if (!sourceCode.contains(QRegularExpression("\\bfloat\\s+mesh\\b"))) vars += "    float mesh = ubuf.u_meshIndex;\n";
    // Quante copie (sezioni //MESH_BEGIN o campo Meshes): nome esposto, meshes.
    if (!sourceCode.contains(QRegularExpression("\\bfloat\\s+meshes\\b"))) vars += "    float meshes = ubuf.u_meshCount;\n";
    return vars;
}

QShader GLWidget::bakeShader(const QByteArray &source, QShader::Stage stage)
{
    // Gia' compilato (m_bakedShaders): solo gli shader validi, un errore si
    // ricalcola per averne il messaggio (m_lastCompilationError).
    QByteArray cacheKey = QCryptographicHash::hash(source, QCryptographicHash::Sha1);
    cacheKey.append(char(stage));
    if (const auto it = m_bakedShaders.constFind(cacheKey); it != m_bakedShaders.constEnd())
        return *it;

    QShaderBaker baker;
    baker.setSourceString(GlslTranslator::withExactDivision(source), stage);
    baker.setGeneratedShaderVariants({QShader::StandardShader});

    QList<QShaderBaker::GeneratedShader> targets;

    // Target base per Mobile e Desktop (Vulkan e OpenGL ES)
    targets.append({QShader::SpirvShader, QShaderVersion(100)});
    targets.append({QShader::GlslShader, QShaderVersion(300, QShaderVersion::GlslEs)});
    targets.append({QShader::GlslShader, QShaderVersion(310, QShaderVersion::GlslEs)});
    targets.append({QShader::GlslShader, QShaderVersion(320, QShaderVersion::GlslEs)});

    // Compila DirectX e OpenGL Desktop SOLO se NON siamo su smartphone
#if !defined(Q_OS_ANDROID) && !defined(Q_OS_IOS)
    targets.append({QShader::GlslShader, QShaderVersion(410)});
    targets.append({QShader::GlslShader, QShaderVersion(460)});
    targets.append({QShader::HlslShader, QShaderVersion(50)});
#endif

    // Compila Metal SOLO su sistemi Apple (macOS/iOS)
#if defined(Q_OS_APPLE)
    targets.append({QShader::MslShader,  QShaderVersion(12)});
#endif

    // Solo quelli del backend in uso: gli altri erano traduzioni che nessuno
    // legge (su Mac 8 per shader, di cui serve l'MSL).
    baker.setGeneratedShaders(TubeCurveSampler::targetsForBackend(rhi(), targets));

    QShader shader = baker.bake();
    if (!shader.isValid()) {
        qWarning() << "SHADER ERROR (" << (stage == QShader::VertexStage ? "VERT" : "FRAG") << "):" << baker.errorMessage();
        // L'errore va CONSERVATO, non solo loggato: buildPipeline lo usa per
        // avvisare l'utente. Senza, un fallimento qui faceva sparire la
        // superficie in silenzio (le pipeline vengono azzerate) e l'unica
        // traccia era una riga sulla console, che l'utente non vede.
        m_lastCompilationError = baker.errorMessage();

        // RISORSA MANCANTE, non errore dell'utente. Se un loadShaderSource e'
        // fallito, il sorgente passato al baker e' vuoto o monco: il fallimento
        // NON viene dallo script, e l'avviso standard ("una texture dichiara un
        // simbolo gia' usato") sarebbe una spiegazione falsa. Qui si sostituisce
        // con la causa vera, che e' un guasto di BUILD e non qualcosa che
        // l'utente possa correggere dall'interfaccia.
        // Il segno distintivo e' proprio errorMessage() VUOTO: il compilatore non
        // ha nulla da dire perche' non ha ricevuto codice.
        if (!g_lastMissingShaderResource.isEmpty()) {
            m_lastCompilationError =
                QStringLiteral("Internal error: the built-in shader resource \"%1\" is "
                               "missing from the application bundle, so no shader code "
                               "could be compiled.\n"
                               "This is a packaging problem, not a problem with your "
                               "surface or texture: reinstalling the application should "
                               "fix it.")
                    .arg(g_lastMissingShaderResource);
        }
    }
    if (shader.isValid()) {
        if (m_bakedShaders.size() >= kBakedShadersMax) m_bakedShaders.clear();
        m_bakedShaders.insert(cacheKey, shader);
    }
    return shader;
}

// --- Pipeline & Resource Initialization ---

void GLWidget::buildPipeline(SurfaceObject &o) {
    // NB: le pipeline VECCHIE non si distruggono qui. Prima si compilano gli
    // shader: se non sono validi si esce lasciandole in piedi, e a schermo resta
    // l'ultima immagine buona invece del vuoto (vedi il controllo di validita').
    // La distruzione avviene solo quando c'e' un rimpiazzo pronto.

    // --- Layout, shader e blend (variabili locali, usate da tutte le pipeline) ---
    QRhiVertexInputLayout inputLayout;
    inputLayout.setBindings({ { sizeof(Vertex) } });
    inputLayout.setAttributes({
        { 0, 0, QRhiVertexInputAttribute::Float4, offsetof(Vertex, position) },
        { 0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, normal)   },
        { 0, 2, QRhiVertexInputAttribute::Float2, offsetof(Vertex, texCoord) }
    });

    // Si riparte da zero: la traccia vale per QUESTO giro di build, altrimenti
    // una risorsa mancante letta una volta continuerebbe a spiegare come
    // "bundle rotto" ogni errore successivo, compresi quelli veri dell'utente.
    // Va azzerata PRIMA di generare i sorgenti, che e' cio' che rilegge le
    // risorse dal .qrc.
    g_lastMissingShaderResource.clear();

    QString vsSource = createVertexShaderSource(o, o.eqX, o.eqY, o.eqZ, o.eqW);
    QString fsSource = createFragmentShaderSource(o, o.customFragmentCode);
    QShader vs = bakeShader(vsSource.toUtf8(), QShader::VertexStage);
    QShader fs = bakeShader(fsSource.toUtf8(), QShader::FragmentStage);

    if (!vs.isValid() || !fs.isValid()) {
        qWarning() << "buildPipeline: shader non valido, pipeline non costruite.";

        // SI TENGONO LE PIPELINE PRECEDENTI: a schermo resta l'ULTIMA IMMAGINE
        // VALIDA invece del vuoto. Prima qui si distruggevano, e una texture che
        // non compila faceva sparire tutta la superficie -- perdendo anche il
        // lavoro fatto fino a quel momento. Lo shader nuovo semplicemente non
        // entra in vigore: e' il comportamento meno distruttivo, ed e' anche
        // quello che il resto del codice gia' assume altrove ("rebuildShader
        // lascia in piedi il precedente").
        // Se non esistono pipeline precedenti (fallimento al primo build) non
        // c'e' nulla da salvare e restano nulle, come prima.

        // UN SOLO AVVISO per errore. Il popup desktop e' MODALE (box.exec() gira
        // un event loop annidato): i segnali emessi nel frattempo verrebbero
        // consegnati DENTRO quel loop, ognuno aprendo un altro popup sopra il
        // precedente -- la raffica che rendeva l'app inutilizzabile. La guardia
        // lato ricevente non basta proprio per questo: va zittita la SORGENTE.
        // Il flag si riarma da solo appena uno shader torna valido (piu' sotto),
        // cosi' un errore successivo viene di nuovo segnalato.
        if (!m_shaderErrorReported) {
            m_shaderErrorReported = true;
            emit shaderCompilationFailed(m_lastCompilationError);
        }
        return;
    }

    // Shader valido: si riarma l'avviso, cosi' il prossimo errore (una texture
    // diversa, applicata piu' tardi) viene segnalato di nuovo.
    m_shaderErrorReported = false;

    // Il fragment del bordo: lo stesso con HAS_BORDER (vedi
    // borderPipelineOpaque). Differisce solo per il codice fisso dei tratti
    // coperti; se non compilasse lo stesso, il bordo usa le pipeline della
    // superficie e resta intero.
    QShader fsBorder;
    if (drawsBorder(o))
        fsBorder = bakeShader(createFragmentShaderSource(o, o.customFragmentCode, true).toUtf8(), QShader::FragmentStage);

    // ORA si liberano le pipeline precedenti: il rimpiazzo e' garantito, perche'
    // gli shader hanno compilato. Farlo in cima alla funzione (com'era) le
    // distruggeva anche quando il build falliva, ed e' cio' che faceva sparire
    // la superficie.
    // Tutte e quattro: prima le tre trasparenti/wireframe venivano riassegnate
    // senza delete, contando sulla pulizia in cima. Spostata quella, vanno
    // liberate qui o si perderebbero (leak a ogni rebuild).
    auto freePipe = [](QRhiGraphicsPipeline *&p){ if (p) { delete p; p = nullptr; } };
    freePipe(o.pipelineOpaque);
    freePipe(o.pipelineTranspBack);
    freePipe(o.pipelineTranspFront);
    // Il depth peeling si ricompila al primo uso (ensurePeelPipeline), sullo stesso
    // sorgente con PEEL definito subito dopo la #version.
    freePipe(o.pipelinePeel);
    o.peelFsSource = fsSource;
    o.peelFsSource.insert(fsSource.indexOf(QLatin1Char('\n')) + 1, QStringLiteral("#define PEEL\n"));
    o.peelVs = vs;
    o.volumeVsSource = vsSource;
    ++o.peelSourceGen;
    freePipe(o.wireframePipeline);
    freePipe(o.borderPipelineOpaque);
    freePipe(o.borderPipelineWire);
    // La passata dei tubi nasce dallo stesso vertex: va rifatta con lui.
    buildTubeFramePipeline(o, vsSource);
    // Anche quella dei lati del bordo coperti, ma solo al primo frame che la
    // usa (sharedEdgesActive): qui si sa solo da quale vertex nascera'. Dal
    // vertex SENZA il codice del bordo: il compute usa solo la superficie, e
    // cosi' e' la stessa a bordo acceso e spento -- spento gira come sonda
    // (borderAvailability) -- e non si ricompila accendendo il bordo o
    // cambiando texture, solo quando cambia la geometria.
    QString edgeSource;
    if (!vsSource.contains(QLatin1String("#define IS_TUBE")) && !vsSource.contains(QLatin1String("#define CUSTOM_MESH"))) {
        edgeSource = vsSource;
        edgeSource.remove(kBorderDefineLine);
    }
    if (edgeSource != o.sharedEdgeSource) {
        releaseSharedEdgePipeline(o);
        o.sharedEdgeSource = edgeSource;
        o.sharedEdgeSourceDirty = !edgeSource.isEmpty();
        // Superficie nuova: nuova sonda, e la lettura in corso non vale piu'.
        o.borderProbeKey.clear();
        o.borderProbePending.clear();
        o.borderProbeArmed = false;
        o.borderProbeWatch = false;
        ++o.borderProbeSerial;
    }
    // La sonda degli urti della guida libera: lo stesso vertex, tubi e mesh custom compresi.
    if (QString s = QString(vsSource).remove(kBorderDefineLine); s != o.driveVertexSource) o.driveVertexSource = s;

    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable   = true;
    blend.srcColor = QRhiGraphicsPipeline::SrcAlpha;
    blend.dstColor = QRhiGraphicsPipeline::OneMinusSrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::One;
    blend.dstAlpha = QRhiGraphicsPipeline::OneMinusSrcAlpha;

    // MULTI-MESH: le pipeline della superficie devono essere costruite sul
    // layout con DYNAMIC OFFSET, perche' e' quello che ricevono al draw (un
    // blocco UBO per parte di mesh). Il layout dichiarato alla pipeline e quello
    // passato a setShaderResources devono corrispondere, altrimenti il
    // comportamento dipende dall'API grafica.
    // Nota: le pipeline dello sfondo (m_bgPipeline) e del ray marching restano
    // sul binding statico bindings, che non ha parti.
    ensureDynamicBindings(o, o.surfaceTexture ? o.surfaceTexture : m_dummyTexture);
    QRhiShaderResourceBindings *surfaceBindings = o.bindingsDyn ? o.bindingsDyn : o.bindings;

    // --- 1. PIPELINE OPACO (Klein perfetta, Bordi nascosti) ---
    o.pipelineOpaque = rhi()->newGraphicsPipeline();
    o.pipelineOpaque->setVertexInputLayout(inputLayout);
    o.pipelineOpaque->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
    o.pipelineOpaque->setSampleCount(renderTarget()->sampleCount());
    o.pipelineOpaque->setDepthTest(true);
    o.pipelineOpaque->setDepthWrite(true); // SCRITTURA ATTIVA
    o.pipelineOpaque->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    o.pipelineOpaque->setCullMode(QRhiGraphicsPipeline::None); // DISEGNA TUTTO INSIEME
    o.pipelineOpaque->setTargetBlends({ blend });
    o.pipelineOpaque->setShaderResourceBindings(surfaceBindings);
    o.pipelineOpaque->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());

    if (!o.pipelineOpaque->create()) {
        qWarning() << "buildPipeline: create() opaque fallita.";
        delete o.pipelineOpaque; o.pipelineOpaque = nullptr;
    }

    // --- 2. PIPELINE TRASPARENTE: FACCE POSTERIORI (Passata 1) ---
    o.pipelineTranspBack = rhi()->newGraphicsPipeline();
    o.pipelineTranspBack->setVertexInputLayout(inputLayout);
    o.pipelineTranspBack->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
    o.pipelineTranspBack->setSampleCount(renderTarget()->sampleCount());
    o.pipelineTranspBack->setDepthTest(true);
    o.pipelineTranspBack->setDepthWrite(false); // SCRITTURA SPENTA
    o.pipelineTranspBack->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    o.pipelineTranspBack->setCullMode(QRhiGraphicsPipeline::Front); // NASCONDE IL FRONTE
    o.pipelineTranspBack->setTargetBlends({ blend });
    o.pipelineTranspBack->setShaderResourceBindings(surfaceBindings);
    o.pipelineTranspBack->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());

    if (!o.pipelineTranspBack->create()) {
        qWarning() << "buildPipeline: create() transpBack fallita.";
        delete o.pipelineTranspBack; o.pipelineTranspBack = nullptr;
    }

    // --- 3. PIPELINE TRASPARENTE: FACCE ANTERIORI (Passata 2) ---
    o.pipelineTranspFront = rhi()->newGraphicsPipeline();
    o.pipelineTranspFront->setVertexInputLayout(inputLayout);
    o.pipelineTranspFront->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
    o.pipelineTranspFront->setSampleCount(renderTarget()->sampleCount());
    o.pipelineTranspFront->setDepthTest(true);
    o.pipelineTranspFront->setDepthWrite(false); // SCRITTURA SPENTA
    o.pipelineTranspFront->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    o.pipelineTranspFront->setCullMode(QRhiGraphicsPipeline::Back); // NASCONDE IL RETRO
    o.pipelineTranspFront->setTargetBlends({ blend });
    o.pipelineTranspFront->setShaderResourceBindings(surfaceBindings);
    o.pipelineTranspFront->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());

    if (!o.pipelineTranspFront->create()) {
        qWarning() << "buildPipeline: create() transpFront fallita.";
        delete o.pipelineTranspFront; o.pipelineTranspFront = nullptr;
    }

    // --- PIPELINE WIREFRAME ---
    if (o.wireframePipeline) {
        delete o.wireframePipeline;
        o.wireframePipeline = nullptr;
    }
    if (o.wireQuadPipeline) {   // nasce dagli stessi sorgenti: si rifa' con loro
        delete o.wireQuadPipeline;
        o.wireQuadPipeline = nullptr;
        delete o.wireQuadDepthPipeline;
        o.wireQuadDepthPipeline = nullptr;
        o.wireQuadSerial = -1;
    }
    o.wireframePipeline = rhi()->newGraphicsPipeline();
    o.wireframePipeline->setTopology(QRhiGraphicsPipeline::Lines);

    // Assegna gli stessi identici layout e shader della mesh principale
    o.wireframePipeline->setVertexInputLayout(inputLayout);
    o.wireframePipeline->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
    o.wireframePipeline->setSampleCount(renderTarget()->sampleCount());
    o.wireframePipeline->setDepthTest(true);
    o.wireframePipeline->setDepthWrite(true);
    o.wireframePipeline->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
    o.wireframePipeline->setTargetBlends({ blend });
    o.wireframePipeline->setShaderResourceBindings(surfaceBindings);
    o.wireframePipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());

    if (!o.wireframePipeline->create()) {
        qWarning() << "buildPipeline: create() wireframe fallita.";
        delete o.wireframePipeline; o.wireframePipeline = nullptr;
    }

    // --- PIPELINE DEL BORDO: lo stato dell'opaca e della wireframe, col
    // fragment del bordo ---
    if (fsBorder.isValid()) {
        auto borderPipe = [&](bool lines, const char *what) -> QRhiGraphicsPipeline * {
            QRhiGraphicsPipeline *p = rhi()->newGraphicsPipeline();
            if (lines) p->setTopology(QRhiGraphicsPipeline::Lines);
            p->setVertexInputLayout(inputLayout);
            p->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fsBorder } });
            p->setSampleCount(renderTarget()->sampleCount());
            p->setDepthTest(true);
            p->setDepthWrite(true);
            p->setDepthOp(QRhiGraphicsPipeline::LessOrEqual);
            p->setCullMode(QRhiGraphicsPipeline::None);
            p->setTargetBlends({ blend });
            p->setShaderResourceBindings(surfaceBindings);
            p->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
            if (!p->create()) {
                qWarning() << "buildPipeline: create()" << what << "del bordo fallita.";
                delete p;
                p = nullptr;
            }
            return p;
        };
        o.borderPipelineOpaque = borderPipe(false, "opaca");
        o.borderPipelineWire = borderPipe(true, "wireframe");
    }
}

void GLWidget::initBackgroundShader() {
    if (m_bgVbo) return;

    m_bgVbo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::VertexBuffer, 6 * sizeof(Vertex));
    m_bgVbo->create();

    if (!m_bgUbo) {
        m_bgUbo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(UboData));
        m_bgUbo->create();
    }

    m_bgBindings = rhi()->newShaderResourceBindings();
    m_bgBindings->setBindings({
        // CORREZIONE: Usa m_bgUbo invece di ubo!
        QRhiShaderResourceBinding::uniformBuffer(0, QRhiShaderResourceBinding::VertexStage | QRhiShaderResourceBinding::FragmentStage, m_bgUbo),
        QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage, m_dummyTexture, m_sampler)
    });
    m_bgBindings->create();
}

// --- Texture Utilities ---

void GLWidget::createDummyTexture(QRhiCommandBuffer *cb) {
    if (!rhi()) return;

    // Texture "tappabuchi" per lo slot sampler quando nessuna immagine e'
    // caricata. Era 1x1 e non veniva MAI riempita: il contenuto restava
    // indefinito (in pratica zeri = NERO OPACO). Finche' serviva solo a
    // occupare il binding non dava fastidio, ma gli script che campionano
    // iChannel0 davvero -- quelli di "Animated Images", che rimostrano
    // l'immagine caricata -- leggevano quel nero e la mesh diventava nera,
    // senza alcun errore.
    // Ora e' una SCACCHIERA vera: e' il fallback che l'utente si aspetta e
    // dice a colpo d'occhio "nessuna immagine caricata".
    // Nota: NON e' il rimedio del caso "mesh senza texture propria" (vedi
    // createFragmentShaderSource), che si risolve nel codice generato con
    // `return vec3(1.0)` e non dipende dal contenuto di questa texture.
    // Colori: il VERDE di default del progetto (0.20, 0.80, 0.20 -> 51,204,51,
    // lo stesso del colore di default della superficie e del Colore 1 della
    // scacchiera di default) e il nero del Colore 2. Cosi' il fallback ha
    // l'aspetto di casa invece del bianco/nero generico.
    const int kDummySize = 64;   // 8 celle da 8 px
    const int kDummyCell = 8;
    QImage checker(kDummySize, kDummySize, QImage::Format_RGBA8888);
    for (int y = 0; y < kDummySize; ++y) {
        QRgb *row = reinterpret_cast<QRgb *>(checker.scanLine(y));
        for (int x = 0; x < kDummySize; ++x) {
            const bool light = ((x / kDummyCell) + (y / kDummyCell)) % 2 == 0;
            row[x] = light ? qRgba(51, 204, 51, 255) : qRgba(0, 0, 0, 255);
        }
    }

    m_dummyTexture = rhi()->newTexture(QRhiTexture::RGBA8, checker.size(), 1);
    m_dummyTexture->create();

    // L'upload va accodato in un batch e sottomesso: create() alloca soltanto.
    // Senza questo la scacchiera resterebbe scritta solo lato CPU e la texture
    // continuerebbe a leggere nero, cioe' il bug di partenza.
    // Il command buffer arriva da initialize(cb): QRhiWidget non espone alcun
    // commandBuffer(), l'unico modo di sottomettere e' passarlo qui.
    if (cb) {
        QRhiResourceUpdateBatch *batch = rhi()->nextResourceUpdateBatch();
        // Variante QImage (non puntatore+size): QImage e' implicitly shared e
        // viene tenuta per valore dalla descrizione, quindi i pixel restano
        // validi anche se 'checker' e' locale a questa funzione.
        batch->uploadTexture(m_dummyTexture,
                             QRhiTextureUploadDescription(
                                 QRhiTextureUploadEntry(0, 0,
                                     QRhiTextureSubresourceUploadDescription(checker))));
        cb->resourceUpdate(batch);
    }

    // Crea le regole di lettura per l'immagine
    m_sampler = rhi()->newSampler(QRhiSampler::Linear,
                                  QRhiSampler::Linear,
                                  QRhiSampler::None,
                                  QRhiSampler::Repeat,
                                  QRhiSampler::Repeat);
    m_sampler->create();
}

// --- Math & Projections ---

QVector3D GLWidget::projectPoint4Dto3D(const QVector4D& p) {
    // 1. Ortogonale Pura
    if (projectionMode == 0) {
        return p.toVector3D();
    }
    // 2. Stereografica Pura (Polo fissato sull'asse W)
    else if (projectionMode == 2) {
        float r = p.length();
        if (r < 0.0001f) return QVector3D(0, 0, 0);

        // 1. Curviamo lo spazio normalizzando il punto sulla sfera 4D
        QVector4D pNorm = p / r;

        // 2. Proiettiamo dal "Polo Nord" (W = 1.0)
        float denom = 1.0f - pNorm.w();
        if (denom < 0.05f) denom = 0.05f; // Evita esplosioni matematiche al polo

        // 3. Ripristiniamo la scala (r) ammorbidita (* 0.5) per il 3D
        return pNorm.toVector3D() * (r / denom);
    }

    // 3. Prospettiva Centrale (Camera Pinhole 4D)
    float distW = m_observerPos.w() - p.w();
    if (std::abs(distW) < 0.01f) {
        return p.toVector3D();
    }

    float wFactor = m_observerPos.w() / distW;
    float x = m_observerPos.x() + (p.x() - m_observerPos.x()) * wFactor;
    float y = m_observerPos.y() + (p.y() - m_observerPos.y()) * wFactor;
    float z = m_observerPos.z() + (p.z() - m_observerPos.z()) * wFactor;

    return QVector3D(x, y, z);
}
