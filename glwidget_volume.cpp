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
// detta all'utente).
//
// NELLE SCENE CURVE, H3 e S3 (scelte dell'utente, 2026-12-06). Solo nelle
// viste da dentro (H3 Perspective e Wide, S3 Perspective): da fuori si guarda
// il modello, e il gas non si disegna. I raggi di luce sono geodetiche: la
// griglia cammina lungo la geodetica di ogni colonna (VOL_CURVED), le fette
// sono distanze lungo il raggio (non profondita' dell'occhio), e la
// composizione legge dalla profondita' della scena la distanza dell'opaco
// lungo il raggio (com'e' scritta dagli shader: in H3 un punto a d / (1 + d)
// sul raggio, hyperbolicPerspectiveClip; in S3 la distanza stessa,
// sphericalClip). IL PUNTO p della funzione: in H3 le coordinate delle
// posizioni degli oggetti (la carta esponenziale nel centro della scena, in
// unita' della scena, diviso Scale): vicino al centro il gas e' quello di R3,
// lontano si stira. In S3 quella carta si chiude all'antipodo del centro, dove
// tutte le direzioni si incontrano: DUE CARTE, quella del centro nella sua
// semisfera e quella dell'antipodo (con un rumore spostato, VOL_SHIFT)
// nell'altra, sfumate attorno all'equatore (VOL_BAND): nessun punto singolare.
// In S3 il raggio si ferma dopo un giro (2 pi raggi: torna alla camera e
// ripeterebbe la stessa strada), e la luce del gas si spegne nella nebbia di
// S3 come quella degli oggetti. LE STELLE seguono il raggio curvo a corde
// (vol_starsCurved). Il 4D resta fuori.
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
    float extra[4];           // densita' (Density), un pixel (angolo; in ortogonale lato), 1 in ortogonale,
                              // 1 = senza dissolvenza in fondo (S3: il giro intero)
    // LA SCENA CURVA (VOL_CURVED; zero in R3):
    float worldFromEye[16];   // la camera nel mondo girato dall'ambiente (curvedWorldCamera): occhio -> mondo
    float eyeFromWorld[16];   // la sua inversa
    float curved[4];          // p per raggio (raggio / Scale), nebbia di S3 per raggio, raggio (unita' della
                              // scena), passo delle corde delle stelle (unita' della scena)
};
static_assert(sizeof(VolumeUbo) == 400, "VolumeUbo: blocco std140 di 400 byte");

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
    "    mat4 worldFromEye;\n"
    "    mat4 eyeFromWorld;\n"
    "    vec4 curved;\n"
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

