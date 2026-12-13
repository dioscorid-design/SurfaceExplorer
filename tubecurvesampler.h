// tubecurvesampler.h - Campiona sulla GPU la curva asse di un tubo.
//
// Al Run il motore dei tubi sceglie, per ogni tubo, la direzione che orienta
// la sezione (lontana da tutte le tangenti) e se la curva si chiude: per farlo
// gli servono i punti della curva. Le equazioni del sotto-tab Tubes si
// valutano sulla CPU (exprtk); uno SCRIPT e' GLSL e la CPU non lo sa valutare.
// Qui lo si valuta sulla GPU con un compute shader che contiene la STESSA
// funzione della curva del vertex (GLWidget::tubeCurveFunction), e i punti
// tornano alla CPU. Stesso schema del flusso geodetico (GeodesicCalculator):
// frame offscreen, dispatch, lettura sincrona.
#ifndef TUBECURVESAMPLER_H
#define TUBECURVESAMPLER_H

#include <QString>
#include <QVector>
#include <QVector4D>
#include <rhi/qshaderbaker.h>

class QRhi;
class QRhiBuffer;
class QRhiResourceUpdateBatch;
struct QRhiReadbackResult;

class TubeCurveSampler
{
public:
    // Per ogni campione (u, mesh, t, meshes) di `params` restituisce in `out` il
    // punto (x, y, z, p) della curva. `constants` = A, B, C, D, E, F, s.
    // false = niente GPU, shader che non compila o lettura fallita (`error`).
    static bool sample(QRhi *rhi, const QString &curveFunction,
                       const QVector<QVector4D> &params, const float constants[7],
                       QVector<QVector4D> *out, QString *error = nullptr);

    // Compila un compute shader per il backend di `rhi` (tutti i backend, gli
    // stessi target del flusso geodetico, se `rhi` e' nullo), con la
    // precisione alta forzata nelle varianti GLSL ES. Lo usano anche il
    // trasporto della sezione dei tubi e i lati coperti del bordo (GLWidget).
    // Gli shader gia' compilati si riprendono dalla memoria.
    static bool bakeCompute(QRhi *rhi, const QString &source, QShader *shader, QString *error = nullptr)
    { return bakeStorage(rhi, source, QShader::ComputeStage, shader, error); }
    // Lo stesso per un altro stadio: un fragment che scrive in un buffer (e il
    // suo vertex, che in GLSL ES deve avere la stessa versione) chiede le
    // versioni dei compute, non quelle di GLWidget::bakeShader.
    static bool bakeStorage(QRhi *rhi, const QString &source, QShader::Stage stage, QShader *shader,
                            QString *error = nullptr);

    // LA LETTURA DI UN BUFFER SCRITTO DA UN COMPUTE: l'unico modo di farla. Su
    // OpenGL QRhi legge i buffer senza barriera (6.12: QRhiGles2,
    // GetBufferSubData), e su Linux/AMD tornavano a volte i dati di prima del
    // calcolo (trovato il 2026-12-12 con la sonda del volume; Metal e Vulkan
    // non ne soffrono). Davanti a una SCRITTURA la barriera la mette: prima di
    // leggere si scrivono gli ultimi kReadbackTail byte, che il buffer deve
    // avere in piu' e nessuno usa. Le texture la barriera ce l'hanno.
    static constexpr quint32 kReadbackTail = 16;
    static void readComputedBuffer(QRhiResourceUpdateBatch *batch, QRhiBuffer *buffer, quint32 size,
                                   QRhiReadbackResult *result);

    // Dei target di `all` tiene solo quelli che il backend di `rhi` legge:
    // MSL su Metal, SPIR-V su Vulkan, GLSL su OpenGL, HLSL su Direct3D. Ogni
    // target in piu' e' una traduzione di SPIRV-Cross che nessuno usa (fino a
    // 8 per shader). `rhi` nullo o backend sconosciuto: tutti, come prima.
    static QList<QShaderBaker::GeneratedShader> targetsForBackend(QRhi *rhi,
                                                                  const QList<QShaderBaker::GeneratedShader> &all);
};

#endif // TUBECURVESAMPLER_H
