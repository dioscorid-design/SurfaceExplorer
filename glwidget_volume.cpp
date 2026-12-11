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
// NELLE SCENE CURVE, H3 e S3 (scelte dell'utente, 2026-12-06). Da dentro
// (H3 Perspective e Stereographic, S3 Perspective) i raggi di luce sono
// geodetiche: la griglia cammina lungo la geodetica di ogni colonna (VOL_CURVED), le fette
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
// (vol_starsCurved). DA FUORI (H3 Orthogonal, S3 Stereographic e Orthogonal;
// la mattina il gas c'era solo da dentro, poi l'utente: "nello spazio il gas
// c'e', si dovrebbe vedere anche da fuori") il gas si guarda nel modello,
// come gli oggetti: VOL_OUTSIDE, piu' sotto. Il 4D resta fuori.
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
    float extra[4];           // densita' (Density), un pixel (angolo; in ortogonale lato), 1 in ortogonale (-1 nel Panorama),
                              // 1 = senza dissolvenza in fondo (S3: il giro intero)
    // LA SCENA CURVA (VOL_CURVED; zero in R3):
    float worldFromEye[16];   // la camera nel mondo girato dall'ambiente (curvedWorldCamera): occhio -> mondo
    float eyeFromWorld[16];   // la sua inversa
    float curved[4];          // p per raggio (raggio / Scale), nebbia di S3 per raggio, raggio (unita' della
                              // scena), passo delle corde delle stelle (unita' della scena). NEL PANORAMA
                              // (R3, extra.z = -1): radianti per unita' NDC in x e y, spostamento di una cattura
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
// NELLA STEREOGRAFICA DI S3 VISTA DA FUORI (extra.z = 2, VOL_OUTSIDE) il
// modello arriva lontano (il far della proiezione) e la lunghezza vera di un
// tratto si accorcia come 2 / (1 + z^2): le fette sono uniformi nell'angolo,
// z = tan, da range.x a range.y (meta' angoli), cosi' le fette fitte sono
// vicino al centro e quelle larghe dove il modello allarga lo spazio.
// NEL PANORAMA (extra.z = -1, GLWidget::panoramaView; scene R3) il raggio di
// una colonna e' la direzione della sfera (panoramaEyeDir, GLWidget::
// panoramaShaderCode) e parte dalla camera (a = 0, dir lunga 1): le fette
// sono DISTANZE lungo il raggio, a passo esponenziale come le profondita' in
// prospettiva, e la composizione le legge dalla profondita' della scena, che
// nel Panorama e' la distanza (panoramaDepthClip: la profondita' dell'occhio
// che l'inversa della proiezione ne ricava e' proprio la distanza). La
// finestra della sfera in curved, che in R3 non serve: radianti per unita'
// NDC in x e in y, e lo spostamento di una cattura.
const char *kRayFunc =
    "bool vol_panorama() { return vu.extra.z < -0.5; }\n"
    "bool vol_ortho() { return vu.extra.z > 0.5; }\n"
    "bool vol_tanSlices() { return vu.extra.z > 1.5; }\n"
    "float vol_depthAt(float s) {\n"
    "    float f = s / vu.grid.z;\n"
    "    if (vol_tanSlices()) return tan(mix(vu.range.x, vu.range.y, f));\n"
    "    return vol_ortho() ? mix(vu.range.x, vu.range.y, f) : vu.range.x * exp(vu.range.z * f);\n"
    "}\n"
    "float vol_sliceOf(float z) {\n"
    "    if (vol_tanSlices()) return (atan(z) - vu.range.x) / (vu.range.y - vu.range.x) * vu.grid.z;\n"
    "    return vol_ortho() ? (z - vu.range.x) / (vu.range.y - vu.range.x) * vu.grid.z\n"
    "                       : log(max(z, 1e-30) / vu.range.x) / vu.range.z * vu.grid.z;\n"
    "}\n"
    "vec2 vol_panoramaAngles(vec2 uv) {\n"
    "    vec2 ndc = vec2(uv.x * 2.0 - 1.0, vu.grid.w * (uv.y * 2.0 - 1.0));\n"
    "    return (ndc - vu.curved.zw) * vu.curved.xy;\n"
    "}\n"
    "void vol_eyeRay(vec2 uv, out vec3 a, out vec3 dir) {\n"
    "    vec2 ndc = vec2(uv.x * 2.0 - 1.0, vu.grid.w * (uv.y * 2.0 - 1.0));\n"
    "    if (vol_panorama()) {\n"
    "        a = vec3(0.0);\n"
    "        dir = panoramaEyeDir(vol_panoramaAngles(uv));\n"
    "        return;\n"
    "    }\n"
    "    vec4 n = vu.invProj * vec4(ndc, -1.0, 1.0);\n"
    "    vec4 f = vu.invProj * vec4(ndc, 1.0, 1.0);\n"
    "    a = n.xyz / n.w;\n"
    "    dir = f.xyz / f.w - a;\n"
    "}\n"
    // Il punto del raggio alla profondita' z (nel Panorama alla distanza z), e
    // quanta strada fa il raggio per un'unita' di z.
    "vec3 vol_rayPoint(vec3 a, vec3 dir, float z) {\n"
    "    return vol_panorama() ? dir * z : a + dir * ((-z - a.z) / dir.z);\n"
    "}\n"
    "float vol_alongRay(vec3 dir) {\n"
    "    return vol_panorama() ? 1.0 : length(dir) / max(-dir.z, 1e-6);\n"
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

