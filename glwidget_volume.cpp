// glwidget_volume.cpp - GLWidget: IL VOLUME DELLA SCENA. Gas luminoso e polvere
// che riempiono lo spazio di una scena 3D (nebulose, l'alone di una stella):
// un campo fissato all'ambiente, con la parallasse quando la camera vola, in
// cui gli oggetti sono immersi -- il gas fra la camera e un oggetto lo vela,
// quello dietro resta nascosto. Decisione dell'utente, 2026-12-05.
// Parte della classe GLWidget divisa per argomento, come glwidget_drive.cpp.
//
// COME SI DISEGNA (tre pezzi):
//  1. LA GRIGLIA DEL GAS (compute, prima del main pass). Il tronco di vista
//     diviso in celle ("froxel"): tilePx pixel di lato sullo schermo e kSlices
//     fette in profondita', a passo esponenziale fra near e la portata (Reach).
//     Una invocazione per colonna: cammina dalla camera verso il fondo,
//     valuta la funzione del volume al centro di ogni fetta e ACCUMULA luce
//     (S) e trasparenza (T) dalla camera fino alla fine di quella fetta. La
//     texture 3D tiene (S, T) per fetta: cio' che il gas aggiunge e quanto
//     lascia passare di cio' che sta oltre, fino a quella profondita'.
//  2. LA SCENA in un render target proprio: la stessa texture colore della
//     vista (QRhiWidget::colorTexture) e una profondita' che si puo' leggere
//     (m_vol.depth). Sfondo, opachi e reticolo con le loro pipeline: il render
//     pass e' compatibile con quello della vista (stessi formati).
//  3. LA COMPOSIZIONE (un passo a tutto schermo, senza profondita'): per ogni
//     pixel la profondita' dell'opaco, da li' la fetta e il valore della
//     griglia, e il colore diventa S + T * colore. Poi un terzo passo, con la
//     profondita' di nuovo attaccata, per trasparenti e linee.
// I trasparenti si disegnano dopo il gas: non ne sono velati (approssimazione
// detta all'utente). Il volume esiste solo nelle scene 3D (non 4D, H3, S3:
// quelle verranno dopo, scelta dell'utente).
#include "glwidget.h"
#include "tubecurvesampler.h"

#include <QDebug>
#include <QRegularExpression>
#include <algorithm>
#include <cmath>
#include <cstring>