// LA SCENA CURVA (VOL_CURVED; VOL_SPHERICAL in S3, altrimenti H3). I punti sono
// quelli del modello in R^4 (curvedspace.h): (x, y, z, w), il centro della
// scena (0, 0, 0, 1); le distanze in raggi di curvatura. Il raggio di un pixel
// e' la geodetica che parte dalla camera (l'origine del suo riferimento)
// nella direzione u dell'occhio; worldFromEye lo porta nel mondo girato
// dall'ambiente, dove il gas e' fermo (come il reticolo).
// LE DUE CARTE DI S3 (vol_chartPoint): 0, il logaritmo nel centro; 1, quello
// nell'antipodo (-X: -I e' un'isometria di S3), spostato di VOL_SHIFT perche'
// sia un altro tratto del campo (una struttura scritta attorno all'origine non
// si vede due volte). Il peso della seconda (vol_antipodeWeight) passa da 0 a
// 1 fra pi/2 - VOL_BAND e pi/2 + VOL_BAND dal centro: ogni carta si usa entro
// 2 raggi dal suo centro, dove si stira al piu' di 2.2 volte. In H3 c'e' solo
// la carta 0.
// Il logaritmo in H3 da asinh |xyz|, non da acosh w: vicino al centro con la
// camera lontana w nasce da una differenza di numeri grandi (cosh 6 ~ 200), e
// acosh vicino a 1 la ingrandisce; asinh e' lineare li'. Scritta coi
// logaritmi (anche per HLSL, che non ha asinh), lontano log 2n: n^2 uscirebbe
// dal float.
const char *kCurvedFunc =
    "const float VOL_PI = 3.14159265;\n"
    "const float VOL_BAND = 0.39269908;\n"
    "const vec3 VOL_SHIFT = vec3(57.31, -23.17, 91.73);\n"
    "vec4 vol_geodesic(vec3 u, float s) {\n"
    "#ifdef VOL_SPHERICAL\n"
    "    return vu.worldFromEye * vec4(sin(s) * u, cos(s));\n"
    "#else\n"
    "    return vu.worldFromEye * vec4(sinh(s) * u, cosh(s));\n"
    "#endif\n"
    "}\n"
    // La distanza dall'origine del modello, in raggi.
    "float vol_radius(vec4 X) {\n"
    "    float n = length(X.xyz);\n"
    "#ifdef VOL_SPHERICAL\n"
    "    return atan(n, X.w);\n"
    "#else\n"
    "    return n < 1.0e4 ? log(n + sqrt(n * n + 1.0)) : log(2.0 * n);\n"
    "#endif\n"
    "}\n"
    "vec3 vol_log(vec4 X) {\n"
    "    float n = length(X.xyz);\n"
    "    return n > 1.0e-30 ? X.xyz * (vol_radius(X) / n) : vec3(0.0);\n"
    "}\n"
    "vec4 vol_exp(vec3 v) {\n"
    "    float r = length(v);\n"
    "    vec3 d = r > 1.0e-30 ? v / r : vec3(0.0);\n"
    "#ifdef VOL_SPHERICAL\n"
    "    return vec4(sin(r) * d, cos(r));\n"
    "#else\n"
    "    return vec4(sinh(r) * d, cosh(r));\n"
    "#endif\n"
    "}\n"
    // La larghezza di un fascio di raggi a distanza s (raggi) per unita'
    // d'angolo: sinh s in H3, |sin s| in S3 (oltre pi i raggi si riaprono).
    "float vol_spread(float s) {\n"
    "#ifdef VOL_SPHERICAL\n"
    "    return abs(sin(s));\n"
    "#else\n"
    "    return sinh(s);\n"
    "#endif\n"
    "}\n"
    "vec3 vol_chartPoint(vec4 X, int chart) {\n"
    "    if (chart == 1) return vol_log(-X) * vu.curved.x + VOL_SHIFT;\n"
    "    return vol_log(X) * vu.curved.x;\n"
    "}\n"
    "vec4 vol_chartToWorld(vec3 p, int chart) {\n"
    "    if (chart == 1) return -vol_exp((p - VOL_SHIFT) / vu.curved.x);\n"
    "    return vol_exp(p / vu.curved.x);\n"
    "}\n"
    "float vol_antipodeWeight(vec4 X) {\n"
    "    return smoothstep(0.5 * VOL_PI - VOL_BAND, 0.5 * VOL_PI + VOL_BAND, vol_radius(X));\n"
    "}\n"
    // LA DISTANZA DELL'OPACO lungo il raggio (unita' della scena) dalla
    // profondita' d del pixel; il fondo (d = 1) e' infinito. La profondita' e'
    // quella di un punto sul raggio: in H3 a d / (1 + d) (raggi), in S3 alla
    // profondita' d stessa.
    "float vol_opaqueDistance(vec2 uv, float d) {\n"
    "    if (d >= 1.0) return 1e30;\n"
    "    vec2 ndc = vec2(uv.x * 2.0 - 1.0, vu.grid.w * (uv.y * 2.0 - 1.0));\n"
    "    vec4 e = vu.invProj * vec4(ndc, 2.0 * d - 1.0, 1.0);\n"
    "    vec3 q = e.xyz / e.w;\n"
    "#ifdef VOL_SPHERICAL\n"
    "    return -q.z * vu.curved.z;\n"
    "#else\n"
    "    float m = min(length(q), 0.999999);\n"
    "    return m / (1.0 - m) * vu.curved.z;\n"
    "#endif\n"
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