// LE VISTE DA FUORI (VOL_OUTSIDE; scelte dell'utente, 2026-12-06): si guarda
// il modello con la camera ortogonale, e la luce e' euclidea sul modello, come
// per gli oggetti (surface.vert). Le coordinate dell'occhio SONO quelle del
// modello: la palla di Poincare' in H3, la stereografica in S3 e, con
// VOL_TWO_BALLS, le due palle della carta ortogonale di S3 (a sinistra, centro
// in -VOL_BALL_C, la semisfera w >= 0; a destra, centro in +VOL_BALL_C, w <= 0,
// specchiata in x: sphericalChartPoint). Il raggio di un pixel e' la COLONNA
// parallela all'asse z, nel punto q = (x, y) del modello; le profondita' sono
// -z dell'occhio, e la colonna attraversa lo spazio da -h a h
// (vol_halfChord: la sua palla, o il far della stereografica).
// QUANTO GAS CONTA UN TRATTO (scelta dell'utente): quanto al centro della
// scena dove il modello rimpicciolisce lo spazio, il vero dove lo allarga: il
// minimo fra la lunghezza vera e quella che il tratto avrebbe al centro. In H3
// sempre 2 raggi per unita' del modello (verso il bordo la lunghezza vera
// cresce senza fine: il bordo sarebbe un muro di gas); nelle due palle 1;
// nella stereografica la lunghezza vera, 2 / (1 + |m|^2), che oltre
// l'equatore si dirada col modello. Reach da fuori non conta: tutto lo spazio.
// LA COLONNA PER LUNGHEZZA VERA s (raggi) dal suo punto di mezzo (z = 0), per
// le stelle: in H3 un ipercerchio, z = h tanh(h s / 2); nella stereografica
// z = k tan(k s / 2), k = sqrt(1 + |q|^2); nelle palle un cerchio di raggio h,
// z = h sin(s / h).
// LA CURVATURA della sua immagine nella carta del gas, per unita' di lunghezza
// vera (vol_columnBend, misurata come per le geodetiche): in H3 al piu' 0.14
// (si tiene 1), nella stereografica al piu' 0.95 (3.2 + |q|), nelle palle al
// piu' 1.62 (3.2 + rho / sqrt(1 - rho^2)), rho la distanza della colonna dal
// centro della sua palla.
// IL SEMISPAZIO DI H3 (VOL_HALFSPACE, GLWidget::hyperbolicHalfSpaceView): la
// camera ortogonale e' inclinata sul pavimento, e le coordinate dell'occhio
// non sono piu' quelle del modello. Colonne e fette restano nell'occhio (la
// colonna q, la profondita' -z); il modello e' la carta del semispazio
// (u, t, v) = (x, 1, z) / (w - y), che sceneFromEye (in curvo libera) porta
// dall'occhio: la sua terza colonna e' l'asse di vista nella carta, e lungo la
// colonna l'altezza e' t = a + sin(a) z, a quella del punto (q, 0). La colonna
// va dall'infinito (in alto, verso chi guarda) al pavimento t = 0, il bordo.
// Il gas di un tratto: la lunghezza vera e' dz / t, quella al centro della
// scena (t = 1) dz: il minimo, come nella palla. Per le stelle la lunghezza
// vera s = ln(t) / sin(a), crescente con z come nella palla.
const char *kOutsideFunc =
    "#ifdef VOL_HALFSPACE\n"
    "vec3 vol_hsFromEye(vec3 e) { return (vu.sceneFromEye * vec4(e, 1.0)).xyz; }\n"
    "vec3 vol_hsToEye(vec3 h) { return transpose(mat3(vu.sceneFromEye)) * (h - vu.sceneFromEye[3].xyz); }\n"
    "float vol_hsSin() { return vu.sceneFromEye[2].y; }\n"
    "float vol_hsA(vec2 q) { return vol_hsFromEye(vec3(q, 0.0)).y; }\n"
    "#endif\n"
    "float vol_side(vec2 q) {\n"
    "#ifdef VOL_TWO_BALLS\n"
    "    return q.x < 0.0 ? -1.0 : 1.0;\n"
    "#else\n"
    "    return 0.0;\n"
    "#endif\n"
    "}\n"
    "float vol_columnRho(vec2 q) { return length(q - vec2(vol_side(q) * VOL_BALL_C, 0.0)); }\n"
    "float vol_halfChord(vec2 q) {\n"
    "#if defined(VOL_SPHERICAL) && !defined(VOL_TWO_BALLS)\n"
    "    return tan(vu.range.y);\n"
    "#else\n"
    "    float r = vol_columnRho(q);\n"
    "    return r < 1.0 ? sqrt(1.0 - r * r) : -1.0;\n"
    "#endif\n"
    "}\n"
    // Lo z (dell'occhio) della colonna nello spazio: da -h a h nelle palle;
    // nel semispazio dal pavimento (un soffio sopra) in su.
    "vec2 vol_columnSpan(vec2 q) {\n"
    "#ifdef VOL_HALFSPACE\n"
    "    return vec2((1.0e-5 - vol_hsA(q)) / vol_hsSin(), 1.0e30);\n"
    "#else\n"
    "    float h = vol_halfChord(q);\n"
    "    return vec2(-h, h);\n"
    "#endif\n"
    "}\n"
    // Dal modello al punto dello spazio, nel riferimento di chi guarda, e ritorno.
    "vec4 vol_fromModel(vec3 m) {\n"
    "#if defined(VOL_HALFSPACE)\n"
    "    vec3 h = vol_hsFromEye(m);\n"
    "    h.y = max(h.y, 1.0e-6);\n"
    "    return halfSpaceToHyperboloid(h);\n"
    "#elif defined(VOL_TWO_BALLS)\n"
    "    float s = vol_side(m.xy);\n"
    "    vec3 x = vec3(s < 0.0 ? m.x + VOL_BALL_C : VOL_BALL_C - m.x, m.yz);\n"
    "    float w = sqrt(max(1.0 - dot(x, x), 0.0));\n"
    "    return vec4(x, s < 0.0 ? w : -w);\n"
    "#elif defined(VOL_SPHERICAL)\n"
    "    float n = dot(m, m);\n"
    "    return vec4(2.0 * m, 1.0 - n) / (1.0 + n);\n"
    "#else\n"
    "    float n = min(dot(m, m), 1.0 - 1.0e-6);\n"
    "    return vec4(2.0 * m, 1.0 + n) / (1.0 - n);\n"
    "#endif\n"
    "}\n"
    "vec3 vol_toModel(vec4 E) {\n"
    "#if defined(VOL_HALFSPACE)\n"
    "    return vol_hsToEye(halfSpacePoint(E));\n"
    "#elif defined(VOL_TWO_BALLS)\n"
    "    return E.w >= 0.0 ? vec3(E.x - VOL_BALL_C, E.yz) : vec3(VOL_BALL_C - E.x, E.yz);\n"
    "#else\n"
    "    return E.xyz / max(1.0 + E.w, 1.0e-6);\n"
    "#endif\n"
    "}\n"
    // I raggi per unita' del modello in m, nella direzione che allunga di
    // piu': la grandezza delle celle (footprint) e delle stelle.
    "float vol_stretch(vec3 m) {\n"
    "#if defined(VOL_HALFSPACE)\n"
    "    return 1.0 / max(vol_hsFromEye(m).y, 1.0e-6);\n"
    "#elif defined(VOL_TWO_BALLS)\n"
    "    return 1.0 / max(abs(vol_fromModel(m).w), 1.0e-3);\n"
    "#elif defined(VOL_SPHERICAL)\n"
    "    return 2.0 / (1.0 + dot(m, m));\n"
    "#else\n"
    "    return 2.0 / max(1.0 - dot(m, m), 1.0e-6);\n"
    "#endif\n"
    "}\n"
    // Il gas di un tratto della colonna, dalla profondita' lo a hi, in raggi.
    "float vol_columnLength(vec2 q, float lo, float hi) {\n"
    "#if defined(VOL_HALFSPACE)\n"
    // Le profondita' lo, hi: t = a - sin(a) d; sopra t = 1 la lunghezza vera,
    // sotto quella del centro.
    "    float sa = vol_hsSin(), a = vol_hsA(q);\n"
    "    float dc = (a - 1.0) / sa;\n"
    "    float len = 0.0;\n"
    "    if (lo < dc) {\n"
    "        float h1 = min(hi, dc);\n"
    "        len += (log(max(a - sa * lo, 1.0e-30)) - log(max(a - sa * h1, 1.0e-30))) / sa;\n"
    "    }\n"
    "    if (hi > dc) len += hi - max(lo, dc);\n"
    "    return len;\n"
    "#elif defined(VOL_TWO_BALLS)\n"
    "    return hi - lo;\n"
    "#elif defined(VOL_SPHERICAL)\n"
    "    float k = sqrt(1.0 + dot(q, q));\n"
    "    return 2.0 / k * (atan(hi / k) - atan(lo / k));\n"
    "#else\n"
    "    return 2.0 * (hi - lo);\n"
    "#endif\n"
    "}\n"
    "float vol_columnZ(vec2 q, float s) {\n"
    "#if defined(VOL_HALFSPACE)\n"
    "    float sa = vol_hsSin();\n"
    "    return (exp(clamp(sa * s, -80.0, 80.0)) - vol_hsA(q)) / sa;\n"
    "#elif defined(VOL_TWO_BALLS)\n"
    "    float h = vol_halfChord(q);\n"
    "    return h * sin(clamp(s / h, -0.5 * VOL_PI, 0.5 * VOL_PI));\n"
    "#elif defined(VOL_SPHERICAL)\n"
    "    float k = sqrt(1.0 + dot(q, q));\n"
    "    return k * tan(clamp(0.5 * k * s, -1.5707, 1.5707));\n"
    "#else\n"
    "    float h = vol_halfChord(q);\n"
    "    return h * tanh(0.5 * h * s);\n"
    "#endif\n"
    "}\n"
    // L'inversa (in H3 atanh coi logaritmi: HLSL non l'ha).
    "float vol_columnS(vec2 q, float z) {\n"
    "#if defined(VOL_HALFSPACE)\n"
    "    float sa = vol_hsSin();\n"
    "    return log(max(vol_hsA(q) + sa * z, 1.0e-30)) / sa;\n"
    "#elif defined(VOL_TWO_BALLS)\n"
    "    float h = vol_halfChord(q);\n"
    "    return h * asin(clamp(z / h, -1.0, 1.0));\n"
    "#elif defined(VOL_SPHERICAL)\n"
    "    float k = sqrt(1.0 + dot(q, q));\n"
    "    return 2.0 / k * atan(z / k);\n"
    "#else\n"
    "    float h = vol_halfChord(q);\n"
    "    float x = clamp(z / h, -0.999999, 0.999999);\n"
    "    return log((1.0 + x) / (1.0 - x)) / h;\n"
    "#endif\n"
    "}\n"
    "float vol_columnBend(vec2 q) {\n"
    "#if defined(VOL_HALFSPACE)\n"
    "    return 1.0;\n"
    "#elif defined(VOL_TWO_BALLS)\n"
    "    float r = vol_columnRho(q);\n"
    "    return 1.7 * (3.2 + r / max(sqrt(max(1.0 - r * r, 0.0)), 1.0e-3));\n"
    "#elif defined(VOL_SPHERICAL)\n"
    "    return 3.2 + length(q);\n"
    "#else\n"
    "    return 1.0;\n"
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
    "    float alongRay = vol_alongRay(dir);\n"
    "    vec3 acc = vec3(0.0);\n"
    "    float T = 1.0;\n"
    "    float z0 = vu.range.x;\n"
    "    for (int k = 0; k < g.z; ++k) {\n"
    "        float z1 = vol_depthAt(float(k + 1));\n"
    "        float zm = 0.5 * (z0 + z1);\n"
    "        vec3 eyeP = vol_rayPoint(a, dir, zm);\n"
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
const char *kCurvedSample =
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
    "}\n";
const char *kCurvedComputeMain =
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