namespace {

// Le fette in profondita' della griglia del gas.
constexpr int kSlices = 64;
// Il gruppo di lavoro del compute (8x8 colonne).
constexpr int kGroup = 8;

// IL BLOCCO UNIFORME DEL VOLUME, lo stesso per il compute e per la composizione
// (std140: matrici e vec4, nessun buco).
struct VolumeUbo {
    float sceneFromEye[16];   // occhio -> punto del volume (scena girata indietro, diviso Scale)
    float invProj[16];        // NDC (convenzione GL, prima di clipSpaceCorrMatrix) -> occhio
    float grid[4];            // colonne, righe, fette, verso di y (1 se y sale nel framebuffer)
    float range[4];           // profondita' della prima e dell'ultima fetta, ln(ultima/prima), 1/Scale
    float view[4];            // larghezza e altezza in pixel, inizio della dissolvenza, lato di una colonna a distanza 1 (in ortogonale: lato)
    float params[4];          // t, D, E, F
    float params2[4];         // A, B, C, S
    float col1[4];            // i due colori del dock
    float col2[4];
    float extra[4];           // densita' (Density), un pixel (angolo; in ortogonale lato), 1 in ortogonale, libera
};
static_assert(sizeof(VolumeUbo) == 256, "VolumeUbo: blocco std140 di 256 byte");

const char *kUboBlock =
    "layout(std140, binding = 0) uniform VolumeUBO {\n"
    "    mat4 sceneFromEye;\n"
    "    mat4 invProj;\n"
    "    vec4 grid;\n"
    "    vec4 range;\n"
    "    vec4 view;\n"
    "    vec4 params;\n"
    "    vec4 params2;\n"
    "    vec4 col1;\n"
    "    vec4 col2;\n"
    "    vec4 extra;\n"
    "} vu;\n";

// IL RAGGIO DI UN PUNTO DELLO SCHERMO (uv in 0..1, nel verso del framebuffer):
// a sul piano near, dir verso il far (dir.z < 0). Prospettiva e ortogonale
// insieme: sono due punti della proiezione inversa.
// LE FETTE IN PROFONDITA'. In prospettiva a passo esponenziale dalla camera
// alla portata; in ORTOGONALE a passo costante, dal piano della camera alla
// portata. L'ortogonale di solito disegna anche cio' che sta dietro quel piano
// (near = -far, vedi render()): col gas solo davanti, gli spigoli del reticolo
// dietro la camera restavano senza velo, righe nette sopra le nubi (segnalato
// dall'utente, 2026-12-05). Scelta dell'utente: col volume acceso l'ortogonale
// taglia al piano della camera, come la prospettiva (render(), near = 0), e il
// gas parte da li'. Le stelle in ortogonale hanno la grandezza in pixel di
// mondo, non in angolo: i raggi sono paralleli.
const char *kRayFunc =
    "bool vol_ortho() { return vu.extra.z > 0.5; }\n"
    "float vol_depthAt(float s) {\n"
    "    float f = s / vu.grid.z;\n"
    "    return vol_ortho() ? mix(vu.range.x, vu.range.y, f) : vu.range.x * exp(vu.range.z * f);\n"
    "}\n"
    "float vol_sliceOf(float z) {\n"
    "    return vol_ortho() ? (z - vu.range.x) / (vu.range.y - vu.range.x) * vu.grid.z\n"
    "                       : log(max(z, 1e-30) / vu.range.x) / vu.range.z * vu.grid.z;\n"
    "}\n"
    "void vol_eyeRay(vec2 uv, out vec3 a, out vec3 dir) {\n"
    "    vec2 ndc = vec2(uv.x * 2.0 - 1.0, vu.grid.w * (uv.y * 2.0 - 1.0));\n"
    "    vec4 n = vu.invProj * vec4(ndc, -1.0, 1.0);\n"
    "    vec4 f = vu.invProj * vec4(ndc, 1.0, 1.0);\n"
    "    a = n.xyz / n.w;\n"
    "    dir = f.xyz / f.w - a;\n"
    "}\n";

// CIO' CHE IL CODICE DEL VOLUME TROVA: il tempo e i cursori come nelle altre
// texture, i due colori, footprint (la grandezza della cella in quel punto,
// nelle unita' di p: sotto di essa i dettagli sfarfallano) e un rumore 3D.
const char *kPrelude =
    "float t; float A; float B; float C; float S; float D; float E; float F;\n"
    "vec3 u_col1; vec3 u_col2;\n"
    "float footprint;\n"
    "void vol_setGlobals() {\n"
    "    t = vu.params.x; D = vu.params.y; E = vu.params.z; F = vu.params.w;\n"
    "    A = vu.params2.x; B = vu.params2.y; C = vu.params2.z; S = vu.params2.w;\n"
    "    u_col1 = vu.col1.rgb; u_col2 = vu.col2.rgb;\n"
    "    footprint = 0.0;\n"
    "}\n"
    "float vol_hash(vec3 p) {\n"
    "    p = fract(p * 0.3183099 + vec3(0.71, 0.113, 0.419));\n"
    "    p *= 17.0;\n"
    "    return fract(p.x * p.y * p.z * (p.x + p.y + p.z));\n"
    "}\n"
    "// Rumore a valori, 0..1, liscio.\n"
    "float vol_noise(vec3 x) {\n"
    "    vec3 i = floor(x);\n"
    "    vec3 f = fract(x);\n"
    "    f = f * f * (3.0 - 2.0 * f);\n"
    "    return mix(mix(mix(vol_hash(i), vol_hash(i + vec3(1.0, 0.0, 0.0)), f.x),\n"
    "                   mix(vol_hash(i + vec3(0.0, 1.0, 0.0)), vol_hash(i + vec3(1.0, 1.0, 0.0)), f.x), f.y),\n"
    "               mix(mix(vol_hash(i + vec3(0.0, 0.0, 1.0)), vol_hash(i + vec3(1.0, 0.0, 1.0)), f.x),\n"
    "                   mix(vol_hash(i + vec3(0.0, 1.0, 1.0)), vol_hash(i + vec3(1.0, 1.0, 1.0)), f.x), f.y), f.z);\n"
    "}\n"
    "// Nuvole: ottave girate e raddoppiate, 0..1.\n"
    "float vol_fbm(vec3 p, int octaves) {\n"
    "    const mat3 m = mat3(0.00, 0.80, 0.60, -0.80, 0.36, -0.48, -0.60, -0.48, 0.64);\n"
    "    float s = 0.0;\n"
    "    float a = 0.5;\n"
    "    float w = 0.0;\n"
    "    for (int k = 0; k < octaves; ++k) {\n"
    "        s += a * vol_noise(p);\n"
    "        w += a;\n"
    "        p = m * p * 2.03;\n"
    "        a *= 0.5;\n"
    "    }\n"
    "    return s / max(w, 1e-6);\n"
    "}\n";

// IL VOLUME DI PROVA, finche' la libreria non ne da' uno: nuvole colorate.
const char *kTestVolume =
    "vec4 volume(vec3 p) {\n"
    "    float n = vol_fbm(p * 0.35, 5);\n"
    "    float dens = smoothstep(0.48, 0.75, n);\n"
    "    vec3 col = mix(u_col2, u_col1, vol_fbm(p * 0.2 + 7.0, 3));\n"
    "    return vec4(col * dens * 0.5, dens * 0.35);\n"
    "}\n";

// IL COMPUTE DELLA GRIGLIA: una colonna per invocazione, dalla camera al fondo.
// La fetta k va da z_k a z_k+1 (profondita' dell'occhio, a passo esponenziale);
// la funzione si valuta a meta'. Luce e assorbimento si integrano esatti
// dentro la fetta (emissione costante, densita' costante): S_loc = e (1 - tau)
// / sigma, tau = exp(-sigma L). Verso la portata la densita' si spegne, cosi'
// il bordo del volume non si vede.
const char *kComputeMain =
    "void main() {\n"
    "    ivec3 g = ivec3(vu.grid.xyz);\n"
    "    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "    if (xy.x >= g.x || xy.y >= g.y) return;\n"
    "    vol_setGlobals();\n"
    "    vec2 uv = (vec2(xy) + 0.5) / vec2(g.xy);\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "    float alongRay = length(dir) / max(-dir.z, 1e-6);\n"
    "    vec3 acc = vec3(0.0);\n"
    "    float T = 1.0;\n"
    "    float z0 = vu.range.x;\n"
    "    for (int k = 0; k < g.z; ++k) {\n"
    "        float z1 = vol_depthAt(float(k + 1));\n"
    "        float zm = 0.5 * (z0 + z1);\n"
    "        vec3 eyeP = a + dir * ((-zm - a.z) / dir.z);\n"
    "        vec3 p = (vu.sceneFromEye * vec4(eyeP, 1.0)).xyz;\n"
    "        float len = (z1 - z0) * alongRay * vu.range.w;\n"
    "        footprint = max(len, (vol_ortho() ? 1.0 : zm) * vu.view.w * vu.range.w);\n"
    "        vec4 v = volume(p);\n"
    "        float fade = vol_ortho() ? 1.0 - smoothstep(0.7 * vu.range.y, vu.range.y, abs(zm))\n"
    "                                 : 1.0 - smoothstep(vu.view.z, vu.range.y, zm);\n"
    "        float sigma = max(v.a, 0.0) * fade * vu.extra.x;\n"
    "        vec3 em = max(v.rgb, vec3(0.0)) * fade * vu.extra.x;\n"
    "        float tau = exp(-sigma * len);\n"
    "        vec3 sLoc = sigma > 1e-4 ? em * ((1.0 - tau) / sigma) : em * len;\n"
    "        acc += T * sLoc;\n"
    "        T *= tau;\n"
    "        imageStore(froxels, ivec3(xy, k), vec4(acc, T));\n"
    "        z0 = z1;\n"
    "    }\n"
    "}\n";

// LA COMPOSIZIONE: il triangolo a tutto schermo; la profondita' del pixel
// diventa la profondita' dell'occhio, e da li' la fetta (continua) della
// griglia. Il valore alla fine della fetta j sta nel texel j-1: fra due fette
// interpola la texture; prima della prima si va da (0, 1), il nulla, al texel
// 0. Il fondo (profondita' 1) prende la colonna intera.
const char *kCompositeVs =
    "#version 440\n"
    "void main() {\n"
    "    vec2 p = vec2(float((gl_VertexIndex << 1) & 2), float(gl_VertexIndex & 2));\n"
    "    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);\n"
    "}\n";

const char *kCompositeMain =
    "layout(location = 0) out vec4 fragColor;\n"
    "layout(binding = 1) uniform highp sampler2D depthTex;\n"
    "layout(binding = 2) uniform highp sampler3D froxels;\n"
    "vec4 vol_gasTo(vec2 uv, float z) {\n"
    "    if (z <= vu.range.x) return vec4(0.0, 0.0, 0.0, 1.0);\n"
    "    float s = min(vol_sliceOf(z), vu.grid.z);\n"
    "    vec4 v = texture(froxels, vec3(uv, (max(s, 1.0) - 0.5) / vu.grid.z));\n"
    "    if (s < 1.0) v = mix(vec4(0.0, 0.0, 0.0, 1.0), v, s);\n"
    "    return v;\n"
    "}\n"
    "#ifdef HAS_STARS\n"
    // LE STELLE: lungo il raggio del pixel, cella per cella (le celle intere di
    // p, Amanatides-Woo), fino all'opaco o alla portata delle stelle. In ogni
    // cella la stella del codice (star): un punto di luce di qualche pixel,
    // una sfera se la camera le va vicino, coi raggi di diffrazione se e'
    // brillante; velata dal gas che ha davanti. Alone e raggi restano entro
    // pochi centesimi di p dalla stella (le celle ne lasciano 0.15 di
    // margine: oltre la faccia della cella non si disegnerebbero), e la
    // stella sfuma in 0.1 attorno alla profondita' dell'opaco: una stella a
    // filo di una superficie, col taglio netto, dava un lembo d'alone col
    // bordo sulla linea in cui la superficie passa alla sua distanza. Calcolate per pixel, non
    // campionate a passi: nitide a ogni risoluzione, senza sfarfallio.
    "vec3 vol_stars(vec2 uv, vec3 a, vec3 dir, float zMax) {\n"
    "    float alongRay = length(dir) / max(-dir.z, 1e-6);\n"
    "    float pPerDepth = alongRay * vu.range.w;\n"
    "    float zNear = vol_ortho() ? vu.range.x : -a.z;\n"
    "    vec3 ro = (vu.sceneFromEye * vec4(a + dir * ((-zNear - a.z) / dir.z), 1.0)).xyz;\n"
    "    vec3 rd = normalize(mat3(vu.sceneFromEye) * dir);\n"
    "    float reach = vol_ortho() ? min((vu.range.y - vu.range.x) * vu.range.w, 150.0)\n"
    "                              : min(vu.range.y * vu.range.w, 100.0);\n"
    "    float sOpaque = (min(zMax, 1e20) - zNear) * pPerDepth;\n"
    "    float sMax = min(sOpaque + 0.1, reach);\n"
    "    if (sMax <= 0.0) return vec3(0.0);\n"
    "    float pix = vu.extra.y;\n"
    "    vec3 right = normalize(mat3(vu.sceneFromEye) * vec3(1.0, 0.0, 0.0));\n"
    "    vec3 up = normalize(mat3(vu.sceneFromEye) * vec3(0.0, 1.0, 0.0));\n"
    "    vec3 cell = floor(ro);\n"
    "    vec3 st = vec3(rd.x < 0.0 ? -1.0 : 1.0, rd.y < 0.0 ? -1.0 : 1.0, rd.z < 0.0 ? -1.0 : 1.0);\n"
    "    vec3 tDelta = 1.0 / max(abs(rd), vec3(1e-6));\n"
    "    vec3 tMax = (st * (cell - ro) + st * 0.5 + 0.5) * tDelta;\n"
    "    vec3 light = vec3(0.0);\n"
    "    for (int i = 0; i < 160; ++i) {\n"
    "        vec3 pos = vec3(0.5);\n"
    "        vec3 col = vec3(1.0);\n"
    "        float b = star(cell, pos, col);\n"
    "        if (b > 0.0) {\n"
    "            vec3 w = cell + clamp(pos, 0.0, 1.0) - ro;\n"
    "            float along = dot(w, rd);\n"
    "            if (along > 1e-3 && along < sMax) {\n"
    "                vec3 off = w - rd * along;\n"
    "                float perPixel = vol_ortho() ? pix * vu.range.w : along * pix;\n"
    "                float px = length(off) / perPixel;\n"
    "                float size = max(0.75 + 0.5 * sqrt(b), 0.03 * sqrt(b) / perPixel);\n"
    "                float core = exp(-0.5 * px * px / (size * size));\n"
    "                float halo = 0.12 * exp(-px / min(2.5 * size, 0.04 / perPixel));\n"
    "                float dx = abs(dot(off, right)) / perPixel;\n"
    "                float dy = abs(dot(off, up)) / perPixel;\n"
    "                float spikes = 0.5 * max(b - 1.0, 0.0)\n"
    "                             * (exp(-dy / 0.7 - dx / min(6.0 * size, 0.1 / perPixel))\n"
    "                                + exp(-dx / 0.7 - dy / min(6.0 * size, 0.1 / perPixel)));\n"
    "                float fade = vol_ortho()\n"
    "                    ? 1.0 - smoothstep(0.7 * vu.range.y, vu.range.y, abs(zNear + along / pPerDepth))\n"
    "                    : 1.0 - smoothstep(0.6 * reach, reach, along);\n"
    "                float T = vol_gasTo(uv, zNear + along / pPerDepth).a;\n"
    "                float seen = smoothstep(along - 0.1, along + 0.1, sOpaque);\n"
    "                light += col * b * (core + halo + spikes) * fade * T * seen;\n"
    "            }\n"
    "        }\n"
    "        if (min(tMax.x, min(tMax.y, tMax.z)) > sMax) break;\n"
    "        if (tMax.x < tMax.y && tMax.x < tMax.z) { tMax.x += tDelta.x; cell.x += st.x; }\n"
    "        else if (tMax.y < tMax.z) { tMax.y += tDelta.y; cell.y += st.y; }\n"
    "        else { tMax.z += tDelta.z; cell.z += st.z; }\n"
    "    }\n"
    "    return light;\n"
    "}\n"
    "#endif\n"
    "void main() {\n"
    "    vec2 uv = gl_FragCoord.xy / vu.view.xy;\n"
    "    float d = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;\n"
    "    float z = 1e30;\n"
    "    if (d < 1.0) {\n"
    "        vec2 ndc = vec2(uv.x * 2.0 - 1.0, vu.grid.w * (uv.y * 2.0 - 1.0));\n"
    "        vec4 e = vu.invProj * vec4(ndc, 2.0 * d - 1.0, 1.0);\n"
    "        z = -e.z / e.w;\n"
    "    }\n"
    "    vec4 gas = vol_gasTo(uv, z);\n"
    "    vec3 col = gas.rgb;\n"
    "#ifdef HAS_STARS\n"
    "    vol_setGlobals();\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "    col += vol_stars(uv, a, dir, z);\n"
    "#endif\n"
    "    fragColor = vec4(col, gas.a);\n"
    "}\n";

template <typename T>
void dropResource(T *&r)
{
    delete r;
    r = nullptr;
}

} // namespace