// LA GRIGLIA NELLA SCENA CURVA: le fette sono distanze lungo il raggio (unita'
// della scena), il punto di ogni fetta sta sulla geodetica. In S3 due carte
// (vol_sample: ciascuna col suo peso, ognuna non negativa prima di
// sommarle). La grandezza della cella (footprint): la lunghezza della fetta,
// o il lato della colonna a quella distanza, che in H3 cresce come sinh. LA
// NEBBIA DI S3 (fogPerP: la densita' per raggio, in unita' di p): la luce del
// gas arriva attenuata come quella degli oggetti, dentro la fetta insieme
// all'assorbimento del gas; T resta la trasparenza del solo gas, perche' il
// colore degli oggetti dietro ha gia' la sua nebbia (surface.frag). Cosi' la
// nebbia davanti al gas si conta come se fosse dietro: approssimazione, piccola
// col gas sottile. La dissolvenza in fondo manca se il raggio fa il giro intero
// (extra.w).
const char *kCurvedComputeMain =
    "vec4 vol_sample(vec4 X) {\n"
    "#ifdef VOL_SPHERICAL\n"
    "    float w2 = vol_antipodeWeight(X);\n"
    "    vec4 v = vec4(0.0);\n"
    "    if (w2 < 1.0) v += (1.0 - w2) * max(volume(vol_chartPoint(X, 0)), vec4(0.0));\n"
    "    if (w2 > 0.0) v += w2 * max(volume(vol_chartPoint(X, 1)), vec4(0.0));\n"
    "    return v;\n"
    "#else\n"
    "    return volume(vol_chartPoint(X, 0));\n"
    "#endif\n"
    "}\n"
    "void main() {\n"
    "    ivec3 g = ivec3(vu.grid.xyz);\n"
    "    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "    if (xy.x >= g.x || xy.y >= g.y) return;\n"
    "    vol_setGlobals();\n"
    "    vec2 uv = (vec2(xy) + 0.5) / vec2(g.xy);\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "    vec3 u = normalize(dir);\n"
    "    float perRadius = 1.0 / vu.curved.z;\n"
    "    float fogPerP = vu.curved.y / vu.curved.x;\n"
    "    vec3 acc = vec3(0.0);\n"
    "    float T = 1.0;\n"
    "    float Tf = 1.0;\n"
    "    float z0 = vu.range.x;\n"
    "    for (int k = 0; k < g.z; ++k) {\n"
    "        float z1 = vol_depthAt(float(k + 1));\n"
    "        float zm = 0.5 * (z0 + z1);\n"
    "        float sm = zm * perRadius;\n"
    "        float len = (z1 - z0) * vu.range.w;\n"
    "        footprint = max(len, vol_spread(sm) * vu.curved.x * vu.view.w);\n"
    "        vec4 v = vol_sample(vol_geodesic(u, sm));\n"
    "        float fade = vu.extra.w > 0.5 ? 1.0 : 1.0 - smoothstep(vu.view.z, vu.range.y, zm);\n"
    "        float sigma = max(v.a, 0.0) * fade * vu.extra.x;\n"
    "        vec3 em = max(v.rgb, vec3(0.0)) * fade * vu.extra.x;\n"
    "        float st = sigma + fogPerP;\n"
    "        vec3 sLoc = st > 1e-4 ? em * ((1.0 - exp(-st * len)) / st) : em * len;\n"
    "        acc += T * Tf * sLoc;\n"
    "        T *= exp(-sigma * len);\n"
    "        Tf *= exp(-fogPerP * len);\n"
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
    "#if defined(HAS_STARS) && defined(VOL_CURVED)\n"
    // LE STELLE NELLA SCENA CURVA. Le celle sono quelle di p (la carta, o le
    // due carte di S3), dove il raggio non e' dritto: lo si segue a CORDE,
    // da un punto della geodetica al successivo, e ogni corda passa le sue
    // celle come in R3. Il passo (curved.w) e' tale che la corda resti entro
    // 0.05 di p dall'arco (in H3 la curvatura del raggio nella carta, per
    // unita' di lunghezza, non supera 1 raggio^-1; in S3, entro 2 raggi dal
    // centro di una carta, 3.2): una stella si vede solo dai raggi che le
    // passano entro ~0.15, e sta ad almeno 0.2 dalle facce della sua cella,
    // quindi la corda di quei raggi entra nella stessa cella. Le corde si
    // toccano agli estremi: una cella appena vista non si riconta (last, per
    // carta). La stella pero' si misura esatta: dal suo punto nel mondo, nel
    // riferimento dell'occhio, la direzione e la distanza lungo il raggio;
    // lo scarto dal raggio del pixel e' un angolo, e la grandezza di un pixel
    // alla stella e' quella di un fascio di raggi (sinh in H3, |sin| in S3).
    // In S3 la stella si vede nei due versi del cerchio massimo: oltre meta'
    // giro (pi raggi) la corda incontra l'altra immagine, nella direzione
    // opposta e a 2 pi meno la distanza. Ogni stella col peso della sua carta
    // e la nebbia di S3.
    "vec3 vol_curvedStar(vec2 uv, vec3 cell, int chart, vec3 u, bool otherImage, float sOpaque, float sMax,\n"
    "                    float reach, bool fadeEnd) {\n"
    "    vec3 pos = vec3(0.5);\n"
    "    vec3 col = vec3(1.0);\n"
    "    float b = star(cell, pos, col);\n"
    "    if (b <= 0.0) return vec3(0.0);\n"
    "    vec4 X = vol_chartToWorld(cell + clamp(pos, 0.0, 1.0), chart);\n"
    "    float weight = 1.0;\n"
    "#ifdef VOL_SPHERICAL\n"
    "    float w2 = vol_antipodeWeight(X);\n"
    "    weight = chart == 1 ? w2 : 1.0 - w2;\n"
    "    if (weight <= 0.0) return vec3(0.0);\n"
    "#endif\n"
    "    vec4 E = vu.eyeFromWorld * X;\n"
    "    float n = length(E.xyz);\n"
    "    if (n < 1e-30) return vec3(0.0);\n"
    "    vec3 v = E.xyz / n;\n"
    "    float dist = vol_radius(E);\n"
    "#ifdef VOL_SPHERICAL\n"
    "    if (otherImage) { v = -v; dist = 2.0 * VOL_PI - dist; }\n"
    "#endif\n"
    "    float c = dot(v, u);\n"
    "    float along = dist * vu.curved.x;\n"
    "    if (c <= 0.0 || along <= 1e-3 || along >= sMax) return vec3(0.0);\n"
    "    vec3 off = v - u * c;\n"
    "    float pix = vu.extra.y;\n"
    "    float perPixel = max(pix * vol_spread(dist) * vu.curved.x, 1e-12);\n"
    "    float px = length(off) / pix;\n"
    "    float size = max(0.75 + 0.5 * sqrt(b), 0.03 * sqrt(b) / perPixel);\n"
    "    float core = exp(-0.5 * px * px / (size * size));\n"
    "    float halo = 0.12 * exp(-px / min(2.5 * size, 0.04 / perPixel));\n"
    "    float dx = abs(off.x) / pix;\n"
    "    float dy = abs(off.y) / pix;\n"
    "    float spikes = 0.5 * max(b - 1.0, 0.0)\n"
    "                 * (exp(-dy / 0.7 - dx / min(6.0 * size, 0.1 / perPixel))\n"
    "                    + exp(-dx / 0.7 - dy / min(6.0 * size, 0.1 / perPixel)));\n"
    "    float fade = fadeEnd ? 1.0 - smoothstep(0.6 * reach, reach, along) : 1.0;\n"
    "    float T = vol_gasTo(uv, along / vu.range.w).a;\n"
    "    float seen = smoothstep(along - 0.1, along + 0.1, sOpaque);\n"
    "    float fog = exp(-vu.curved.y * dist);\n"
    "    return col * b * (core + halo + spikes) * fade * T * seen * fog * weight;\n"
    "}\n"
    "vec3 vol_chordStars(vec2 uv, vec3 pa, vec3 pb, int chart, vec3 u, bool otherImage, float sOpaque,\n"
    "                    float sMax, float reach, bool fadeEnd, inout vec3 last, inout int budget) {\n"
    "    vec3 light = vec3(0.0);\n"
    "    vec3 d = pb - pa;\n"
    "    float len = length(d);\n"
    "    vec3 rd = len > 1e-9 ? d / len : vec3(0.0, 0.0, 1.0);\n"
    "    vec3 cell = floor(pa);\n"
    "    vec3 st = vec3(rd.x < 0.0 ? -1.0 : 1.0, rd.y < 0.0 ? -1.0 : 1.0, rd.z < 0.0 ? -1.0 : 1.0);\n"
    "    vec3 tDelta = 1.0 / max(abs(rd), vec3(1e-6));\n"
    "    vec3 tMax = (st * (cell - pa) + st * 0.5 + 0.5) * tDelta;\n"
    "    for (int i = 0; i < 32; ++i) {\n"
    "        if (budget <= 0) break;\n"
    "        if (cell != last) {\n"
    "            light += vol_curvedStar(uv, cell, chart, u, otherImage, sOpaque, sMax, reach, fadeEnd);\n"
    "            last = cell;\n"
    "            --budget;\n"
    "        }\n"
    "        if (min(tMax.x, min(tMax.y, tMax.z)) > len) break;\n"
    "        if (tMax.x < tMax.y && tMax.x < tMax.z) { tMax.x += tDelta.x; cell.x += st.x; }\n"
    "        else if (tMax.y < tMax.z) { tMax.y += tDelta.y; cell.y += st.y; }\n"
    "        else { tMax.z += tDelta.z; cell.z += st.z; }\n"
    "    }\n"
    "    return light;\n"
    "}\n"
    // Fino all'opaco o alla portata delle stelle (unita' di p: 100 al piu',
    // come in R3); in S3 al piu' un giro, senza dissolvenza se il giro e'
    // intero (extra.w) e dentro la portata.
    "vec3 vol_starsCurved(vec2 uv, vec3 u, float zMax) {\n"
    "    float reach = min(vu.range.y * vu.range.w, 100.0);\n"
    "    bool fadeEnd = !(vu.extra.w > 0.5 && vu.range.y * vu.range.w <= 100.0);\n"
    "    float sOpaque = min(zMax, 1e20) * vu.range.w;\n"
    "    float sMax = min(sOpaque + 0.1, reach);\n"
    "    if (sMax <= 0.0) return vec3(0.0);\n"
    "    float perRadius = 1.0 / vu.curved.z;\n"
    "    float sEnd = sMax / vu.range.w;\n"
    "    vec3 light = vec3(0.0);\n"
    "    vec3 last0 = vec3(1e9);\n"
    "    vec3 last1 = vec3(1e9);\n"
    "    int budget = 320;\n"
    "    float s0 = vu.range.x;\n"
    "    vec4 X0 = vol_geodesic(u, s0 * perRadius);\n"
    "    for (int j = 0; j < 256; ++j) {\n"
    "        if (s0 >= sEnd || budget <= 0) break;\n"
    "        float s1 = min(s0 + vu.curved.w, sEnd);\n"
    "        vec4 X1 = vol_geodesic(u, s1 * perRadius);\n"
    "#ifdef VOL_SPHERICAL\n"
    "        bool otherImage = 0.5 * (s0 + s1) * perRadius > VOL_PI;\n"
    "        float r0 = vol_radius(X0);\n"
    "        float r1 = vol_radius(X1);\n"
    "        if (min(r0, r1) < 0.5 * VOL_PI + VOL_BAND + 0.05)\n"
    "            light += vol_chordStars(uv, vol_chartPoint(X0, 0), vol_chartPoint(X1, 0), 0, u, otherImage,\n"
    "                                    sOpaque, sMax, reach, fadeEnd, last0, budget);\n"
    "        if (max(r0, r1) > 0.5 * VOL_PI - VOL_BAND - 0.05)\n"
    "            light += vol_chordStars(uv, vol_chartPoint(X0, 1), vol_chartPoint(X1, 1), 1, u, otherImage,\n"
    "                                    sOpaque, sMax, reach, fadeEnd, last1, budget);\n"
    "#else\n"
    "        light += vol_chordStars(uv, vol_chartPoint(X0, 0), vol_chartPoint(X1, 0), 0, u, false,\n"
    "                                sOpaque, sMax, reach, fadeEnd, last0, budget);\n"
    "#endif\n"
    "        s0 = s1;\n"
    "        X0 = X1;\n"
    "    }\n"
    "    return light;\n"
    "}\n"
    "#endif\n"
    "void main() {\n"
    "    vec2 uv = gl_FragCoord.xy / vu.view.xy;\n"
    "    float d = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;\n"
    "#ifdef VOL_CURVED\n"
    "    float z = vol_opaqueDistance(uv, d);\n"
    "#else\n"
    "    float z = 1e30;\n"
    "    if (d < 1.0) {\n"
    "        vec2 ndc = vec2(uv.x * 2.0 - 1.0, vu.grid.w * (uv.y * 2.0 - 1.0));\n"
    "        vec4 e = vu.invProj * vec4(ndc, 2.0 * d - 1.0, 1.0);\n"
    "        z = -e.z / e.w;\n"
    "    }\n"
    "#endif\n"
    "    vec4 gas = vol_gasTo(uv, z);\n"
    "    vec3 col = gas.rgb;\n"
    "#ifdef HAS_STARS\n"
    "    vol_setGlobals();\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "#ifdef VOL_CURVED\n"
    "    col += vol_starsCurved(uv, normalize(dir), z);\n"
    "#else\n"
    "    col += vol_stars(uv, a, dir, z);\n"
    "#endif\n"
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
    // Nelle scene curve solo da dentro (scelta dell'utente, 2026-12-06).
    const bool view = !curvedSpace() || curvedView() == CurvedView::Inside;
    return m_vol.enabled && m_scene3D && view && !m_isFlatView && !m_vol.failed;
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
// codice trova, il codice (quello della libreria o la prova), il main. Nella
// scena curva (lo spazio di adesso: i programmi si rifanno cambiandolo) anche
// la geodetica e le carte, e il main suo.
QString GLWidget::volumeSource(bool compute, const QString &userCode) const
{
    const QString code = userCode.trimmed().isEmpty() ? QString::fromLatin1(kTestVolume) : userCode;
    const bool curved = curvedSpace();
    QString src = QStringLiteral("#version 450\n");
    if (curved) src += QStringLiteral("#define VOL_CURVED 1\n");
    if (m_spherical) src += QStringLiteral("#define VOL_SPHERICAL 1\n");
    if (compute) {
        src += QStringLiteral("layout(local_size_x = %1, local_size_y = %1, local_size_z = 1) in;\n").arg(kGroup);
    }
    src += QString::fromLatin1(kUboBlock);
    if (compute) src += QStringLiteral("layout(binding = 1, rgba16f) uniform writeonly highp image3D froxels;\n");
    src += QString::fromLatin1(kRayFunc);
    if (curved) src += QString::fromLatin1(kCurvedFunc);
    if (compute) {
        src += QString::fromLatin1(kPrelude);
        src += QStringLiteral("// ---- il codice del volume ----\n") + code + QStringLiteral("\n// ----\n");
        src += QString::fromLatin1(curved ? kCurvedComputeMain : kComputeMain);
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

    // I programmi: una volta per codice e spazio (e quando le risorse
    // cambiano). Un codice che non compila spegne il volume finche' non cambia.
    const int space = m_spherical ? 2 : m_hyperbolic ? 1 : 0;
    const QString key = m_vol.code + QStringLiteral("|%1|%2").arg(quintptr(m_vol.rpCompose)).arg(space);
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

    // NELLA SCENA CURVA le fette sono distanze lungo il raggio: in H3 fino a
    // 40 raggi al piu' (le coordinate crescono come e^d: a 40 restano sotto
    // 1e20 in float), in S3 fino a un giro (2 pi raggi: poi il raggio
    // ripercorre la stessa strada). Un giro intero dentro la portata non ha
    // dissolvenza in fondo: oltre c'e' il colore della nebbia, come per gli
    // oggetti.
    const bool curved = curvedSpace();
    const float radius = curved ? float(curvatureRadius()) : 1.0f;
    float reach = m_vol.reach;
    bool wholeTurn = false;
    if (curved && m_spherical) {
        const float turn = float(2.0 * M_PI) * radius * 0.999f;
        wholeTurn = reach >= turn;
        reach = std::min(reach, turn);
    } else if (curved) {
        reach = std::min(reach, 40.0f * radius);
    }
    const float nearZ = std::min(0.02f * m_vol.scale, 0.05f * reach);
    const float farZ = std::max(reach, nearZ * 2.0f);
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
    u.extra[3] = wholeTurn ? 1.0f : 0.0f;
    if (curved) {
        // La camera nel mondo girato dall'ambiente (come il reticolo) e la sua
        // inversa, colonna per colonna come le mat4 di GLSL.
        const Space4::Matrix camera = curvedWorldCamera();
        const Space4::Matrix inverse = curvedGeometry().inverse(camera);
        for (int col = 0; col < 4; ++col)
            for (int row = 0; row < 4; ++row) {
                u.worldFromEye[col * 4 + row] = float(camera.m[row][col]);
                u.eyeFromWorld[col * 4 + row] = float(inverse.m[row][col]);
            }
        u.curved[0] = radius / m_vol.scale;
        u.curved[1] = m_spherical ? float(m_s3FogDensity) : 0.0f;
        u.curved[2] = radius;
        // IL PASSO DELLE CORDE DELLE STELLE (vol_starsCurved): la corda di un
        // passo h (raggi) si scosta dall'arco di A h^2 / 8 al piu' (A la
        // curvatura del raggio nella carta: 1 in H3, 3.2 in S3, misurate),
        // cioe' di A h^2 / 8 * raggio / Scale in p: entro 0.05 con
        // h = sqrt(0.4 Scale / (A raggio)). In unita' della scena h * raggio;
        // non oltre 8 celle, e al piu' 240 corde fino alla portata delle stelle.
        const float bend = m_spherical ? 3.2f : 1.0f;
        float chord = std::sqrt(0.4f * m_vol.scale * radius / bend);
        chord = std::min(chord, 8.0f * m_vol.scale);
        const float starReach = std::min(farZ, 100.0f * m_vol.scale);
        u.curved[3] = std::max(chord, starReach / 240.0f);
    }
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