// LA GRIGLIA VISTA DA FUORI: le fette (profondita' del modello) tagliate sul
// tratto della colonna nello spazio; il peso di vol_columnLength, nessuna
// nebbia (e' della vista da dentro) e nessuna dissolvenza (tutto lo spazio).
// DOVE IL MODELLO SCHIACCIA LO SPAZIO (verso il bordo della palla di H3, delle
// due palle) un pezzo di fetta contiene molto piu' spazio vero di quanto ne
// pesa, e un campione solo saltava le creste del gas: anelli concentrici
// attorno al centro (la Nebula in H3). Il pezzo si campiona allora tante volte
// quanto la lunghezza vera supera quella pesata (almeno 0.15 di p a campione,
// come le fette vicine da dentro; al piu' 8), e il gas e' la media. Nella
// stereografica il modello allarga lo spazio: un campione. La grandezza della
// cella: il passo dei campioni o il lato della colonna, allungati come lo
// spazio in quel punto.
const char *kOutsideComputeMain =
    "void main() {\n"
    "    ivec3 g = ivec3(vu.grid.xyz);\n"
    "    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "    if (xy.x >= g.x || xy.y >= g.y) return;\n"
    "    vol_setGlobals();\n"
    "    vec2 uv = (vec2(xy) + 0.5) / vec2(g.xy);\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "    vec2 q = a.xy;\n"
    "    vec2 span = vol_columnSpan(q);\n"
    "    vec3 acc = vec3(0.0);\n"
    "    float T = 1.0;\n"
    "    float z0 = vol_depthAt(0.0);\n"
    "    for (int k = 0; k < g.z; ++k) {\n"
    "        float z1 = vol_depthAt(float(k + 1));\n"
    "        float lo = max(z0, -span.y);\n"
    "        float hi = min(z1, -span.x);\n"
    "        if (hi > lo) {\n"
    "            float stretch = vol_stretch(vec3(q, -0.5 * (lo + hi))) * vu.curved.x;\n"
    "            float len = vol_columnLength(q, lo, hi) * vu.curved.x;\n"
    "            int n = int(clamp(ceil((hi - lo) * stretch / max(len, 0.15)), 1.0, 8.0));\n"
    "            float dz = (hi - lo) / float(n);\n"
    "            footprint = max(dz, vu.view.w) * stretch;\n"
    "            vec4 v = vec4(0.0);\n"
    "            for (int i = 0; i < n; ++i)\n"
    "                v += vol_sample(vu.worldFromEye * vol_fromModel(vec3(q, -(lo + (float(i) + 0.5) * dz))));\n"
    "            v /= float(n);\n"
    "            float sigma = max(v.a, 0.0) * vu.extra.x;\n"
    "            vec3 em = max(v.rgb, vec3(0.0)) * vu.extra.x;\n"
    "            float tau = exp(-sigma * len);\n"
    "            acc += T * (sigma > 1e-4 ? em * ((1.0 - tau) / sigma) : em * len);\n"
    "            T *= tau;\n"
    "        }\n"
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
    "    float s = vol_sliceOf(z);\n"
    "    if (s <= 0.0) return vec4(0.0, 0.0, 0.0, 1.0);\n"
    "    s = min(s, vu.grid.z);\n"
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
    "    float alongRay = vol_alongRay(dir);\n"
    "    float pPerDepth = alongRay * vu.range.w;\n"
    "    float zNear = vol_ortho() ? vu.range.x : -a.z;\n"
    "    vec3 ro = (vu.sceneFromEye * vec4(vol_rayPoint(a, dir, zNear), 1.0)).xyz;\n"
    "    vec3 rd = normalize(mat3(vu.sceneFromEye) * dir);\n"
    "    float reach = vol_ortho() ? min((vu.range.y - vu.range.x) * vu.range.w, 150.0)\n"
    "                              : min(vu.range.y * vu.range.w, 100.0);\n"
    "    float sOpaque = (min(zMax, 1e20) - zNear) * pPerDepth;\n"
    "    float sMax = min(sOpaque + 0.1, reach);\n"
    "    if (sMax <= 0.0) return vec3(0.0);\n"
    "    float pix = vu.extra.y;\n"
    // I raggi di diffrazione lungo la destra e l'alto dello schermo; nel
    // Panorama quelli del pixel: il verso in cui crescono longitudine e
    // latitudine.
    "    vec3 rightEye = vec3(1.0, 0.0, 0.0);\n"
    "    vec3 upEye = vec3(0.0, 1.0, 0.0);\n"
    "    if (vol_panorama()) {\n"
    "        rightEye = normalize(vec3(-dir.z, 0.0, dir.x) + vec3(1e-9, 0.0, 0.0));\n"
    "        upEye = cross(-dir, rightEye);\n"
    "    }\n"
    "    vec3 right = normalize(mat3(vu.sceneFromEye) * rightEye);\n"
    "    vec3 up = normalize(mat3(vu.sceneFromEye) * upEye);\n"
    "    vec3 cell = floor(ro);\n"
    "    vec3 st = vec3(rd.x < 0.0 ? -1.0 : 1.0, rd.y < 0.0 ? -1.0 : 1.0, rd.z < 0.0 ? -1.0 : 1.0);\n"
    "    vec3 tDelta = 1.0 / max(abs(rd), vec3(1e-6));\n"
    "    vec3 tMax = (st * (cell - ro) + st * 0.5 + 0.5) * tDelta;\n"
    "    vec3 light = vec3(0.0);\n"
    "    for (int i = 0; i < 160; ++i) {\n"
    "        vec3 pos = vec3(0.5);\n"
    "        vec3 col = vec3(1.0);\n"
    "        float b = star(cell, pos, col);\n"
    // Le stelle del volume di un oggetto: solo dentro di lui.
    "#ifdef VOL_OBJECT\n"
    "        if (b > 0.0 && !vol_inside((vol_objectFromP * vec4(cell + clamp(pos, 0.0, 1.0), 1.0)).xyz)) b = 0.0;\n"
    "#endif\n"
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
    // IL RAGGIO DEL PIXEL per la misura delle stelle: da dentro la direzione
    // u, l'altra immagine di S3, l'opaco, la fine e la portata (unita' di p);
    // da fuori la colonna q e la profondita' dell'opaco nel modello.
    "struct VolRay {\n"
    "    vec3 u;\n"
    "    bool otherImage;\n"
    "    float sOpaque;\n"
    "    float sMax;\n"
    "    float reach;\n"
    "    bool fadeEnd;\n"
    "    vec2 q;\n"
    "    float zOpaque;\n"
    "};\n"
    "#ifndef VOL_OUTSIDE\n"
    "vec3 vol_cellStar(vec2 uv, vec3 cell, int chart, VolRay r) {\n"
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
    "    if (r.otherImage) { v = -v; dist = 2.0 * VOL_PI - dist; }\n"
    "#endif\n"
    "    float c = dot(v, r.u);\n"
    "    float along = dist * vu.curved.x;\n"
    "    if (c <= 0.0 || along <= 1e-3 || along >= r.sMax) return vec3(0.0);\n"
    "    vec3 off = v - r.u * c;\n"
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
    "    float fade = r.fadeEnd ? 1.0 - smoothstep(0.6 * r.reach, r.reach, along) : 1.0;\n"
    "    float T = vol_gasTo(uv, along / vu.range.w).a;\n"
    "    float seen = smoothstep(along - 0.1, along + 0.1, r.sOpaque);\n"
    "    float fog = exp(-vu.curved.y * dist);\n"
    "    return col * b * (core + halo + spikes) * fade * T * seen * fog * weight;\n"
    "}\n"
    "#else\n"
    // DA FUORI la stella si misura nel modello: il suo punto, lo scarto dalla
    // colonna del pixel nel piano dello schermo, la profondita' per il gas
    // davanti e per l'opaco. Grande quanto il modello la fa (scelta
    // dell'utente): un pixel alla stella sono pix * vol_stretch raggi. Dove le
    // celle diventano piu' piccole di qualche pixel (il bordo della palla di
    // H3) le stelle sono troppe per distinguerle, e sfumano (res). Nelle due
    // palle una stella dell'altra semisfera cade nell'altra palla, lontano.
    "vec3 vol_cellStar(vec2 uv, vec3 cell, int chart, VolRay r) {\n"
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
    "    vec3 m = vol_toModel(vu.eyeFromWorld * X);\n"
    "    float pix = vu.extra.y;\n"
    "    float lam = vol_stretch(m);\n"
    "    float perPixel = max(pix * lam * vu.curved.x, 1e-12);\n"
    "    float res = smoothstep(1.0, 3.0, 1.0 / perPixel);\n"
    "    if (res <= 0.0) return vec3(0.0);\n"
    "    vec2 off = m.xy - r.q;\n"
    "    float px = length(off) / pix;\n"
    "    float size = max(0.75 + 0.5 * sqrt(b), 0.03 * sqrt(b) / perPixel);\n"
    "    float core = exp(-0.5 * px * px / (size * size));\n"
    "    float halo = 0.12 * exp(-px / min(2.5 * size, 0.04 / perPixel));\n"
    "    float dx = abs(off.x) / pix;\n"
    "    float dy = abs(off.y) / pix;\n"
    "    float spikes = 0.5 * max(b - 1.0, 0.0)\n"
    "                 * (exp(-dy / 0.7 - dx / min(6.0 * size, 0.1 / perPixel))\n"
    "                    + exp(-dx / 0.7 - dy / min(6.0 * size, 0.1 / perPixel)));\n"
    "    float zd = -m.z;\n"
    "    float T = vol_gasTo(uv, zd).a;\n"
    "    float eps = 0.1 / (lam * vu.curved.x);\n"
    "    float seen = smoothstep(zd - eps, zd + eps, r.zOpaque);\n"
    "    return col * b * (core + halo + spikes) * T * seen * res * weight;\n"
    "}\n"
    "#endif\n"
    "vec3 vol_chordStars(vec2 uv, vec3 pa, vec3 pb, int chart, VolRay r, inout vec3 last, inout int budget) {\n"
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
    "            light += vol_cellStar(uv, cell, chart, r);\n"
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
    // Una corda del raggio, da X0 a X1 (mondo), nella carta o nelle due carte
    // di S3 dove ciascuna si usa.
    "vec3 vol_curveChord(vec2 uv, vec4 X0, vec4 X1, VolRay r, inout vec3 last0, inout vec3 last1,\n"
    "                    inout int budget) {\n"
    "#ifdef VOL_SPHERICAL\n"
    "    vec3 light = vec3(0.0);\n"
    "    float r0 = vol_radius(X0);\n"
    "    float r1 = vol_radius(X1);\n"
    "    if (min(r0, r1) < 0.5 * VOL_PI + VOL_BAND + 0.05)\n"
    "        light += vol_chordStars(uv, vol_chartPoint(X0, 0), vol_chartPoint(X1, 0), 0, r, last0, budget);\n"
    "    if (max(r0, r1) > 0.5 * VOL_PI - VOL_BAND - 0.05)\n"
    "        light += vol_chordStars(uv, vol_chartPoint(X0, 1), vol_chartPoint(X1, 1), 1, r, last1, budget);\n"
    "    return light;\n"
    "#else\n"
    "    return vol_chordStars(uv, vol_chartPoint(X0, 0), vol_chartPoint(X1, 0), 0, r, last0, budget);\n"
    "#endif\n"
    "}\n"
    "#ifndef VOL_OUTSIDE\n"
    // Fino all'opaco o alla portata delle stelle (unita' di p: 100 al piu',
    // come in R3); in S3 al piu' un giro, senza dissolvenza se il giro e'
    // intero (extra.w) e dentro la portata.
    "vec3 vol_starsCurved(vec2 uv, vec3 u, float zMax) {\n"
    "    VolRay r;\n"
    "    r.u = u;\n"
    "    r.otherImage = false;\n"
    "    r.reach = min(vu.range.y * vu.range.w, 100.0);\n"
    "    r.fadeEnd = !(vu.extra.w > 0.5 && vu.range.y * vu.range.w <= 100.0);\n"
    "    r.sOpaque = min(zMax, 1e20) * vu.range.w;\n"
    "    r.sMax = min(r.sOpaque + 0.1, r.reach);\n"
    "    r.q = vec2(0.0);\n"
    "    r.zOpaque = 0.0;\n"
    "    if (r.sMax <= 0.0) return vec3(0.0);\n"
    "    float perRadius = 1.0 / vu.curved.z;\n"
    "    float sEnd = r.sMax / vu.range.w;\n"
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
    "        r.otherImage = 0.5 * (s0 + s1) * perRadius > VOL_PI;\n"
    "#endif\n"
    "        light += vol_curveChord(uv, X0, X1, r, last0, last1, budget);\n"
    "        s0 = s1;\n"
    "        X0 = X1;\n"
    "    }\n"
    "    return light;\n"
    "}\n"
    "#else\n"
    // DA FUORI lungo la colonna q, dalla parte della camera all'opaco, per
    // lunghezza vera (vol_columnZ) a passi che tengono la corda entro 0.05 di p
    // dall'arco (vol_columnBend, come curved.w da dentro; non oltre 8 celle, al
    // piu' 240 corde). In H3 solo dove le celle sono almeno un pixel
    // (1 - |m|^2 > 2 curved.x pix): oltre, le stelle sono sfumate (res).
    "vec3 vol_starsOutside(vec2 uv, vec2 q, float zOpaque) {\n"
    "#ifdef VOL_HALFSPACE\n"
    // Nel semispazio dalla portata (t = e^12, 12 raggi sopra il centro) al
    // pavimento dove le celle sono di un pixel (t = curved.x pix), o all'opaco.
    "    float hsA = vol_hsA(q), hsS = vol_hsSin();\n"
    "    float zBottom = (max(vu.curved.x * vu.extra.y, 1.0e-6) - hsA) / hsS;\n"
    "    float zv = (1.6e5 - hsA) / hsS;\n"
    "    float lam = vol_stretch(vec3(q, clamp(-zOpaque, zBottom, zv)));\n"
    "    float zFar = max(zBottom, -(zOpaque + 0.2 / (lam * vu.curved.x)));\n"
    "#else\n"
    "    float h = vol_halfChord(q);\n"
    "    if (h <= 0.0) return vec3(0.0);\n"
    "#ifdef VOL_SPHERICAL\n"
    "    float zv = h;\n"
    "#else\n"
    "    float rho = vol_columnRho(q);\n"
    "    float hv2 = 1.0 - 2.0 * vu.curved.x * vu.extra.y - rho * rho;\n"
    "    if (hv2 <= 0.0) return vec3(0.0);\n"
    "    float zv = min(sqrt(hv2), h);\n"
    "#endif\n"
    "    float lam = vol_stretch(vec3(q, -clamp(zOpaque, -h, h)));\n"
    "    float zFar = -min(zv, zOpaque + 0.2 / (lam * vu.curved.x));\n"
    "#endif\n"
    "    if (zv <= zFar) return vec3(0.0);\n"
    "    float s0 = vol_columnS(q, zv);\n"
    "    float sEnd = vol_columnS(q, zFar);\n"
    "    float step = min(sqrt(0.4 / (vol_columnBend(q) * vu.curved.x)), 8.0 / vu.curved.x);\n"
    "    step = max(step, (s0 - sEnd) / 240.0);\n"
    "    VolRay r;\n"
    "    r.u = vec3(0.0);\n"
    "    r.otherImage = false;\n"
    "    r.sOpaque = 0.0;\n"
    "    r.sMax = 0.0;\n"
    "    r.reach = 0.0;\n"
    "    r.fadeEnd = false;\n"
    "    r.q = q;\n"
    "    r.zOpaque = zOpaque;\n"
    "    vec3 light = vec3(0.0);\n"
    "    vec3 last0 = vec3(1e9);\n"
    "    vec3 last1 = vec3(1e9);\n"
    "    int budget = 320;\n"
    "    vec4 X0 = vu.worldFromEye * vol_fromModel(vec3(q, vol_columnZ(q, s0)));\n"
    "    for (int j = 0; j < 256; ++j) {\n"
    "        if (s0 <= sEnd || budget <= 0) break;\n"
    "        float s1 = max(s0 - step, sEnd);\n"
    "        vec4 X1 = vu.worldFromEye * vol_fromModel(vec3(q, vol_columnZ(q, s1)));\n"
    "        light += vol_curveChord(uv, X0, X1, r, last0, last1, budget);\n"
    "        s0 = s1;\n"
    "        X0 = X1;\n"
    "    }\n"
    "    return light;\n"
    "}\n"
    "#endif\n"
    "#endif\n"
    "void main() {\n"
    "    vec2 uv = gl_FragCoord.xy / vu.view.xy;\n"
    // Nel Panorama, oltre i poli o il giro, non c'e' direzione: niente gas.
    "    if (vol_panorama() && panoramaOutside(vol_panoramaAngles(uv))) {\n"
    "        fragColor = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "        return;\n"
    "    }\n"
    "    float d = texelFetch(depthTex, ivec2(gl_FragCoord.xy), 0).r;\n"
    // Da dentro la distanza lungo il raggio; in R3 e da fuori la profondita'
    // dell'occhio (da fuori quella del modello, lineare nell'ortogonale).
    "#if defined(VOL_CURVED) && !defined(VOL_OUTSIDE)\n"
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
    // La passata delle stelle di un oggetto: le sole stelle, sommate al gas
    // gia' composto (che le vela: vol_gasTo).
    "#ifdef VOL_OBJECT\n"
    "    col = vec3(0.0);\n"
    "#endif\n"
    "#ifdef HAS_STARS\n"
    "    vol_setGlobals();\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "#if defined(VOL_OUTSIDE)\n"
    "    col += vol_starsOutside(uv, a.xy, z);\n"
    "#elif defined(VOL_CURVED)\n"
    "    col += vol_starsCurved(uv, normalize(dir), z);\n"
    "#else\n"
    "    col += vol_stars(uv, a, dir, z);\n"
    "#endif\n"
    "#endif\n"
    "    fragColor = vec4(col, gas.a);\n"
    "}\n";