bool GLWidget::volumeShown() const
{
    return m_vol.enabled && m_scene3D && !curvedSpace() && !m_isFlatView && !m_vol.failed;
}

void GLWidget::setVolumeEnabled(bool on)
{
    if (m_vol.enabled == on) return;
    m_vol.enabled = on;
    if (on) m_vol.failed = false;
    update();
}

void GLWidget::setVolumeCode(const QString &code)
{
    if (m_vol.code == code) return;
    m_vol.code = code;
    m_vol.failed = false;
    m_vol.programsBuiltFor.clear();   // i programmi si rifanno al prossimo frame
    update();
}

void GLWidget::setVolumeColors(const QColor &c1, const QColor &c2)
{
    m_vol.col1 = QVector3D(c1.redF(), c1.greenF(), c1.blueF());
    m_vol.col2 = QVector3D(c2.redF(), c2.greenF(), c2.blueF());
    update();
}

void GLWidget::setVolumeScale(float scale)
{
    m_vol.scale = std::max(scale, 1e-3f);
    update();
}

void GLWidget::setVolumeReach(float reach)
{
    m_vol.reach = std::max(reach, 0.1f);
    update();
}

void GLWidget::setVolumeTilePixels(int px)
{
    m_vol.tilePx = std::clamp(px, 1, 32);
    update();
}

void GLWidget::setVolumeDensity(float density)
{
    m_vol.density = std::max(density, 0.0f);
    update();
}

int GLWidget::volumeTileForQuality(int quality)
{
    static const int tiles[kVolumeQualityMax] = { 12, 8, 6, 4, 3, 2 };
    return tiles[std::clamp(quality, 1, kVolumeQualityMax) - 1];
}

int GLWidget::defaultVolumeQuality()
{
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    return 2;
#else
    return 4;
#endif
}

void GLWidget::setVolumeAnimating(bool animating)
{
    m_vol.animating = animating;
    if (animating && m_animTimer && !m_animTimer->isActive()) {
        m_surfaceTimer.restart();   // azzera la base del dt: niente salti
        m_animTimer->start();
    }
}

bool GLWidget::validateVolumeCode(const QString &code, QString *error)
{
    if (error) error->clear();
    if (!rhi()) return true;   // nessuna GPU ancora: lo dira' il primo fotogramma
    // I compute dalla funzione dei compute (GLSL 430/ES 310 in su, la
    // precisione di ES): bakeShader chiede anche ES 300 e GLSL 410, che i
    // compute non hanno, e su Linux (OpenGL) la compilazione falliva
    // ("ESSL 3.10 required", segnalato dall'utente 2026-12-05).
    QShader cs;
    if (!TubeCurveSampler::bakeCompute(rhi(), volumeSource(true, code), &cs, error)) return false;
    // La composizione: col codice dentro se ha le stelle.
    const QShader fs = bakeShader(volumeSource(false, code).toUtf8(), QShader::FragmentStage);
    if (!fs.isValid()) {
        if (error) *error = m_lastCompilationError;
        return false;
    }
    return true;
}