// I VOLUMI DEGLI OGGETTI (scelta dell'utente, 2026-12-11; per ora nelle scene
// R3): ognuno ha il suo codice, i suoi colori e cursori, il suo orologio, ed
// e' fissato all'oggetto. Si sommano in un MEZZO: per ogni cella della griglia
// (stesse colonne e fette) la luce emessa e l'estinzione per unita' di
// lunghezza della scena, a passate, una per volume, in due texture alternate
// (una passata legge quella di prima e scrive l'altra: i compute di GLES non
// leggono e scrivono la stessa immagine rgba16f). La prima passata e' il
// volume della scena, o il mezzo vuoto; poi gli oggetti; poi l'integrazione
// lungo i raggi scrive la griglia di sempre (luce accumulata e trasparenza),
// che la composizione legge come prima. Senza volumi di oggetti resta la
// strada di prima, una passata sola (kComputeMain).
// DENTRO L'OGGETTO: il punto del raggio nello spazio dell'oggetto (la sua posa
// di questo fotogramma, vol_objectFromEye), e il campo che il ray marcher
// disegna, rawField, col blocco dell'oggetto (i suoi cursori, il suo tempo, la
// sezione 4D), dentro la sua scatola di taglio. Il gas c'e' dove il campo e'
// negativo. Il codice del volume trova p, il punto dell'oggetto diviso la
// Scale del volume, e i cursori A..F dell'oggetto.
// LE UNITA': il codice da' luce ed estinzione per unita' di p; il mezzo le
// tiene per unita' della scena (range.w: le unita' di p in un'unita' della
// scena), cosi' volumi di Scale diverse si sommano.
const char *kMediumMain =
    "void main() {\n"
    "    ivec3 g = ivec3(vu.grid.xyz);\n"
    "    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "    if (xy.x >= g.x || xy.y >= g.y) return;\n"
    "    vol_setGlobals();\n"
    "    vec2 uv = (vec2(xy) + 0.5) / vec2(g.xy);\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "    float alongRay = vol_alongRay(dir);\n"
    "    float z0 = vu.range.x;\n"
    "    for (int k = 0; k < g.z; ++k) {\n"
    "        float z1 = vol_depthAt(float(k + 1));\n"
    "        float zm = 0.5 * (z0 + z1);\n"
    "        vec3 eyeP = vol_rayPoint(a, dir, zm);\n"
    "        vec4 add = vec4(0.0);\n"
    "#ifdef VOL_OBJECT\n"
    "        if (vol_inside((vol_objectFromEye * vec4(eyeP, 1.0)).xyz)) {\n"
    "#else\n"
    "        {\n"
    "#endif\n"
    "            vec3 p = (vu.sceneFromEye * vec4(eyeP, 1.0)).xyz;\n"
    "            float len = (z1 - z0) * alongRay * vu.range.w;\n"
    "            footprint = max(len, (vol_ortho() ? 1.0 : zm) * vu.view.w * vu.range.w);\n"
    "            vec4 v = volume(p);\n"
    "            float fade = vol_ortho() ? 1.0 - smoothstep(0.7 * vu.range.y, vu.range.y, abs(zm))\n"
    "                                     : 1.0 - smoothstep(vu.view.z, vu.range.y, zm);\n"
    "            add = max(v, vec4(0.0)) * (fade * vu.extra.x * vu.range.w);\n"
    "        }\n"
    "#ifdef VOL_OBJECT\n"
    "        add += imageLoad(mediumIn, ivec3(xy, k));\n"
    "#endif\n"
    "        imageStore(mediumOut, ivec3(xy, k), add);\n"
    "        z0 = z1;\n"
    "    }\n"
    "}\n";

// Il dentro dell'oggetto di ray marching: nella scatola di taglio, campo
// negativo. Nel blocco del volume di un oggetto le due matrici della scena
// curva (in R3 vuote) portano allo spazio dell'oggetto dall'occhio e da p.
const char *kObjectInside =
    "#define vol_objectFromEye vu.eyeFromWorld\n"
    "#define vol_objectFromP vu.worldFromEye\n"
    "bool vol_inside(vec3 q) {\n"
    "    vec3 bMin = vec3(ubuf.x_min, ubuf.y_min, ubuf.z_min);\n"
    "    vec3 bMax = vec3(ubuf.x_max, ubuf.y_max, ubuf.z_max);\n"
    "    vec3 d = abs(q - (bMax + bMin) * 0.5) - (bMax - bMin) * 0.5;\n"
    "    if (max(d.x, max(d.y, d.z)) > 0.0) return false;\n"
    "    return rawField(q) < 0.0;\n"
    "}\n";