// IL SORGENTE DI UN PROGRAMMA DEL VOLUME: il blocco, il raggio, cio' che il
// codice trova, il codice (quello della libreria o la prova), il main.
QString GLWidget::volumeSource(bool compute, const QString &userCode) const
{
    const QString code = userCode.trimmed().isEmpty() ? QString::fromLatin1(kTestVolume) : userCode;
    QString src = QStringLiteral("#version 450\n");
    if (compute) {
        src += QStringLiteral("layout(local_size_x = %1, local_size_y = %1, local_size_z = 1) in;\n").arg(kGroup);
    }
    src += QString::fromLatin1(kUboBlock);
    if (compute) src += QStringLiteral("layout(binding = 1, rgba16f) uniform writeonly highp image3D froxels;\n");
    src += QString::fromLatin1(kRayFunc);
    if (compute) {
        src += QString::fromLatin1(kPrelude);
        src += QStringLiteral("// ---- il codice del volume ----\n") + code + QStringLiteral("\n// ----\n");
        src += QString::fromLatin1(kComputeMain);
    } else {
        // Le stelle, se il codice le da' (float star(vec3 cell, out vec3 pos,
        // out vec3 color)): la composizione ha anche il codice.
        static const QRegularExpression starRe(QStringLiteral("\\bfloat\\s+star\\s*\\("));
        if (code.contains(starRe)) {
            src += QStringLiteral("#define HAS_STARS 1\n");
            src += QString::fromLatin1(kPrelude);
            src += QStringLiteral("// ---- il codice del volume ----\n") + code + QStringLiteral("\n// ----\n");
        }
        src += QString::fromLatin1(kCompositeMain);
    }
    return src;
}

void GLWidget::releaseVolumeResources()
{
    dropResource(m_vol.compute);
    dropResource(m_vol.computeSrb);
    dropResource(m_vol.composite);
    dropResource(m_vol.compositeSrb);
    dropResource(m_vol.rtScene);
    dropResource(m_vol.rtCompose);
    dropResource(m_vol.rtRest);
    dropResource(m_vol.rpScene);
    dropResource(m_vol.rpCompose);
    dropResource(m_vol.rpRest);
    dropResource(m_vol.depth);
    dropResource(m_vol.froxels);
    dropResource(m_vol.ubo);
    dropResource(m_vol.linear);
    dropResource(m_vol.nearest);
    m_vol.targetsFor = nullptr;
    m_vol.targetsSize = QSize();
    m_vol.gridSize = QSize();
    m_vol.programsBuiltFor.clear();
}

// I RENDER TARGET DELLA SCENA COL VOLUME, sulla texture colore della vista:
// la scena (colore + profondita' leggibile, pulite), la composizione (solo
// colore, conservato) e il resto (colore e profondita' conservati). La
// profondita' prende il primo formato con cui il render pass resta
// compatibile con quello della vista, cosi' gli oggetti usano le loro pipeline.
bool GLWidget::ensureVolumeTargets(const QSize &size)
{
    QRhiTexture *color = colorTexture();
    if (!color) return false;
    if (m_vol.targetsFor == color && m_vol.targetsSize == size && m_vol.rtScene) return true;
    dropResource(m_vol.rtScene);
    dropResource(m_vol.rtCompose);
    dropResource(m_vol.rtRest);
    dropResource(m_vol.rpScene);
    dropResource(m_vol.rpCompose);
    dropResource(m_vol.rpRest);
    dropResource(m_vol.depth);
    dropResource(m_vol.compositeSrb);
    dropResource(m_vol.composite);   // il suo render pass cambia
    m_vol.programsBuiltFor.clear();

    QRhiRenderPassDescriptor *viewRp = renderTarget() ? renderTarget()->renderPassDescriptor() : nullptr;
    if (!viewRp) return false;
    for (QRhiTexture::Format fmt : { QRhiTexture::D24S8, QRhiTexture::D32FS8, QRhiTexture::D32F, QRhiTexture::D24 }) {
        if (!rhi()->isTextureFormatSupported(fmt)) continue;
        QRhiTexture *depth = rhi()->newTexture(fmt, size, 1, QRhiTexture::RenderTarget);
        if (!depth->create()) {
            delete depth;
            continue;
        }
        QRhiTextureRenderTargetDescription desc{ QRhiColorAttachment(color) };
        desc.setDepthTexture(depth);
        QRhiTextureRenderTarget *rt = rhi()->newTextureRenderTarget(desc);
        QRhiRenderPassDescriptor *rp = rt->newCompatibleRenderPassDescriptor();
        rt->setRenderPassDescriptor(rp);
        if (rt->create() && rp->isCompatible(viewRp)) {
            m_vol.depth = depth;
            m_vol.rtScene = rt;
            m_vol.rpScene = rp;
            break;
        }
        delete rt;
        delete rp;
        delete depth;
    }
    if (!m_vol.depth) {
        qWarning() << "Volume: nessun formato di profondita' compatibile col render pass della vista";
        return false;
    }

    {
        QRhiTextureRenderTarget *rt = rhi()->newTextureRenderTarget(
            QRhiTextureRenderTargetDescription{ QRhiColorAttachment(color) },
            QRhiTextureRenderTarget::PreserveColorContents);
        QRhiRenderPassDescriptor *rp = rt->newCompatibleRenderPassDescriptor();
        rt->setRenderPassDescriptor(rp);
        if (!rt->create()) {
            delete rt;
            delete rp;
            return false;
        }
        m_vol.rtCompose = rt;
        m_vol.rpCompose = rp;
    }
    {
        QRhiTextureRenderTargetDescription desc{ QRhiColorAttachment(color) };
        desc.setDepthTexture(m_vol.depth);
        QRhiTextureRenderTarget *rt = rhi()->newTextureRenderTarget(
            desc, QRhiTextureRenderTarget::PreserveColorContents
                  | QRhiTextureRenderTarget::PreserveDepthStencilContents);
        QRhiRenderPassDescriptor *rp = rt->newCompatibleRenderPassDescriptor();
        rt->setRenderPassDescriptor(rp);
        if (!rt->create() || !rp->isCompatible(viewRp)) {
            delete rt;
            delete rp;
            return false;
        }
        m_vol.rtRest = rt;
        m_vol.rpRest = rp;
    }
    m_vol.targetsFor = color;
    m_vol.targetsSize = size;
    return true;
}