// Il mezzo vuoto, quando il volume della scena e' spento.
const char *kMediumClearMain =
    "void main() {\n"
    "    ivec3 g = ivec3(vu.grid.xyz);\n"
    "    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "    if (xy.x >= g.x || xy.y >= g.y) return;\n"
    "    for (int k = 0; k < g.z; ++k) imageStore(mediumOut, ivec3(xy, k), vec4(0.0));\n"
    "}\n";

// DAL MEZZO ALLA GRIGLIA: come kComputeMain, con luce ed estinzione lette.
const char *kIntegrateMain =
    "void main() {\n"
    "    ivec3 g = ivec3(vu.grid.xyz);\n"
    "    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "    if (xy.x >= g.x || xy.y >= g.y) return;\n"
    "    vec2 uv = (vec2(xy) + 0.5) / vec2(g.xy);\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "    float alongRay = vol_alongRay(dir);\n"
    "    vec3 acc = vec3(0.0);\n"
    "    float T = 1.0;\n"
    "    float z0 = vu.range.x;\n"
    "    for (int k = 0; k < g.z; ++k) {\n"
    "        float z1 = vol_depthAt(float(k + 1));\n"
    "        float len = (z1 - z0) * alongRay;\n"
    "        vec4 m = imageLoad(mediumIn, ivec3(xy, k));\n"
    "        float sigma = m.a;\n"
    "        float tau = exp(-sigma * len);\n"
    "        vec3 sLoc = sigma > 1e-4 ? m.rgb * ((1.0 - tau) / sigma) : m.rgb * len;\n"
    "        acc += T * sLoc;\n"
    "        T *= tau;\n"
    "        imageStore(froxels, ivec3(xy, k), vec4(acc, T));\n"
    "        z0 = z1;\n"
    "    }\n"
    "}\n";

// LA MISURA DEL VOLUME DI UN OGGETTO (scelta dell'utente, 2026-12-11): le
// texture Volumes sono fatte per riempire una scena (Nebula: nubi di ~6
// unita', le stelle che la illuminano a 12-14 dal centro), e dentro una sfera
// di raggio 1 se ne vedeva un frammento buio. Nel volume di un oggetto
// un'unita' dell'oggetto vale kObjectVolumeUnits unita' di p: a Scale 1 una
// sfera di raggio 1 contiene una nebulosa intera.
constexpr float kObjectVolumeUnits = 10.0f;

// I programmi del mezzo (volumeMediumSource).
enum MediumKind { MediumEnv = 0, MediumClear = 1, MediumIntegrate = 2 };

// I binding del compute di un oggetto: 0 e 1 sono del campo (il blocco
// dell'oggetto e la sua texture, come nella sonda della guida); il blocco del
// volume e le due texture del mezzo dopo.
constexpr int kObjBindUbo = 5;
constexpr int kObjBindIn = 6;
constexpr int kObjBindOut = 7;

QString uboBlockAt(int binding)
{
    return QString::fromLatin1(kUboBlock).replace(QStringLiteral("binding = 0"),
                                                  QStringLiteral("binding = %1").arg(binding));
}

template <typename T>
void dropResource(T *&r)
{
    delete r;
    r = nullptr;
}

} // namespace