// LA GRIGLIA DEL GAS (texture 3D, una colonna ogni tilePx pixel) e i programmi.
bool GLWidget::ensureVolumeGrid(const QSize &outputSize)
{
    const QSize grid((outputSize.width() + m_vol.tilePx - 1) / m_vol.tilePx,
                     (outputSize.height() + m_vol.tilePx - 1) / m_vol.tilePx);
    if (!m_vol.ubo) {
        m_vol.ubo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(VolumeUbo));
        if (!m_vol.ubo->create()) return false;
    }
    if (!m_vol.linear) {
        m_vol.linear = rhi()->newSampler(QRhiSampler::Linear, QRhiSampler::Linear, QRhiSampler::None,
                                         QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge,
                                         QRhiSampler::ClampToEdge);
        if (!m_vol.linear->create()) return false;
    }
    if (!m_vol.nearest) {
        m_vol.nearest = rhi()->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                          QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge);
        if (!m_vol.nearest->create()) return false;
    }
    if (m_vol.gridSize != grid || !m_vol.froxels) {
        dropResource(m_vol.froxels);
        dropResource(m_vol.computeSrb);
        dropResource(m_vol.compositeSrb);
        m_vol.froxels = rhi()->newTexture(QRhiTexture::RGBA16F, grid.width(), grid.height(), kSlices, 1,
                                          QRhiTexture::ThreeDimensional | QRhiTexture::UsedWithLoadStore);
        if (!m_vol.froxels->create()) {
            dropResource(m_vol.froxels);
            return false;
        }
        m_vol.gridSize = grid;
    }
    using B = QRhiShaderResourceBinding;
    if (!m_vol.computeSrb) {
        m_vol.computeSrb = rhi()->newShaderResourceBindings();
        m_vol.computeSrb->setBindings({ B::uniformBuffer(0, B::ComputeStage, m_vol.ubo),
                                        B::imageStore(1, B::ComputeStage, m_vol.froxels, 0) });
        if (!m_vol.computeSrb->create()) return false;
        dropResource(m_vol.compute);
        m_vol.programsBuiltFor.clear();
    }
    if (!m_vol.compositeSrb) {
        m_vol.compositeSrb = rhi()->newShaderResourceBindings();
        m_vol.compositeSrb->setBindings({ B::uniformBuffer(0, B::FragmentStage, m_vol.ubo),
                                          B::sampledTexture(1, B::FragmentStage, m_vol.depth, m_vol.nearest),
                                          B::sampledTexture(2, B::FragmentStage, m_vol.froxels, m_vol.linear) });
        if (!m_vol.compositeSrb->create()) return false;
        dropResource(m_vol.composite);
        m_vol.programsBuiltFor.clear();
    }

    // I programmi: una volta per codice (e quando le risorse cambiano). Un
    // codice che non compila spegne il volume finche' non cambia.
    const QString key = m_vol.code + QStringLiteral("|%1").arg(quintptr(m_vol.rpCompose));
    if (m_vol.programsBuiltFor == key && m_vol.compute && m_vol.composite) return true;
    dropResource(m_vol.compute);
    dropResource(m_vol.composite);
    QShader cs;
    if (!TubeCurveSampler::bakeCompute(rhi(), volumeSource(true, m_vol.code), &cs, &m_vol.error)) {
        qWarning().noquote() << "Volume: il codice non compila:" << m_vol.error;
        m_vol.failed = true;
        return false;
    }
    m_vol.compute = rhi()->newComputePipeline();
    m_vol.compute->setShaderStage({ QRhiShaderStage::Compute, cs });
    m_vol.compute->setShaderResourceBindings(m_vol.computeSrb);
    if (!m_vol.compute->create()) {
        dropResource(m_vol.compute);
        m_vol.failed = true;
        return false;
    }
    const QShader vs = bakeShader(QByteArray(kCompositeVs), QShader::VertexStage);
    const QShader fs = bakeShader(volumeSource(false, m_vol.code).toUtf8(), QShader::FragmentStage);
    if (!vs.isValid() || !fs.isValid()) {
        m_vol.failed = true;
        return false;
    }
    // S + T * dst: il colore del gas si somma, la sua trasparenza moltiplica
    // cio' che c'e'. L'alfa della vista resta com'e'.
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::SrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::Zero;
    blend.dstAlpha = QRhiGraphicsPipeline::One;
    m_vol.composite = rhi()->newGraphicsPipeline();
    m_vol.composite->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
    m_vol.composite->setSampleCount(1);
    m_vol.composite->setDepthTest(false);
    m_vol.composite->setDepthWrite(false);
    m_vol.composite->setCullMode(QRhiGraphicsPipeline::None);
    m_vol.composite->setTargetBlends({ blend });
    m_vol.composite->setShaderResourceBindings(m_vol.compositeSrb);
    m_vol.composite->setRenderPassDescriptor(m_vol.rpCompose);
    if (!m_vol.composite->create()) {
        dropResource(m_vol.composite);
        m_vol.failed = true;
        return false;
    }
    m_vol.programsBuiltFor = key;
    m_vol.error.clear();
    return true;
}

// PRIMA DEL MAIN PASS: le risorse, il blocco uniforme e la griglia del gas.
// false = niente volume in questo fotogramma (il main pass resta quello di sempre).
bool GLWidget::renderVolumeGrid(QRhiCommandBuffer *cb, const QSize &outputSize,
                                QRhiResourceUpdateBatch *&updates, const UboData &env)
{
    if (!volumeShown() || outputSize.isEmpty()) return false;
    if (!rhi()->isFeatureSupported(QRhi::Compute) || !rhi()->isFeatureSupported(QRhi::ThreeDimensionalTextures)) {
        m_vol.failed = true;
        return false;
    }
    if (!ensureVolumeTargets(outputSize) || !ensureVolumeGrid(outputSize)) return false;

    // Il punto del volume: l'occhio riportato nel mondo, poi indietro della
    // rotazione della scena (il volume e' fissato all'ambiente, come il
    // reticolo: prepareFlatLattice), diviso la scala delle strutture.
    QMatrix4x4 world;
    world.rotate(m_sceneRotation.rotation);
    QMatrix4x4 sceneFromEye;
    sceneFromEye.scale(1.0f / m_vol.scale);
    sceneFromEye *= world.inverted() * m_view.inverted();

    const float nearZ = std::min(0.02f * m_vol.scale, 0.05f * m_vol.reach);
    const float farZ = std::max(m_vol.reach, nearZ * 2.0f);
    const float tanHalf = std::tan(effectiveCameraFov() * 0.5f * float(M_PI) / 180.0f);
    // IN ORTOGONALE le fette dal piano della camera (dove render() taglia, col
    // volume) alla portata, e la mezza altezza della finestra
    // (m_projection(1,1) = 1 / mezza altezza) per la grandezza dei pixel.
    const bool ortho = projectionMode == Ortho4D;
    const float orthoHalfH = std::abs(m_projection(1, 1)) > 1e-12f ? 1.0f / std::abs(m_projection(1, 1)) : 1.0f;

    VolumeUbo u;
    std::memset(&u, 0, sizeof(u));
    std::memcpy(u.sceneFromEye, sceneFromEye.constData(), sizeof(u.sceneFromEye));
    const QMatrix4x4 invProj = m_projection.inverted();
    std::memcpy(u.invProj, invProj.constData(), sizeof(u.invProj));
    u.grid[0] = float(m_vol.gridSize.width());
    u.grid[1] = float(m_vol.gridSize.height());
    u.grid[2] = float(kSlices);
    u.grid[3] = rhi()->isYUpInFramebuffer() ? 1.0f : -1.0f;
    u.range[0] = ortho ? 0.0f : nearZ;
    u.range[1] = farZ;
    u.range[2] = ortho ? 0.0f : std::log(farZ / nearZ);
    u.range[3] = 1.0f / m_vol.scale;
    u.view[0] = float(outputSize.width());
    u.view[1] = float(outputSize.height());
    u.view[2] = 0.7f * farZ;
    u.view[3] = 2.0f * (ortho ? orthoHalfH : tanHalf) / float(std::max(1, m_vol.gridSize.height()));
    // I cursori dell'ambiente, come lo sfondo.
    u.params[0] = kClockOrigin + m_vol.time;
    u.params[1] = env.mathParams2.x();
    u.params[2] = env.mathParams2.y();
    u.params[3] = env.mathParams2.z();
    u.params2[0] = env.mathParams.x();
    u.params2[1] = env.mathParams.y();
    u.params2[2] = env.mathParams.z();
    u.params2[3] = env.mathParams.w();
    u.col1[0] = m_vol.col1.x(); u.col1[1] = m_vol.col1.y(); u.col1[2] = m_vol.col1.z();
    u.col2[0] = m_vol.col2.x(); u.col2[1] = m_vol.col2.y(); u.col2[2] = m_vol.col2.z();
    u.extra[0] = m_vol.density;
    u.extra[1] = 2.0f * (ortho ? orthoHalfH : tanHalf) / float(std::max(1, outputSize.height()));   // un pixel (stelle)
    u.extra[2] = ortho ? 1.0f : 0.0f;
    if (!updates) updates = rhi()->nextResourceUpdateBatch();
    updates->updateDynamicBuffer(m_vol.ubo, 0, sizeof(u), &u);

    cb->beginComputePass(updates);
    updates = nullptr;
    cb->setComputePipeline(m_vol.compute);
    cb->setShaderResources(m_vol.computeSrb);
    cb->dispatch((m_vol.gridSize.width() + kGroup - 1) / kGroup, (m_vol.gridSize.height() + kGroup - 1) / kGroup, 1);
    cb->endComputePass();
    return true;
}

// DOPO GLI OPACHI: chiude il passo della scena, compone il gas, e riapre il
// passo per trasparenti e linee con colore e profondita' conservati.
void GLWidget::composeVolume(QRhiCommandBuffer *cb, const QSize &outputSize)
{
    cb->endPass();
    cb->beginPass(m_vol.rtCompose, QColor(0, 0, 0, 0), { 1.0f, 0 });
    cb->setGraphicsPipeline(m_vol.composite);
    cb->setViewport(QRhiViewport(0, 0, outputSize.width(), outputSize.height()));
    cb->setShaderResources(m_vol.compositeSrb);
    cb->draw(3);
    cb->endPass();
    cb->beginPass(m_vol.rtRest, QColor(0, 0, 0, 0), { 1.0f, 0 });
}