bool GLWidget::volumeShown() const
{
    // Nelle scene curve da dentro e da fuori (scelte dell'utente, 2026-12-06).
    return m_vol.enabled && m_scene3D && !m_isFlatView && !m_vol.failed;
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
// scena curva (lo spazio e la vista di adesso: i programmi si rifanno
// cambiandoli) anche la geodetica e le carte, e il main suo; da fuori il
// modello della vista e la colonna.
QString GLWidget::volumeSource(bool compute, const QString &userCode) const
{
    const QString code = userCode.trimmed().isEmpty() ? QString::fromLatin1(kTestVolume) : userCode;
    const bool curved = curvedSpace();
    const bool outside = curved && curvedOutsideView();
    QString src = QStringLiteral("#version 450\n");
    if (curved) src += QStringLiteral("#define VOL_CURVED 1\n");
    if (m_spherical) src += QStringLiteral("#define VOL_SPHERICAL 1\n");
    if (outside) src += QStringLiteral("#define VOL_OUTSIDE 1\n");
    if (outside && sphericalChartView()) src += QStringLiteral("#define VOL_TWO_BALLS 1\n");
    if (outside && hyperbolicHalfSpaceView()) src += QStringLiteral("#define VOL_HALFSPACE 1\n");
    if (compute) {
        src += QStringLiteral("layout(local_size_x = %1, local_size_y = %1, local_size_z = 1) in;\n").arg(kGroup);
    }
    src += QString::fromLatin1(kUboBlock);
    if (compute) src += QStringLiteral("layout(binding = 1, rgba16f) uniform writeonly highp image3D froxels;\n");
    src += panoramaShaderCode();
    src += halfSpaceShaderCode();
    src += QString::fromLatin1(kRayFunc);
    if (curved) src += QString::fromLatin1(kCurvedFunc);
    if (outside) {
        // Il centro delle palle della carta ortogonale, lo stesso di surface.vert.
        src += QStringLiteral("const float VOL_BALL_C = %1;\n").arg(kS3ChartBallCentre, 0, 'f', 6);
        src += QString::fromLatin1(kOutsideFunc);
    }
    if (compute) {
        src += QString::fromLatin1(kPrelude);
        src += QStringLiteral("// ---- il codice del volume ----\n") + code + QStringLiteral("\n// ----\n");
        if (curved) src += QString::fromLatin1(kCurvedSample);
        src += QString::fromLatin1(!curved ? kComputeMain : outside ? kOutsideComputeMain : kCurvedComputeMain);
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
    dropResource(m_vol.mediumEnv);
    dropResource(m_vol.mediumClear);
    dropResource(m_vol.integrate);
    dropResource(m_vol.firstSrb);
    dropResource(m_vol.integrateSrb[0]);
    dropResource(m_vol.integrateSrb[1]);
    dropResource(m_vol.medium[0]);
    dropResource(m_vol.medium[1]);
    m_vol.mediumSize = QSize();
    m_vol.mediumEnvBuiltFor.clear();
    // I compute degli oggetti legano il mezzo: si rifanno.
    for (const auto &obj : m_objects) releaseObjectVolume(*obj);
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

// LA GRIGLIA PER UNA VISTA: una colonna ogni tilePx pixel, ma mai oltre
// kVolumeGridMax per lato. 2048 e' il lato massimo di una texture 3D su Metal
// e Direct3D 11, e di solito su OpenGL e Vulkan; QRhi non lo dice (il suo
// TextureSizeMax e' quello delle 2D, 16384). Senza il tetto, Quality al
// massimo (colonne di 2 pixel) su una vista di 5120 (Studio Display a tutto
// schermo, o una cattura grande) chiedeva una griglia di 2560 e Metal fermava
// l'app (2026-12-08). Oltre il tetto le colonne si allargano quanto basta:
// gli shader leggono le dimensioni della griglia dal blocco uniform e la
// campionano in coordinate normalizzate, quindi il disegno e' lo stesso, a
// celle un po' piu' grandi.
QSize GLWidget::volumeGridFor(const QSize &outputSize, int tilePx)
{
    const int w = std::max(1, outputSize.width());
    const int h = std::max(1, outputSize.height());
    const int tile = std::max({ std::max(1, tilePx),
                                (w + kVolumeGridMax - 1) / kVolumeGridMax,
                                (h + kVolumeGridMax - 1) / kVolumeGridMax });
    return QSize((w + tile - 1) / tile, (h + tile - 1) / tile);
}

// LA GRIGLIA DEL GAS (texture 3D, vedi volumeGridFor) e i programmi.
bool GLWidget::ensureVolumeGrid(const QSize &outputSize, bool env)
{
    const QSize grid = volumeGridFor(outputSize, m_vol.tilePx);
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

    // I programmi: una volta per codice, spazio e vista (e quando le risorse
    // cambiano). Un codice che non compila spegne il volume finche' non cambia.
    // Senza il volume della scena (solo volumi di oggetti) niente compute
    // suo, e la composizione senza le sue stelle.
    const int space = m_spherical ? 2 : m_hyperbolic ? 1 : 0;
    const QString key = (env ? QStringLiteral("E") + m_vol.code : QStringLiteral("-"))
                      + QStringLiteral("|%1|%2|%3").arg(quintptr(m_vol.rpCompose)).arg(space).arg(int(curvedView()));
    if (m_vol.programsBuiltFor == key && m_vol.composite && (!env || m_vol.compute)) return true;
    dropResource(m_vol.compute);
    dropResource(m_vol.composite);
    if (env) {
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
    }
    const QShader vs = bakeShader(QByteArray(kCompositeVs), QShader::VertexStage);
    const QShader fs = bakeShader(volumeSource(false, env ? m_vol.code : QString()).toUtf8(), QShader::FragmentStage);
    if (!vs.isValid() || !fs.isValid()) {
        if (env) m_vol.failed = true;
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
        if (env) m_vol.failed = true;
        return false;
    }
    m_vol.programsBuiltFor = key;
    m_vol.error.clear();
    return true;
}

// PRIMA DEL MAIN PASS: le risorse, il blocco uniforme e la griglia del gas.
// false = niente volume in questo fotogramma (il main pass resta quello di sempre).
bool GLWidget::renderVolumeGrid(QRhiCommandBuffer *cb, const QSize &outputSize,
                                QRhiResourceUpdateBatch *&updates, const std::vector<UboData> &ubos)
{
    m_vol.starObjects.clear();
    const bool envOn = volumeShown();
    const std::vector<SurfaceObject *> objs = objectVolumesToDraw();
    if ((!envOn && objs.empty()) || outputSize.isEmpty() || ubos.empty()) return false;
    if (!rhi()->isFeatureSupported(QRhi::Compute) || !rhi()->isFeatureSupported(QRhi::ThreeDimensionalTextures)) {
        if (envOn) m_vol.failed = true;
        for (SurfaceObject *o : objs) o->volume.failed = true;
        return false;
    }
    if (!ensureVolumeTargets(outputSize) || !ensureVolumeGrid(outputSize, envOn)) return false;
    const UboData &env = ubos.front();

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
    // DA FUORI (scena curva) la camera e' ortogonale anche nella stereografica
    // di S3 (PerspectiveWide4D), e le fette coprono il modello: nelle palle da
    // -1 a 1, nella stereografica fino al far della proiezione (simmetrica:
    // m_projection(2,2) = -1 / far), uniformi nell'angolo (kRayFunc).
    const bool outside = curved && curvedOutsideView();
    const bool stereographic = outside && m_spherical && !sphericalChartView();
    const bool ortho = outside || (!curved && projectionMode == Ortho4D);
    // IL PANORAMA (scene R3): fette in distanza dalla camera, la finestra della
    // sfera in curved (kRayFunc). tanHalf e' gia' la mezza altezza in radianti
    // (effectiveCameraFov, panoramaFov): lato di una colonna e di un pixel come
    // in prospettiva.
    const bool panorama = panoramaView();
    // NEL SEMISPAZIO DI H3 (VOL_HALFSPACE) la proiezione e' l'ortogonale per la
    // vista inclinata (halfSpaceProjection, con lo spostamento di una cattura):
    // al volume l'ortogonale da sola, nell'occhio, e la vista va in
    // sceneFromEye, dall'occhio alla carta (kOutsideFunc).
    const bool halfSpace = outside && hyperbolicHalfSpaceView();
    const QMatrix4x4 hsView = halfSpace ? halfSpaceView() : QMatrix4x4();
    const QMatrix4x4 eyeProj = halfSpace ? m_projection * hsView.inverted() : m_projection;
    const float orthoHalfH = std::abs(eyeProj(1, 1)) > 1e-12f ? 1.0f / std::abs(eyeProj(1, 1)) : 1.0f;

    VolumeUbo u;
    std::memset(&u, 0, sizeof(u));
    if (halfSpace) {
        const QMatrix4x4 eyeToChart = hsView.inverted();
        std::memcpy(u.sceneFromEye, eyeToChart.constData(), sizeof(u.sceneFromEye));
    } else {
        std::memcpy(u.sceneFromEye, sceneFromEye.constData(), sizeof(u.sceneFromEye));
    }
    const QMatrix4x4 invProj = eyeProj.inverted();
    std::memcpy(u.invProj, invProj.constData(), sizeof(u.invProj));
    u.grid[0] = float(m_vol.gridSize.width());
    u.grid[1] = float(m_vol.gridSize.height());
    u.grid[2] = float(kSlices);
    u.grid[3] = rhi()->isYUpInFramebuffer() ? 1.0f : -1.0f;
    u.range[0] = ortho ? 0.0f : nearZ;
    u.range[1] = farZ;
    u.range[2] = ortho ? 0.0f : std::log(farZ / nearZ);
    u.range[3] = 1.0f / m_vol.scale;
    if (outside) {
        const float far = std::abs(eyeProj(2, 2)) > 1e-12f ? 1.0f / std::abs(eyeProj(2, 2)) : 1.0f;
        u.range[0] = stereographic ? -std::atan(far) : halfSpace ? -far : -1.0f;
        u.range[1] = stereographic ? std::atan(far) : halfSpace ? far : 1.0f;
    }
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
    u.extra[2] = panorama ? -1.0f : stereographic ? 2.0f : ortho ? 1.0f : 0.0f;
    u.extra[3] = wholeTurn ? 1.0f : 0.0f;
    if (panorama) {
        const float aspect = float(outputSize.width()) / float(std::max(1, outputSize.height()));
        u.curved[0] = tanHalf * aspect;
        u.curved[1] = tanHalf;
        u.curved[2] = m_captureShift.x();
        u.curved[3] = m_captureShift.y();
    }
    if (curved) {
        // La camera nel mondo girato dall'ambiente (come il reticolo) e la sua
        // inversa, colonna per colonna come le mat4 di GLSL. Da fuori chi
        // guarda e' la palla (curvedViewer: l'orientamento della camera
        // portato nel centro, nelle due palle anche lo scorrimento), come per
        // il reticolo; da dentro e' la camera stessa.
        const Space4::Matrix camera = curvedViewer(curvedWorldCamera());
        const Space4::Matrix inverse = curvedGeometry().inverse(camera);
        for (int col = 0; col < 4; ++col)
            for (int row = 0; row < 4; ++row) {
                u.worldFromEye[col * 4 + row] = float(camera.m[row][col]);
                u.eyeFromWorld[col * 4 + row] = float(inverse.m[row][col]);
            }
        u.curved[0] = radius / m_vol.scale;
        u.curved[1] = (m_spherical && !outside) ? float(m_s3FogDensity) : 0.0f;   // la nebbia e' da dentro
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
    const int groupsX = (m_vol.gridSize.width() + kGroup - 1) / kGroup;
    const int groupsY = (m_vol.gridSize.height() + kGroup - 1) / kGroup;

    if (objs.empty()) {
        cb->beginComputePass(updates);
        updates = nullptr;
        cb->setComputePipeline(m_vol.compute);
        cb->setShaderResources(m_vol.computeSrb);
        cb->dispatch(groupsX, groupsY, 1);
        cb->endComputePass();
        return true;
    }

    // I VOLUMI DEGLI OGGETTI (kMediumMain): il mezzo, a passate.
    if (!ensureVolumeMedium(envOn)) return false;
    std::vector<SurfaceObject *> ready;
    for (SurfaceObject *o : objs)
        if (ensureObjectVolumePipeline(*o)) ready.push_back(o);
    if (!envOn && ready.empty()) return false;
    for (SurfaceObject *o : ready) {
        // Il blocco del volume dell'oggetto: quello della scena (griglia,
        // fette, vista), col punto dell'oggetto, i suoi cursori, il suo tempo,
        // i suoi colori e la sua densita'. La posa e' quella di questo
        // fotogramma (prepareObjectUniforms, gia' fatto).
        const auto it = std::find_if(m_objects.begin(), m_objects.end(),
                                     [o](const auto &p) { return p.get() == o; });
        const size_t index = size_t(it - m_objects.begin());
        const UboData &ou = index < ubos.size() ? ubos[index] : env;
        const QMatrix4x4 objectFromEye = o->model.inverted() * m_view.inverted();
        const float modelScale = std::max(o->model.column(0).toVector3D().length(), 1e-6f);
        const float pPerObject = kObjectVolumeUnits / o->volume.scale;
        QMatrix4x4 pFromEye;
        pFromEye.scale(pPerObject);
        pFromEye *= objectFromEye;
        QMatrix4x4 objectFromP;
        objectFromP.scale(1.0f / pPerObject);
        VolumeUbo uo = u;
        std::memcpy(uo.sceneFromEye, pFromEye.constData(), sizeof(uo.sceneFromEye));
        std::memcpy(uo.eyeFromWorld, objectFromEye.constData(), sizeof(uo.eyeFromWorld));
        std::memcpy(uo.worldFromEye, objectFromP.constData(), sizeof(uo.worldFromEye));
        uo.range[3] = pPerObject / modelScale;
        uo.params[0] = kClockOrigin + o->volume.time;
        uo.params[1] = ou.mathParams2.x();
        uo.params[2] = ou.mathParams2.y();
        uo.params[3] = ou.mathParams2.z();
        uo.params2[0] = ou.mathParams.x();
        uo.params2[1] = ou.mathParams.y();
        uo.params2[2] = ou.mathParams.z();
        uo.params2[3] = ou.mathParams.w();
        uo.col1[0] = o->volume.col1.x(); uo.col1[1] = o->volume.col1.y(); uo.col1[2] = o->volume.col1.z();
        uo.col2[0] = o->volume.col2.x(); uo.col2[1] = o->volume.col2.y(); uo.col2[2] = o->volume.col2.z();
        uo.extra[0] = o->volume.density;
        updates->updateDynamicBuffer(o->volume.ubo, 0, sizeof(uo), &uo);
    }

    // LE STELLE degli oggetti, per la composizione: i binding ora, fuori dai passi.
    for (SurfaceObject *o : ready) {
        if (!ensureObjectVolumeStars(*o)) continue;
        using B = QRhiShaderResourceBinding;
        o->volume.starsSrb->setBindings(
            { B::uniformBufferWithDynamicOffset(0, B::FragmentStage, o->ubo, sizeof(UboData)),
              B::sampledTexture(1, B::FragmentStage, o->surfaceTexture ? o->surfaceTexture : m_dummyTexture, m_sampler),
              B::uniformBuffer(kObjBindUbo, B::FragmentStage, o->volume.ubo),
              B::sampledTexture(kObjBindIn, B::FragmentStage, m_vol.depth, m_vol.nearest),
              B::sampledTexture(kObjBindOut, B::FragmentStage, m_vol.froxels, m_vol.linear) });
        o->volume.starsSrb->updateResources();
        m_vol.starObjects.push_back(o);
    }

    // La prima passata (il volume della scena, o il mezzo vuoto) in medium[0];
    // poi un oggetto per passata, da una texture all'altra; poi la griglia.
    cb->beginComputePass(updates);
    updates = nullptr;
    cb->setComputePipeline(envOn ? m_vol.mediumEnv : m_vol.mediumClear);
    cb->setShaderResources(m_vol.firstSrb);
    cb->dispatch(groupsX, groupsY, 1);
    cb->endComputePass();
    int cur = 0;
    for (SurfaceObject *o : ready) {
        setObjectVolumeBindings(*o, cur);
        o->volume.srb->updateResources();
        cb->beginComputePass();
        cb->setComputePipeline(o->volume.compute);
        const QRhiCommandBuffer::DynamicOffset dyn(0, 0);
        cb->setShaderResources(o->volume.srb, 1, &dyn);
        cb->dispatch(groupsX, groupsY, 1);
        cb->endComputePass();
        cur = 1 - cur;
    }
    cb->beginComputePass();
    cb->setComputePipeline(m_vol.integrate);
    cb->setShaderResources(m_vol.integrateSrb[cur]);
    cb->dispatch(groupsX, groupsY, 1);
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
    // Le stelle dei volumi degli oggetti, sommate (renderVolumeGrid le ha preparate).
    for (SurfaceObject *o : m_vol.starObjects) {
        cb->setGraphicsPipeline(o->volume.stars);
        cb->setViewport(QRhiViewport(0, 0, outputSize.width(), outputSize.height()));
        const QRhiCommandBuffer::DynamicOffset dyn(0, 0);
        cb->setShaderResources(o->volume.starsSrb, 1, &dyn);
        cb->draw(3);
    }
    cb->endPass();
    cb->beginPass(m_vol.rtRest, QColor(0, 0, 0, 0), { 1.0f, 0 });
}

// =====================================================================
// I VOLUMI DEGLI OGGETTI (kMediumMain; scelta dell'utente, 2026-12-11)
// =====================================================================

SurfaceObject *GLWidget::objectAt(int index) const
{
    return index > 0 && index < int(m_objects.size()) ? m_objects[size_t(index)].get() : nullptr;
}

std::vector<SurfaceObject *> GLWidget::objectVolumesToDraw() const
{
    std::vector<SurfaceObject *> list;
    if (m_isFlatView || !m_scene3D || curvedSpace()) return list;
    for (size_t k = 1; k < m_objects.size(); ++k) {
        SurfaceObject &o = *m_objects[k];
        if (o.volume.enabled && o.engineMode == SurfaceObject::ModeImplicit && o.ubo && isOnStage(o))
            list.push_back(&o);
    }
    return list;
}

bool GLWidget::anyVolumeShown() const
{
    return volumeShown() || !objectVolumesToDraw().empty();
}

void GLWidget::setObjectVolumeEnabled(int index, bool on)
{
    SurfaceObject *o = objectAt(index);
    if (!o || o->volume.enabled == on) return;
    o->volume.enabled = on;
    update();
}

void GLWidget::setObjectVolumeCode(int index, const QString &code)
{
    SurfaceObject *o = objectAt(index);
    if (!o || o->volume.code == code) return;
    o->volume.code = code;
    o->volume.failed = false;
    o->volume.error.clear();
    o->volume.builtFor.clear();   // il compute si rifa' al prossimo frame
    update();
}

void GLWidget::setObjectVolumeColors(int index, const QColor &c1, const QColor &c2)
{
    SurfaceObject *o = objectAt(index);
    if (!o) return;
    o->volume.col1 = QVector3D(c1.redF(), c1.greenF(), c1.blueF());
    o->volume.col2 = QVector3D(c2.redF(), c2.greenF(), c2.blueF());
    update();
}

void GLWidget::setObjectVolumeScale(int index, float scale)
{
    if (SurfaceObject *o = objectAt(index)) {
        o->volume.scale = std::max(scale, 1e-3f);
        update();
    }
}

void GLWidget::setObjectVolumeDensity(int index, float density)
{
    if (SurfaceObject *o = objectAt(index)) {
        o->volume.density = std::max(density, 0.0f);
        update();
    }
}

void GLWidget::setObjectVolumeAnimating(int index, bool animating)
{
    SurfaceObject *o = objectAt(index);
    if (!o) return;
    o->volume.animating = animating;
    if (animating && m_animTimer && !m_animTimer->isActive()) {
        m_surfaceTimer.restart();   // azzera la base del dt: niente salti
        m_animTimer->start();
    }
}

void GLWidget::resetObjectVolumeTime(int index)
{
    if (SurfaceObject *o = objectAt(index)) {
        o->volume.time = 0.0f;
        update();
    }
}

bool GLWidget::objectVolumeEnabled(int index) const
{
    const SurfaceObject *o = objectAt(index);
    return o && o->volume.enabled;
}

bool GLWidget::objectVolumeAnimating(int index) const
{
    const SurfaceObject *o = objectAt(index);
    return o && o->volume.animating;
}

float GLWidget::objectVolumeTime(int index) const
{
    const SurfaceObject *o = objectAt(index);
    return o ? o->volume.time : 0.0f;
}

QString GLWidget::objectVolumeError(int index) const
{
    const SurfaceObject *o = objectAt(index);
    return o ? o->volume.error : QString();
}

bool GLWidget::objectVolumeHasInside(int index) const
{
    const SurfaceObject *o = objectAt(index);
    return o && o->engineMode == SurfaceObject::ModeImplicit && m_scene3D && !curvedSpace();
}

bool GLWidget::objectVolumeShown(int index) const
{
    const SurfaceObject *o = objectAt(index);
    return o && o->volume.enabled && !o->volume.failed && objectVolumeHasInside(index) && isOnStage(*o)
           && !m_isFlatView && rhi() && rhi()->isFeatureSupported(QRhi::Compute);
}

// IL COMPUTE DI UN OGGETTO: il campo del suo ray marcher (la stessa parte che
// legge la sonda della guida), poi il blocco del volume, il mezzo, il raggio,
// il dentro, cio' che il codice trova, il codice e il main del mezzo.
QString GLWidget::objectVolumeSource(SurfaceObject &o, const QString &code)
{
    const QString lib = implicitFieldLibrary(createImplicitFragmentShader(o, 0));
    if (lib.isEmpty()) return QString();
    const QString userCode = code.trimmed().isEmpty() ? QString::fromLatin1(kTestVolume) : code;
    QString src = lib;
    src += QStringLiteral("\n#define VOL_OBJECT 1\n");
    src += QStringLiteral("layout(local_size_x = %1, local_size_y = %1, local_size_z = 1) in;\n").arg(kGroup);
    src += uboBlockAt(kObjBindUbo);
    src += QStringLiteral("layout(binding = %1, rgba16f) uniform readonly highp image3D mediumIn;\n").arg(kObjBindIn);
    src += QStringLiteral("layout(binding = %1, rgba16f) uniform writeonly highp image3D mediumOut;\n").arg(kObjBindOut);
    // Panorama e semispazio li porta gia' il campo (createImplicitFragmentShader).
    src += QString::fromLatin1(kRayFunc);
    src += QString::fromLatin1(kObjectInside);
    src += QString::fromLatin1(kPrelude);
    src += QStringLiteral("// ---- il codice del volume ----\n") + userCode + QStringLiteral("\n// ----\n");
    src += QString::fromLatin1(kMediumMain);
    return src;
}

// I PROGRAMMI DEL MEZZO: il volume della scena, il mezzo vuoto, l'integrazione.
QString GLWidget::volumeMediumSource(int kind, const QString &code) const
{
    QString src = QStringLiteral("#version 450\n");
    src += QStringLiteral("layout(local_size_x = %1, local_size_y = %1, local_size_z = 1) in;\n").arg(kGroup);
    src += QString::fromLatin1(kUboBlock);
    if (kind == MediumIntegrate) {
        src += QStringLiteral("layout(binding = 1, rgba16f) uniform writeonly highp image3D froxels;\n");
        src += QStringLiteral("layout(binding = 2, rgba16f) uniform readonly highp image3D mediumIn;\n");
    } else {
        src += QStringLiteral("layout(binding = 1, rgba16f) uniform writeonly highp image3D mediumOut;\n");
    }
    src += panoramaShaderCode();
    src += halfSpaceShaderCode();
    src += QString::fromLatin1(kRayFunc);
    if (kind == MediumEnv) {
        src += QString::fromLatin1(kPrelude);
        const QString userCode = code.trimmed().isEmpty() ? QString::fromLatin1(kTestVolume) : code;
        src += QStringLiteral("// ---- il codice del volume ----\n") + userCode + QStringLiteral("\n// ----\n");
        src += QString::fromLatin1(kMediumMain);
    } else {
        src += QString::fromLatin1(kind == MediumClear ? kMediumClearMain : kIntegrateMain);
    }
    return src;
}

// IL MEZZO: le due texture (della grandezza della griglia), i binding della
// prima passata e dell'integrazione, e i loro programmi.
bool GLWidget::ensureVolumeMedium(bool env)
{
    using B = QRhiShaderResourceBinding;
    if (m_vol.mediumSize != m_vol.gridSize || !m_vol.medium[0] || !m_vol.medium[1]) {
        dropResource(m_vol.firstSrb);
        dropResource(m_vol.integrateSrb[0]);
        dropResource(m_vol.integrateSrb[1]);
        dropResource(m_vol.medium[0]);
        dropResource(m_vol.medium[1]);
        for (QRhiTexture *&t : m_vol.medium) {
            t = rhi()->newTexture(QRhiTexture::RGBA16F, m_vol.gridSize.width(), m_vol.gridSize.height(), kSlices, 1,
                                  QRhiTexture::ThreeDimensional | QRhiTexture::UsedWithLoadStore);
            if (!t->create()) {
                dropResource(m_vol.medium[0]);
                dropResource(m_vol.medium[1]);
                return false;
            }
        }
        m_vol.mediumSize = m_vol.gridSize;
    }
    if (!m_vol.firstSrb) {
        m_vol.firstSrb = rhi()->newShaderResourceBindings();
        m_vol.firstSrb->setBindings({ B::uniformBuffer(0, B::ComputeStage, m_vol.ubo),
                                      B::imageStore(1, B::ComputeStage, m_vol.medium[0], 0) });
        if (!m_vol.firstSrb->create()) return false;
    }
    for (int p = 0; p < 2; ++p) {
        if (m_vol.integrateSrb[p]) continue;
        m_vol.integrateSrb[p] = rhi()->newShaderResourceBindings();
        m_vol.integrateSrb[p]->setBindings({ B::uniformBuffer(0, B::ComputeStage, m_vol.ubo),
                                             B::imageStore(1, B::ComputeStage, m_vol.froxels, 0),
                                             B::imageLoad(2, B::ComputeStage, m_vol.medium[p], 0) });
        if (!m_vol.integrateSrb[p]->create()) return false;
    }
    const auto build = [this](QRhiComputePipeline *&pipeline, const QString &src, QRhiShaderResourceBindings *srb,
                              QString *error) {
        QShader cs;
        if (!TubeCurveSampler::bakeCompute(rhi(), src, &cs, error)) return false;
        pipeline = rhi()->newComputePipeline();
        pipeline->setShaderStage({ QRhiShaderStage::Compute, cs });
        pipeline->setShaderResourceBindings(srb);
        if (pipeline->create()) return true;
        dropResource(pipeline);
        return false;
    };
    QString error;
    if (!m_vol.integrate && !build(m_vol.integrate, volumeMediumSource(MediumIntegrate, QString()),
                                   m_vol.integrateSrb[0], &error)) {
        qWarning().noquote() << "Volume: l'integrazione del mezzo non compila:" << error;
        return false;
    }
    if (env) {
        if (!m_vol.mediumEnv || m_vol.mediumEnvBuiltFor != m_vol.code) {
            dropResource(m_vol.mediumEnv);
            if (!build(m_vol.mediumEnv, volumeMediumSource(MediumEnv, m_vol.code), m_vol.firstSrb, &m_vol.error)) {
                qWarning().noquote() << "Volume: il codice non compila (mezzo):" << m_vol.error;
                m_vol.failed = true;
                return false;
            }
            m_vol.mediumEnvBuiltFor = m_vol.code;
        }
    } else if (!m_vol.mediumClear
               && !build(m_vol.mediumClear, volumeMediumSource(MediumClear, QString()), m_vol.firstSrb, &error)) {
        qWarning().noquote() << "Volume: il mezzo vuoto non compila:" << error;
        return false;
    }
    return true;
}

void GLWidget::setObjectVolumeBindings(SurfaceObject &o, int cur)
{
    using B = QRhiShaderResourceBinding;
    // Il blocco dell'oggetto (o.ubo, che puo' essere rifatto piu' grande: si
    // riaggancia a ogni passata) e la sua texture, che il campo puo' leggere.
    o.volume.srb->setBindings({ B::uniformBufferWithDynamicOffset(0, B::ComputeStage, o.ubo, sizeof(UboData)),
                                B::sampledTexture(1, B::ComputeStage,
                                                  o.surfaceTexture ? o.surfaceTexture : m_dummyTexture, m_sampler),
                                B::uniformBuffer(kObjBindUbo, B::ComputeStage, o.volume.ubo),
                                B::imageLoad(kObjBindIn, B::ComputeStage, m_vol.medium[cur], 0),
                                B::imageStore(kObjBindOut, B::ComputeStage, m_vol.medium[1 - cur], 0) });
}

// Il compute di un oggetto: una volta per codice e per pipeline del marcher
// (implicitPipelineGen: equazione, script, rilievi, sezione). Un codice o un
// campo che non compilano lo spengono finche' non cambiano.
bool GLWidget::ensureObjectVolumePipeline(SurfaceObject &o)
{
    SurfaceObject::Volume &v = o.volume;
    const QString key = QString::number(o.implicitPipelineGen) + QLatin1Char('|') + v.code;
    if (v.builtFor == key) return v.compute != nullptr;
    dropResource(v.compute);
    dropResource(v.srb);
    v.builtFor = key;
    v.failed = false;
    const QString src = objectVolumeSource(o, v.code);
    QShader cs;
    if (src.isEmpty() || !TubeCurveSampler::bakeCompute(rhi(), src, &cs, &v.error)) {
        if (src.isEmpty()) v.error = QStringLiteral("the object has no ray marching field");
        qWarning().noquote() << "Volume dell'oggetto: non compila:" << v.error;
        v.failed = true;
        return false;
    }
    if (!v.ubo) {
        v.ubo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(VolumeUbo));
        if (!v.ubo->create()) {
            dropResource(v.ubo);
            v.failed = true;
            return false;
        }
    }
    v.srb = rhi()->newShaderResourceBindings();
    setObjectVolumeBindings(o, 0);
    v.compute = rhi()->newComputePipeline();
    v.compute->setShaderStage({ QRhiShaderStage::Compute, cs });
    v.compute->setShaderResourceBindings(v.srb);
    if (!v.srb->create() || !v.compute->create()) {
        dropResource(v.compute);
        dropResource(v.srb);
        v.failed = true;
        return false;
    }
    v.error.clear();
    return true;
}

bool GLWidget::validateObjectVolumeCode(int index, const QString &code, QString *error)
{
    if (error) error->clear();
    SurfaceObject *o = objectAt(index);
    if (!rhi() || !o) return true;
    // Col dentro: col campo dell'oggetto. Senza (una superficie parametrica):
    // la sola sintassi, come il volume della scena.
    const QString src = objectVolumeHasInside(index) ? objectVolumeSource(*o, code) : volumeSource(true, code);
    QShader cs;
    return !src.isEmpty() && TubeCurveSampler::bakeCompute(rhi(), src, &cs, error);
}

void GLWidget::releaseObjectVolume(SurfaceObject &o)
{
    dropResource(o.volume.compute);
    dropResource(o.volume.srb);
    dropResource(o.volume.stars);
    dropResource(o.volume.starsSrb);
    dropResource(o.volume.ubo);
    o.volume.builtFor.clear();
    o.volume.starsBuiltFor.clear();
    m_vol.starObjects.erase(std::remove(m_vol.starObjects.begin(), m_vol.starObjects.end(), &o), m_vol.starObjects.end());
}

// LE STELLE DEL VOLUME DI UN OGGETTO (scelta dell'utente, 2026-12-11): la
// composizione delle stelle della scena (kCompositeMain, vol_stars) col campo
// dell'oggetto, nel suo p, e solo le stelle che cadono dentro di lui; il gas
// davanti (la griglia, che ha anche il suo) le vela. Si sommano a cio' che la
// composizione ha gia' scritto. Solo se il codice ha la funzione star.
bool GLWidget::ensureObjectVolumeStars(SurfaceObject &o)
{
    SurfaceObject::Volume &v = o.volume;
    static const QRegularExpression starRe(QStringLiteral("\\bfloat\\s+star\\s*\\("));
    if (!v.code.contains(starRe)) return false;
    const QString key = v.builtFor + QStringLiteral("|%1").arg(quintptr(m_vol.rpCompose));
    if (v.starsBuiltFor == key) return v.stars != nullptr;
    dropResource(v.stars);
    dropResource(v.starsSrb);
    v.starsBuiltFor = key;
    const QString lib = implicitFieldLibrary(createImplicitFragmentShader(o, 0));
    if (lib.isEmpty() || !m_vol.rpCompose) return false;
    QString composite = QString::fromLatin1(kCompositeMain);
    composite.replace(QStringLiteral("binding = 1) uniform highp sampler2D depthTex"),
                      QStringLiteral("binding = %1) uniform highp sampler2D depthTex").arg(kObjBindIn));
    composite.replace(QStringLiteral("binding = 2) uniform highp sampler3D froxels"),
                      QStringLiteral("binding = %1) uniform highp sampler3D froxels").arg(kObjBindOut));
    QString src = lib;
    src += QStringLiteral("\n#define VOL_OBJECT 1\n#define HAS_STARS 1\n");
    src += uboBlockAt(kObjBindUbo);
    src += QString::fromLatin1(kRayFunc);
    src += QString::fromLatin1(kObjectInside);
    src += QString::fromLatin1(kPrelude);
    src += QStringLiteral("// ---- il codice del volume ----\n") + v.code + QStringLiteral("\n// ----\n");
    src += composite;
    const QShader vs = bakeShader(QByteArray(kCompositeVs), QShader::VertexStage);
    const QShader fs = bakeShader(src.toUtf8(), QShader::FragmentStage);
    if (!vs.isValid() || !fs.isValid()) {
        qWarning().noquote() << "Volume dell'oggetto: le stelle non compilano:" << m_lastCompilationError;
        return false;
    }
    using B = QRhiShaderResourceBinding;
    v.starsSrb = rhi()->newShaderResourceBindings();
    v.starsSrb->setBindings({ B::uniformBufferWithDynamicOffset(0, B::FragmentStage, o.ubo, sizeof(UboData)),
                              B::sampledTexture(1, B::FragmentStage, o.surfaceTexture ? o.surfaceTexture : m_dummyTexture,
                                                m_sampler),
                              B::uniformBuffer(kObjBindUbo, B::FragmentStage, v.ubo),
                              B::sampledTexture(kObjBindIn, B::FragmentStage, m_vol.depth, m_vol.nearest),
                              B::sampledTexture(kObjBindOut, B::FragmentStage, m_vol.froxels, m_vol.linear) });
    // Le stelle si sommano: la luce, l'alfa della vista resta.
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::One;
    blend.srcAlpha = QRhiGraphicsPipeline::Zero;
    blend.dstAlpha = QRhiGraphicsPipeline::One;
    v.stars = rhi()->newGraphicsPipeline();
    v.stars->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
    v.stars->setSampleCount(1);
    v.stars->setDepthTest(false);
    v.stars->setDepthWrite(false);
    v.stars->setCullMode(QRhiGraphicsPipeline::None);
    v.stars->setTargetBlends({ blend });
    v.stars->setShaderResourceBindings(v.starsSrb);
    v.stars->setRenderPassDescriptor(m_vol.rpCompose);
    if (!v.starsSrb->create() || !v.stars->create()) {
        dropResource(v.stars);
        dropResource(v.starsSrb);
        return false;
    }
    return true;
}
