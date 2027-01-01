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
                              // NEL BLOCCO DI UN OGGETTO (kObjectInside): view.z = il volume della scena
                              // e' acceso, extra.w = l'oggetto e' opaco
    // LA SCENA CURVA (VOL_CURVED; zero in R3):
    float worldFromEye[16];   // la camera nel mondo girato dall'ambiente (curvedWorldCamera): occhio -> mondo
    float eyeFromWorld[16];   // la sua inversa
    float curved[4];          // p per raggio (raggio / Scale), nebbia di S3 per raggio, raggio (unita' della
                              // scena), passo delle corde delle stelle (unita' della scena). NEL PANORAMA
                              // (R3, extra.z = -1): radianti per unita' NDC in x e y, spostamento di una cattura
    float holes[4];           // L'INTERNO DEGLI OGGETTI (kHolesFunc): il posto di questo oggetto (texel di
                              // rangeTex), quanti oggetti hanno la lista, il primo strato di questo
                              // (-1 = senza lista) e quanti strati
    float fog[4];             // il colore della nebbia di S3 (il fondo, come UboData::u_fog), per i corpi solidi
};
static_assert(sizeof(VolumeUbo) == 432, "VolumeUbo: blocco std140 di 432 byte");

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
    "    vec4 holes;\n"
    "    vec4 fog;\n"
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
// VOL_Z_FIRST: "dalla camera", la profondita' di un tratto che comincia prima di
// tutto. Da fuori (scena curva) le profondita' del modello sono anche negative.
const char *kRayFunc =
    "#ifdef VOL_OUTSIDE\n"
    "const float VOL_Z_FIRST = -1.0e30;\n"
    "#else\n"
    "const float VOL_Z_FIRST = 0.0;\n"
    "#endif\n"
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
    // profondita' d del pixel; il fondo (d = 1) e' infinito. In H3 la
    // profondita' e' quella di un punto sul raggio a d / (1 + d) (raggi); in S3
    // e' lineare nella distanza, fino a VOL_S3_DEPTH_FAR raggi
    // (GLWidget::sphericalDepthShaderCode).
    "float vol_opaqueDistance(vec2 uv, float d) {\n"
    "    if (d >= 1.0) return 1e30;\n"
    "#ifdef VOL_SPHERICAL\n"
    "    return d * VOL_S3_DEPTH_FAR * vu.curved.z;\n"
    "#else\n"
    "    vec2 ndc = vec2(uv.x * 2.0 - 1.0, vu.grid.w * (uv.y * 2.0 - 1.0));\n"
    "    vec4 e = vu.invProj * vec4(ndc, 2.0 * d - 1.0, 1.0);\n"
    "    vec3 q = e.xyz / e.w;\n"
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
    "}\n"
    // Fin dove vale il raggio dato a solid (kSolidWalk): nelle scene curve e' dritto
    // solo per un tratto.
    "float vol_rayEnd = 0.0;\n"
    // La carta di S3 di cui si cercano i corpi solidi (kSolidWalk), -1 = una sola.
    "int vol_chart = -1;\n"
    "bool vol_owns(vec3 centre) {\n"
    "#ifdef VOL_SPHERICAL\n"
    "    if (vol_chart < 0) return true;\n"
    "    bool closer = vol_radius(vol_chartToWorld(centre, vol_chart)) < 0.5 * VOL_PI;\n"
    "    return closer == (vol_chart == 0);\n"
    "#else\n"
    "    return true;\n"
    "#endif\n"
    "}\n";

// IL VOLUME DI PROVA, finche' la libreria non ne da' uno: nuvole colorate.
const char *kTestVolume =
    "vec4 volume(vec3 p) {\n"
    "    float n = vol_fbm(p * 0.35, 5);\n"
    "    float dens = smoothstep(0.48, 0.75, n);\n"
    "    vec3 col = mix(u_col2, u_col1, vol_fbm(p * 0.2 + 7.0, 3));\n"
    "    return vec4(col * dens * 0.5, dens * 0.35);\n"
    "}\n";

// I CORPI SOLIDI (la funzione solid, facoltativa; 2027-01-01, per lo sciame di
// asteroidi). Il gas sta in una griglia di colonne larghe e 64 fette: una roccia
// li' e' una macchia, e le stelle sono solo luce, non coprono niente. Come le
// stelle, i corpi si chiedono al codice pixel per pixel, una cella di p (lato 1)
// dopo l'altra lungo il raggio:
//   float solid(vec3 cell, vec3 ro, vec3 rd, float t0, float t1, out vec4 color)
// il raggio ro + rd * d, e il suo tratto [t0, t1] nella cella; torna la d del
// punto toccato, color.rgb la luce che il corpo manda e color.a quanto copre (0 =
// niente; fra 0 e 1 sui bordi, che cosi' sono lisci). footprint e' li' la
// grandezza di un pixel, in p. Un corpo puo' essere piu' grande di una cella: ogni
// cella mostra solo il suo tratto, e chi lo scrive cerca in tutte quelle che occupa
// (o lo segue una volta fino a vol_rayEnd, dove il raggio finisce o piega).
// Chi viene prima copre chi viene dopo: il gas, le stelle e la scena dietro. I
// trasparenti e le linee si disegnano dopo il volume, e un corpo non li copre (come
// non li vela il gas).
// IN S3 le due carte hanno ciascuna i suoi corpi: vol_owns(centro) dice se un corpo
// e' della carta che si sta guardando (fuori da S3 sempre), cosi' si disegna intero
// e una volta sola.
const char *kSolidWalk =
    "#ifdef HAS_SOLIDS\n"
    "struct VolWalk {\n"
    "    vec3 ro;\n"
    "    vec3 rd;\n"
    "    vec3 cell;\n"
    "    vec3 st;\n"
    "    vec3 tDelta;\n"
    "    vec3 tMax;\n"
    "    float from;\n"
    "    float to;\n"
    "    float pixel0;\n"
    "    float pixel1;\n"
    "};\n"
    "int vol_solidBudget = 0;\n"
    "VolWalk vol_walk(vec3 ro, vec3 rd, float from, float to, float pixel0, float pixel1) {\n"
    "    VolWalk w;\n"
    "    w.ro = ro;\n"
    "    w.rd = rd;\n"
    "    w.cell = floor(ro + rd * from);\n"
    "    w.st = vec3(rd.x < 0.0 ? -1.0 : 1.0, rd.y < 0.0 ? -1.0 : 1.0, rd.z < 0.0 ? -1.0 : 1.0);\n"
    "    w.tDelta = 1.0 / max(abs(rd), vec3(1e-6));\n"
    "    w.tMax = (w.st * (w.cell - ro) + w.st * 0.5 + 0.5) * w.tDelta;\n"
    "    w.from = from;\n"
    "    w.to = to;\n"
    "    w.pixel0 = pixel0;\n"
    "    w.pixel1 = pixel1;\n"
    "    vol_rayEnd = to;\n"
    "    return w;\n"
    "}\n"
    // Il prossimo corpo lungo il tratto; falso se non ce ne sono piu'.
    "bool vol_nextSolid(inout VolWalk w, out float at, out vec4 color) {\n"
    "    at = 0.0;\n"
    "    color = vec4(0.0);\n"
    "    for (int i = 0; i < 320; ++i) {\n"
    "        if (w.from >= w.to || vol_solidBudget <= 0) return false;\n"
    "        --vol_solidBudget;\n"
    "        vec3 cell = w.cell;\n"
    "        float t0 = w.from;\n"
    "        float leave = min(w.tMax.x, min(w.tMax.y, w.tMax.z));\n"
    "        float t1 = min(leave, w.to);\n"
    "        if (w.tMax.x < w.tMax.y && w.tMax.x < w.tMax.z) { w.tMax.x += w.tDelta.x; w.cell.x += w.st.x; }\n"
    "        else if (w.tMax.y < w.tMax.z) { w.tMax.y += w.tDelta.y; w.cell.y += w.st.y; }\n"
    "        else { w.tMax.z += w.tDelta.z; w.cell.z += w.st.z; }\n"
    "        w.from = max(leave, t0);\n"
    "        if (t1 <= t0) continue;\n"
    "        footprint = max(w.pixel0 + w.pixel1 * t0, 1e-9);\n"
    "        color = vec4(0.0);\n"
    "        at = clamp(solid(cell, w.ro, w.rd, t0, t1, color), t0, t1);\n"
    "        color = vec4(max(color.rgb, vec3(0.0)), clamp(color.a, 0.0, 1.0));\n"
    "        if (color.a > 0.0) return true;\n"
    "    }\n"
    "    return false;\n"
    "}\n"
    "#endif\n";

// IL COMPUTE DELLA GRIGLIA: una colonna per invocazione, dalla camera al fondo.
// La fetta k va da z_k a z_k+1 (profondita' dell'occhio, a passo esponenziale);
// la funzione si valuta a meta'. Luce e assorbimento si integrano esatti
// dentro la fetta (emissione costante, densita' costante): S_loc = e (1 - tau)
// / sigma, tau = exp(-sigma L). Verso la portata la densita' si spegne, cosi'
// il bordo del volume non si vede. Con gli oggetti che tengono fuori il gas
// (VOL_HOLED, kHolesFunc) ogni fetta tiene il suo, senza sommare le precedenti.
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
    "#ifdef VOL_HOLED\n"
    "        imageStore(froxels, ivec3(xy, k), vec4(sLoc, tau));\n"
    "#else\n"
    "        acc += T * sLoc;\n"
    "        T *= tau;\n"
    "        imageStore(froxels, ivec3(xy, k), vec4(acc, T));\n"
    "#endif\n"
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
    "#ifdef VOL_HOLED\n"
    "        imageStore(froxels, ivec3(xy, k), vec4(Tf * sLoc, exp(-sigma * len)));\n"
    "#else\n"
    "        acc += T * Tf * sLoc;\n"
    "        T *= exp(-sigma * len);\n"
    "        imageStore(froxels, ivec3(xy, k), vec4(acc, T));\n"
    "#endif\n"
    "        Tf *= exp(-fogPerP * len);\n"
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
    "#ifdef VOL_HOLED\n"
    "        acc = vec3(0.0);\n"
    "        T = 1.0;\n"
    "#endif\n"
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

// IL GAS DELLA SCENA RESTA FUORI DAGLI OGGETTI COL LORO VOLUME (chiesto
// dall'utente, 2026-12-13). Prima la scena riempiva anche loro, e i due gas si
// mischiavano. Ora l'interno di un oggetto col volume acceso e' suo: dentro non
// c'e' ne' gas ne' stelle della scena, e con Density a 0 e' vuoto. Un oggetto
// senza un volume suo resta immerso nel gas della scena (puo' essere il posto in
// cui la scena sta: un toro in cui si vola).
// LA LISTA DEGLI INTERNI (holesTex, scritta da kObjectHolesMain): per ogni
// pixel e ogni oggetto i tratti del raggio dentro di lui, due per strato,
// dal piu' vicino; un tratto vuoto chiude la lista. Le profondita' sono frazioni di
// quella dell'oggetto (rangeTex: prima, ultima, primo strato, strati), cosi' i
// mezzi float bastano; -1 = dalla camera, 4 = fino all'opaco. Qui si uniscono
// in un elenco solo, ordinato: oggetti accostati, infilati o uno dentro l'altro.
// LA MARCIA (vol_envTo): la griglia della scena, qui con una fetta per texel
// (VOL_HOLED nel compute), si integra per pixel saltando quei tratti. Togliere un
// tratto da una somma gia' fatta chiederebbe di dividere per la trasparenza
// che c'e' dietro, e nel gas fitto quella e' quasi zero. Le profondita' si
// chiedono in ordine, dalla camera in la'.
// Il pezzo (quanto della fetta) conta in proporzione, come l'interpolazione
// della griglia sommata (vol_gasTo).
const char *kHolesFunc =
    "layout(binding = %HOLES%) uniform highp sampler2DArray holesTex;\n"
    "layout(binding = %RANGETEX%) uniform highp sampler2D rangeTex;\n"
    "const int VOL_HOLES = 24;\n"
    "float vol_holeLo[VOL_HOLES];\n"
    "float vol_holeHi[VOL_HOLES];\n"
    "int vol_holeCount = 0;\n"
    "vec3 vol_envS = vec3(0.0);\n"
    "float vol_envT = 1.0;\n"
    "float vol_envSlice = 0.0;\n"
    "int vol_envHole = 0;\n"
    "float vol_holeDepth(float f, vec2 rng, float zOpaque) {\n"
    "    return f < -0.5 ? VOL_Z_FIRST : f > 2.0 ? zOpaque : max(mix(rng.x, rng.y, f), VOL_Z_FIRST);\n"
    "}\n"
    "void vol_addHole(float lo, float hi) {\n"
    "    int i = 0;\n"
    "    for (; i < vol_holeCount; ++i)\n"
    "        if (vol_holeHi[i] >= lo) break;\n"
    "    int j = i;\n"
    "    for (; j < vol_holeCount; ++j) {\n"
    "        if (vol_holeLo[j] > hi) break;\n"
    "        lo = min(lo, vol_holeLo[j]);\n"
    "        hi = max(hi, vol_holeHi[j]);\n"
    "    }\n"
    "    if (j == i) {\n"
    "        if (vol_holeCount >= VOL_HOLES) return;\n"
    "        for (int k = vol_holeCount; k > i; --k) {\n"
    "            vol_holeLo[k] = vol_holeLo[k - 1];\n"
    "            vol_holeHi[k] = vol_holeHi[k - 1];\n"
    "        }\n"
    "        ++vol_holeCount;\n"
    "    } else if (j > i + 1) {\n"
    "        int gone = j - i - 1;\n"
    "        for (int k = j; k < vol_holeCount; ++k) {\n"
    "            vol_holeLo[k - gone] = vol_holeLo[k];\n"
    "            vol_holeHi[k - gone] = vol_holeHi[k];\n"
    "        }\n"
    "        vol_holeCount -= gone;\n"
    "    }\n"
    "    vol_holeLo[i] = lo;\n"
    "    vol_holeHi[i] = hi;\n"
    "}\n"
    "void vol_readHoles(ivec2 px, float zOpaque) {\n"
    "    vol_holeCount = 0;\n"
    "    int objects = int(vu.holes.y + 0.5);\n"
    "    for (int o = 0; o < objects; ++o) {\n"
    "        vec4 r = texelFetch(rangeTex, ivec2(o, 0), 0);\n"
    "        if (r.y <= r.x) continue;\n"
    "        int layers = int(r.w + 0.5);\n"
    "        for (int l = 0; l < layers; ++l) {\n"
    "            vec4 h = texelFetch(holesTex, ivec3(px, int(r.z + 0.5) + l), 0);\n"
    "            if (h.y <= h.x) break;\n"
    "            vol_addHole(vol_holeDepth(h.x, r.xy, zOpaque), vol_holeDepth(h.y, r.xy, zOpaque));\n"
    "            if (h.w <= h.z) break;\n"
    "            vol_addHole(vol_holeDepth(h.z, r.xy, zOpaque), vol_holeDepth(h.w, r.xy, zOpaque));\n"
    "        }\n"
    "    }\n"
    "}\n"
    "void vol_envStart() {\n"
    "    vol_envS = vec3(0.0);\n"
    "    vol_envT = 1.0;\n"
    "    vol_envSlice = 0.0;\n"
    "    vol_envHole = 0;\n"
    "}\n"
    "void vol_envSpan(vec2 uv, float s1) {\n"
    "    s1 = min(s1, vu.grid.z);\n"
    "    float s = vol_envSlice;\n"
    "    for (int i = 0; i < 80; ++i) {\n"
    "        if (s >= s1 || vol_envT < 1e-4) break;\n"
    "        float k = floor(s + 1e-4);\n"
    "        float e = min(k + 1.0, s1);\n"
    "        vec4 v = texture(froxels, vec3(uv, (k + 0.5) / vu.grid.z));\n"
    "        vol_envS += vol_envT * v.rgb * (e - s);\n"
    "        vol_envT *= 1.0 - (1.0 - v.a) * (e - s);\n"
    "        s = e;\n"
    "    }\n"
    "    vol_envSlice = max(vol_envSlice, s1);\n"
    "}\n"
    "void vol_envTo(vec2 uv, float z) {\n"
    "    for (int i = 0; i < VOL_HOLES; ++i) {\n"
    "        if (vol_envHole >= vol_holeCount || vol_holeLo[vol_envHole] >= z) break;\n"
    "        vol_envSpan(uv, vol_sliceOf(vol_holeLo[vol_envHole]));\n"
    "        if (vol_holeHi[vol_envHole] > z) return;\n"
    "        vol_envSlice = max(vol_envSlice, vol_sliceOf(vol_holeHi[vol_envHole]));\n"
    "        ++vol_envHole;\n"
    "    }\n"
    "    vol_envSpan(uv, vol_sliceOf(z));\n"
    "}\n"
    // Quanto di una stella della scena resta, alla profondita' z: niente dentro
    // un oggetto, sfumata in soft attorno alla parete.
    "float vol_outsideHoles(float z, float soft) {\n"
    "    float w = 1.0;\n"
    "    for (int i = 0; i < vol_holeCount; ++i) {\n"
    "        float from = vol_holeLo[i] > VOL_Z_FIRST ? smoothstep(-soft, soft, z - vol_holeLo[i]) : 1.0;\n"
    "        w *= 1.0 - from * smoothstep(-soft, soft, vol_holeHi[i] - z);\n"
    "    }\n"
    "    return w;\n"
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
    "#ifdef VOL_HOLED\n"
    "%HOLES_FUNC%"
    "#endif\n"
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
    "                float zStar = zNear + along / pPerDepth;\n"
    "                float seen = smoothstep(along - 0.1, along + 0.1, sOpaque);\n"
    "                float shine = b * (core + halo + spikes) * fade * seen;\n"
    "#ifdef VOL_HOLED\n"
    "                shine *= vol_outsideHoles(zStar, 0.1 / pPerDepth);\n"
    "                if (shine > 1e-4) {\n"
    "                    vol_envStart();\n"
    "                    vol_envTo(uv, zStar);\n"
    "                    light += col * shine * vol_envT;\n"
    "                }\n"
    "#else\n"
    "                light += col * shine * vol_gasTo(uv, zStar).a;\n"
    "#endif\n"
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
    // Quanto della luce di una stella passa: il gas davanti (T), e niente dentro un
    // oggetto col suo volume (VOL_HOLED). Se la stella non da' luce al pixel non si
    // marcia.
    "float vol_starGas(vec2 uv, float z, float soft, float shine) {\n"
    "#ifdef VOL_HOLED\n"
    "    if (shine < 1e-4) return 0.0;\n"
    "    float w = vol_outsideHoles(z, soft);\n"
    "    if (w * shine < 1e-4) return 0.0;\n"
    "    vol_envStart();\n"
    "    vol_envTo(uv, z);\n"
    "    return w * vol_envT;\n"
    "#else\n"
    "    return vol_gasTo(uv, z).a;\n"
    "#endif\n"
    "}\n"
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
    "    float seen = smoothstep(along - 0.1, along + 0.1, r.sOpaque);\n"
    "    float fog = exp(-vu.curved.y * dist);\n"
    "    float shine = b * (core + halo + spikes) * fade * seen * fog * weight;\n"
    "    return col * shine * vol_starGas(uv, along / vu.range.w, 0.1 / vu.range.w, shine);\n"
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
    "    float eps = 0.1 / (lam * vu.curved.x);\n"
    "    float seen = smoothstep(zd - eps, zd + eps, r.zOpaque);\n"
    "    float shine = b * (core + halo + spikes) * seen * res * weight;\n"
    "    return col * shine * vol_starGas(uv, zd, eps, shine);\n"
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
    "#ifdef HAS_SOLIDS\n"
    // I CORPI SOLIDI DELLA SCENA, dal piu' vicino: la luce raccolta (col gas davanti a
    // ciascuno), quanto del raggio e' ancora libero, e dove il raggio si chiude, per
    // le stelle. La nebbia di S3 davanti a un corpo (clear = quanto ne passa) gli da'
    // il suo colore, come alle superfici (surface.frag, sphericalFog), e il corpo copre
    // lo stesso: far passare il fondo al suo posto mostrava cio' che sta dietro, una
    // superficie attraverso le rocce (segnalato dall'utente, 2027-01-01).
    "vec3 vol_solidLight = vec3(0.0);\n"
    "float vol_solidFree = 1.0;\n"
    "float vol_solidZ = 1e30;\n"
    "void vol_addSolid(vec2 uv, float z, vec4 c, float clear) {\n"
    "#ifdef VOL_HOLED\n"
    "    c.a *= vol_outsideHoles(z, 1e-4);\n"
    "    if (c.a <= 0.0) return;\n"
    "    vol_envTo(uv, z);\n"
    "    vec4 gas = vec4(vol_envS, vol_envT);\n"
    "#else\n"
    "    vec4 gas = vol_gasTo(uv, z);\n"
    "#endif\n"
    "    float k = vol_solidFree * c.a;\n"
    "    vol_solidLight += k * (gas.rgb + gas.a * mix(vu.fog.rgb, c.rgb, clear));\n"
    "    vol_solidFree *= 1.0 - c.a;\n"
    "    if (vol_solidFree < 0.5) vol_solidZ = min(vol_solidZ, z);\n"
    "}\n"
    "#ifndef VOL_CURVED\n"
    "void vol_solids(vec2 uv, vec3 a, vec3 dir, float zMax) {\n"
    "    float pPerDepth = vol_alongRay(dir) * vu.range.w;\n"
    "    float zNear = vol_ortho() ? vu.range.x : -a.z;\n"
    "    vec3 ro = (vu.sceneFromEye * vec4(vol_rayPoint(a, dir, zNear), 1.0)).xyz;\n"
    "    vec3 rd = normalize(mat3(vu.sceneFromEye) * dir);\n"
    "    float reach = vol_ortho() ? min((vu.range.y - vu.range.x) * vu.range.w, 150.0)\n"
    "                              : min(vu.range.y * vu.range.w, 100.0);\n"
    "    float sMax = min((min(zMax, 1e20) - zNear) * pPerDepth, reach);\n"
    "    float pix = vu.extra.y;\n"
    "    vol_solidBudget = 180;\n"
    "    VolWalk w = vol_walk(ro, rd, 0.0, sMax, vol_ortho() ? pix * vu.range.w : 0.0, vol_ortho() ? 0.0 : pix);\n"
    "    float at;\n"
    "    vec4 c;\n"
    "    for (int i = 0; i < 64; ++i) {\n"
    "        if (!vol_nextSolid(w, at, c)) break;\n"
    "        float z = zNear + at / pPerDepth;\n"
    "        c.a *= vol_ortho() ? 1.0 - smoothstep(0.7 * vu.range.y, vu.range.y, abs(z))\n"
    "                           : 1.0 - smoothstep(0.6 * reach, reach, at);\n"
    "        vol_addSolid(uv, z, c, 1.0);\n"
    "        if (vol_solidFree < 0.004) break;\n"
    "    }\n"
    "}\n"
    "#else\n"
    // Nella scena curva a corde, come le stelle, lunghe la meta': la corda resta entro
    // un centesimo di p dall'arco, e la forma di una roccia non si spezza. Un estremo
    // di corda nelle carte (la seconda solo in S3), e la sua distanza dall'origine.
    "struct VolEnd {\n"
    "    vec3 p0;\n"
    "    vec3 p1;\n"
    "    float r;\n"
    "};\n"
    "VolEnd vol_end(vec4 X) {\n"
    "    VolEnd e;\n"
    "    float n = max(length(X.xyz), 1.0e-30);\n"
    "    e.r = vol_radius(X);\n"
    "    e.p0 = X.xyz * (e.r / n * vu.curved.x);\n"
    "#ifdef VOL_SPHERICAL\n"
    "    e.p1 = VOL_SHIFT - X.xyz * ((VOL_PI - e.r) / n * vu.curved.x);\n"
    "#else\n"
    "    e.p1 = e.p0;\n"
    "#endif\n"
    "    return e;\n"
    "}\n"
    // ds: la lunghezza vera della corda (raggi); pixel: un pixel li', in p dove la carta
    // non stira. La carta stira (di traverso il logaritmo di H3 accorcia, r / sinh r,
    // quello di S3 allunga), e un pixel diventa la radice dell'area del suo fascio:
    // il volume si scala di quel rapporto al quadrato, e diviso per quanto si scala la
    // corda e' l'area.
    "void vol_chordSolids(vec2 uv, VolEnd a, VolEnd b, float ds, float z0, float z1, float pixel,\n"
    "                     float reach, float clear, vec2 q) {\n"
    "    for (int chart = 0; chart < 2; ++chart) {\n"
    "#ifdef VOL_SPHERICAL\n"
    "        if (chart == 0 ? min(a.r, b.r) > 0.5 * VOL_PI + VOL_BAND : max(a.r, b.r) < 0.5 * VOL_PI - VOL_BAND) continue;\n"
    "        vol_chart = chart;\n"
    "#else\n"
    "        if (chart == 1) break;\n"
    "#endif\n"
    "        vec3 pa = chart == 0 ? a.p0 : a.p1;\n"
    "        vec3 d = (chart == 0 ? b.p0 : b.p1) - pa;\n"
    "        float len = length(d);\n"
    "        if (len < 1e-9) continue;\n"
    "        float r = max(0.5 * (a.r + b.r), 1e-3);\n"
    "#ifdef VOL_SPHERICAL\n"
    "        if (chart == 1) r = max(VOL_PI - r, 1e-3);\n"
    "        float g = r / max(sin(r), 1e-3);\n"
    "#else\n"
    "        float g = r / sinh(min(r, 40.0));\n"
    "#endif\n"
    "        VolWalk w = vol_walk(pa, d / len, 0.0, len, pixel * g * sqrt(ds * vu.curved.x / len), 0.0);\n"
    "        float at;\n"
    "        vec4 c;\n"
    "        for (int i = 0; i < 16; ++i) {\n"
    "            if (!vol_nextSolid(w, at, c)) break;\n"
    "#ifdef VOL_OUTSIDE\n"
    "            float z = -vol_columnZ(q, mix(z0, z1, at / len));\n"
    "#else\n"
    "            float z = mix(z0, z1, at / len);\n"
    "            if (reach > 0.0) c.a *= 1.0 - smoothstep(0.6 * reach, reach, z * vu.range.w);\n"
    "#endif\n"
    "            vol_addSolid(uv, z, c, clear);\n"
    "            if (vol_solidFree < 0.004) return;\n"
    "        }\n"
    "    }\n"
    "}\n"
    "#ifndef VOL_OUTSIDE\n"
    "void vol_solidsCurved(vec2 uv, vec3 u, float zMax) {\n"
    "    float reach = min(vu.range.y * vu.range.w, 100.0);\n"
    "    bool fadeEnd = !(vu.extra.w > 0.5 && vu.range.y * vu.range.w <= 100.0);\n"
    "    float perRadius = 1.0 / vu.curved.z;\n"
    "    float sEnd = min(zMax, reach / vu.range.w);\n"
    "    float s0 = vu.range.x;\n"
    "    float chord = max(0.5 * vu.curved.w, (sEnd - s0) / 400.0);\n"
    "    VolEnd a = vol_end(vol_geodesic(u, s0 * perRadius));\n"
    "    vol_solidBudget = 640;\n"
    "    for (int j = 0; j < 402; ++j) {\n"
    "        if (s0 >= sEnd || vol_solidBudget <= 0 || vol_solidFree < 0.004) break;\n"
    "        float s1 = min(s0 + chord, sEnd);\n"
    "        VolEnd b = vol_end(vol_geodesic(u, s1 * perRadius));\n"
    "        float sm = 0.5 * (s0 + s1) * perRadius;\n"
    "        vol_chordSolids(uv, a, b, (s1 - s0) * perRadius, s0, s1, vu.extra.y * vol_spread(sm) * vu.curved.x,\n"
    "                        fadeEnd ? reach : 0.0, exp(-vu.curved.y * sm), vec2(0.0));\n"
    "        s0 = s1;\n"
    "        a = b;\n"
    "    }\n"
    "}\n"
    "#else\n"
    // Da fuori lungo la colonna q, come vol_starsOutside; dove una cella e' piu'
    // piccola di un pixel i corpi non si distinguono piu'.
    "void vol_solidsOutside(vec2 uv, vec2 q, float zOpaque) {\n"
    "#ifdef VOL_HALFSPACE\n"
    "    float hsA = vol_hsA(q), hsS = vol_hsSin();\n"
    "    float zBottom = (max(vu.curved.x * vu.extra.y, 1.0e-6) - hsA) / hsS;\n"
    "    float zv = (1.6e5 - hsA) / hsS;\n"
    "    float zFar = max(zBottom, -zOpaque);\n"
    "#else\n"
    "    float h = vol_halfChord(q);\n"
    "    if (h <= 0.0) return;\n"
    "#ifdef VOL_SPHERICAL\n"
    "    float zv = h;\n"
    "#else\n"
    "    float rho = vol_columnRho(q);\n"
    "    float hv2 = 1.0 - 2.0 * vu.curved.x * vu.extra.y - rho * rho;\n"
    "    if (hv2 <= 0.0) return;\n"
    "    float zv = min(sqrt(hv2), h);\n"
    "#endif\n"
    "    float zFar = -min(zv, zOpaque);\n"
    "#endif\n"
    "    if (zv <= zFar) return;\n"
    "    float s0 = vol_columnS(q, zv);\n"
    "    float sEnd = vol_columnS(q, zFar);\n"
    "    float chord = min(sqrt(0.1 / (vol_columnBend(q) * vu.curved.x)), 8.0 / vu.curved.x);\n"
    "    chord = max(chord, (s0 - sEnd) / 400.0);\n"
    "    VolEnd a = vol_end(vu.worldFromEye * vol_fromModel(vec3(q, vol_columnZ(q, s0))));\n"
    "    vol_solidBudget = 640;\n"
    "    for (int j = 0; j < 402; ++j) {\n"
    "        if (s0 <= sEnd || vol_solidBudget <= 0 || vol_solidFree < 0.004) break;\n"
    "        float s1 = max(s0 - chord, sEnd);\n"
    "        VolEnd b = vol_end(vu.worldFromEye * vol_fromModel(vec3(q, vol_columnZ(q, s1))));\n"
    "#ifdef VOL_TWO_BALLS\n"
    // Le due palle stirano lo spazio solo verso il bordo: conta l'area, il volume
    // vero (1 / |w| di quello del modello) diviso per la corda vera.
    "        float thick = abs(vol_columnZ(q, s0) - vol_columnZ(q, s1));\n"
    "        float w = max(abs(vol_fromModel(vec3(q, vol_columnZ(q, 0.5 * (s0 + s1)))).w), 1.0e-3);\n"
    "        float pixel = vu.extra.y * sqrt(thick / (w * (s0 - s1))) * vu.curved.x;\n"
    "#else\n"
    "        float pixel = vu.extra.y * vol_stretch(vec3(q, vol_columnZ(q, 0.5 * (s0 + s1)))) * vu.curved.x;\n"
    "#endif\n"
    "        if (pixel < 1.0) vol_chordSolids(uv, a, b, s0 - s1, s0, s1, pixel, 0.0, 1.0, q);\n"
    "        s0 = s1;\n"
    "        a = b;\n"
    "    }\n"
    "}\n"
    "#endif\n"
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
    "#if defined(HAS_STARS) || defined(HAS_SOLIDS)\n"
    "    vol_setGlobals();\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "#endif\n"
    "#ifdef VOL_HOLED\n"
    "    vol_readHoles(ivec2(gl_FragCoord.xy), z);\n"
    "    vol_envStart();\n"
    "#endif\n"
    "#ifdef HAS_SOLIDS\n"
    // Density a 0: niente, nemmeno i corpi e le stelle.
    "    if (vu.extra.x > 0.0) {\n"
    "#if defined(VOL_OUTSIDE)\n"
    "        vol_solidsOutside(uv, a.xy, z);\n"
    "#elif defined(VOL_CURVED)\n"
    "        vol_solidsCurved(uv, normalize(dir), z);\n"
    "#else\n"
    "        vol_solids(uv, a, dir, z);\n"
    "#endif\n"
    "    }\n"
    "#endif\n"
    "#ifdef VOL_HOLED\n"
    "    vol_envTo(uv, z);\n"
    "    vec4 gas = vec4(vol_envS, vol_envT);\n"
    "#else\n"
    "    vec4 gas = vol_gasTo(uv, z);\n"
    "#endif\n"
    "#ifdef HAS_SOLIDS\n"
    "    gas = vec4(vol_solidLight + vol_solidFree * gas.rgb, vol_solidFree * gas.a);\n"
    "    z = min(z, vol_solidZ);\n"
    "#endif\n"
    "    vec3 col = gas.rgb;\n"
    "#ifdef HAS_STARS\n"
    "    if (vu.extra.x > 0.0) {\n"
    "#if defined(VOL_OUTSIDE)\n"
    "        col += vol_starsOutside(uv, a.xy, z);\n"
    "#elif defined(VOL_CURVED)\n"
    "        col += vol_starsCurved(uv, normalize(dir), z);\n"
    "#else\n"
    "        col += vol_stars(uv, a, dir, z);\n"
    "#endif\n"
    "    }\n"
    "#endif\n"
    "    fragColor = vec4(col, gas.a);\n"
    "}\n";

// I VOLUMI DEGLI OGGETTI (scelta dell'utente, 2026-12-11; nelle scene R3, il
// ray marching e dal 2026-12-13 le superfici parametriche, kMeshLists; in H3 e
// S3 dal 2026-12-14, VOL_CURVED): ognuno ha il suo codice, i suoi colori e cursori,
// il suo orologio, ed e' fissato all'oggetto. Il gas c'e' dove il campo che il
// ray marcher disegna (rawField, col blocco dell'oggetto: i suoi cursori, il suo
// tempo, la sezione 4D) e' negativo, dentro la scatola di taglio.
//
// PERCHE' NON NELLA GRIGLIA DELLA SCENA (2026-12-12). Il primo motore sommava
// il gas degli oggetti in quella griglia, dentro o fuori a seconda del centro
// della cella. Le sue fette coprono tutta la portata: a 4 unita' dalla camera
// sono spesse mezza unita', e la fetta a cavallo della superficie metteva il gas
// anche davanti: chiazze e anelli su una superficie opaca vista da fuori
// (segnalato dall'utente). E oltre Reach il gas dell'oggetto spariva. Adesso:
//  1. LA PROFONDITA' DELL'INTERNO (kObjectRangeMain, compute): una colonna ogni
//     tilePx pixel cerca i tratti del raggio dentro l'oggetto, e in un buffer
//     restano la prima e l'ultima profondita' di tutte le colonne. Serve
//     perche' la scatola di taglio non dice dov'e' l'oggetto (di solito +-1000).
//  2. LA GRIGLIA DELL'OGGETTO (kObjectMediumMain, compute): kSlices fette fra
//     quelle due profondita', con la luce e l'estinzione per unita' di
//     lunghezza della scena. NON tagliata sull'oggetto: il campo del codice e'
//     liscio e si interpola senza gradini.
//  3. IL GAS PER PIXEL (kObjectComposeMain): i tratti interni del raggio del
//     pixel, coi bordi trovati per bisezione e chiusi sulla profondita'
//     dell'opaco; solo su quelli si integra la griglia. Il bordo del gas e'
//     la superficie, a ogni Quality.
// Col volume della scena acceso, fra 1 e 2 c'e' LA LISTA DEGLI INTERNI
// (kObjectHolesMain, compute a un pixel per invocazione): i tratti del punto 3,
// scritti perche' la composizione della scena li salti (kHolesFunc). Il disegno
// dell'oggetto li rilegge di li', senza cercarli due volte.
// Un oggetto alla volta, dal piu' lontano (composeVolume): la griglia serve a
// tutti. Due volumi uno dentro l'altro si compongono in quell'ordine:
// approssimazione, piccola col gas sottile.
//
// UN OGGETTO OPACO (vu.extra.w) non si attraversa: se il raggio comincia fuori,
// la prima cosa che incontra e' la sua superficie, e il gas non si vede; se
// comincia dentro, il gas va fino all'opaco, senza cercare altro. Solo un
// oggetto trasparente paga la ricerca dei tratti.
//
// Il raggio per profondita' z (dell'occhio; nel Panorama distanza), lineare
// nello spazio dell'oggetto: q0 + qd * z. La marcia del ray marcher comincia a
// u_rayNear (unita' dell'oggetto): da li' si guarda se si e' dentro.
// LE UNITA': il codice da' luce ed estinzione per unita' di p; la griglia le
// tiene per unita' della scena (range.w: le unita' di p in un'unita' della
// scena). Nel blocco del volume di un oggetto le due matrici della scena curva
// (in R3 vuote) portano allo spazio dell'oggetto dall'occhio e da p; view.z = 1
// se il volume della scena e' acceso, extra.w = 1 se l'oggetto e' opaco.
const char *kObjectInside =
    "#define vol_objectFromEye vu.eyeFromWorld\n"
    "#define vol_objectFromP vu.worldFromEye\n"
    "#ifdef VOL_CURVED\n"
    // NELLA SCENA CURVA il raggio nell'oggetto non e' una retta: e' quello del marcher
    // (RAY_AT, raymarch_template.txt), col suo parametro w, unita' dell'oggetto lungo
    // il raggio. Vale anche per le mesh, che hanno le stesse matrici
    // (GLWidget::curvedRayLibrary). Si cerca in w, e fuori di qui valgono le profondita' z di ogni vista
    // (vol_zOf, vol_wOf): la distanza dalla camera, o da fuori la profondita' del
    // modello. La scatola di taglio sta nel campo (vol_boxDistance): il raggio la attraversa
    // dove vuole.
    "struct VolObjectRay {\n"
    "    float unit;\n"
    "    float zs;\n"
    "    float ze;\n"
    "    float sigma;\n"
    "    float w0;\n"        // dove sta, in w, lo zero del parametro del marcher
    "    vec2 q;\n"
    "    bool known;\n"
    "};\n"
    "VolObjectRay vol_objectRay(vec3 a, vec3 dir) {\n"
    "    VolObjectRay r;\n"
    "    r.unit = 1.0;\n"
    "    r.q = a.xy;\n"
    // Il pixel come lo vede il marcher (la proiezione dell'oggetto, col verso di y
    // del backend).
    "#if defined(VOL_HALFSPACE)\n"
    "    vec4 c = ubuf.u_mvpMatrix * vec4(vol_hsFromEye(a), 1.0);\n"
    "#elif defined(VOL_OUTSIDE)\n"
    "    vec4 c = ubuf.u_mvpMatrix * vec4(a, 1.0);\n"
    "#else\n"
    "    vec4 c = ubuf.u_mvpMatrix * vec4(dir / -dir.z, 1.0);\n"
    "#endif\n"
    // known: il raggio c'e' anche se manca la sfera della scatola di taglio (le celle
    // della griglia accanto all'oggetto, che servono a interpolare).
    "    float start = ubuf.u_rayNear;\n"
    "#ifdef VOL_SPHERICAL\n"
    // In S3 il parametro del marcher comincia al suo inizio (g_s3Theta0); w e' la
    // lunghezza d'arco, da dentro dalla camera, da fuori dal punto di mezzo della
    // colonna, come in vol_columnS.
    "    g_s3Omega = 0.0;\n"
    "    bool met = s3SetupRay(c.xy / c.w, start);\n"
    "    r.known = g_s3Omega > 0.0;\n"
    "    r.sigma = g_s3Sigma;\n"
    "    r.w0 = r.known ? g_s3Theta0 / g_s3Omega : 0.0;\n"
    "#ifdef VOL_TWO_BALLS\n"
    "    if (r.known) r.w0 -= 0.5 * VOL_PI / g_s3Omega;\n"
    "#endif\n"
    "#else\n"
    "    g_h3Dir = vec3(0.0);\n"
    "    g_h3LineHalf = -1.0;\n"
    "    g_h3HsU0 = 1.0e30;\n"
    "    bool met = h3SetupRay(c.xy / c.w, start);\n"
    "#if defined(VOL_HALFSPACE)\n"
    "    r.known = g_h3HsU0 < 1.0e29;\n"
    "#elif defined(VOL_OUTSIDE)\n"
    "    r.known = g_h3LineHalf > 0.0;\n"
    "#else\n"
    "    r.known = dot(g_h3Dir, g_h3Dir) > 0.5;\n"
    "#endif\n"
    "    r.sigma = g_h3Sigma;\n"
    "    r.w0 = 0.0;\n"
    "#endif\n"
    "    r.zs = met ? start + r.w0 : 0.0;\n"
    "    r.ze = met ? RAY_T_FAR + r.w0 : -1.0;\n"
    // L'IMMAGINE DI S3 (da dentro): il mezzo giro vicino o quello lontano.
    "    if (met && vu.col1.w > 0.5) {\n"
    "        float turn = VOL_PI / r.sigma;\n"
    // Il marcher si ferma poco prima di tornare alla camera, il gas no (come
    // all'andata, vol_fromCamera).
    "        if (r.ze > 2.0 * turn - 1.001 * r.w0) r.ze = 2.0 * turn;\n"
    "        if (vu.col1.w < 1.5) r.ze = min(r.ze, turn); else r.zs = max(r.zs, turn);\n"
    "    }\n"
    "    return r;\n"
    "}\n"
    "vec3 vol_rayAt(VolObjectRay r, float w) { return RAY_AT(w - r.w0); }\n"
    "#ifdef VOL_OUTSIDE\n"
    "float vol_zOf(VolObjectRay r, float w) { return -vol_columnZ(r.q, -w * r.sigma); }\n"
    "float vol_wOf(VolObjectRay r, float z) { return -vol_columnS(r.q, -z) / r.sigma; }\n"
    "#else\n"
    "float vol_zOf(VolObjectRay r, float w) { return w * r.sigma * vu.curved.z; }\n"
    "float vol_wOf(VolObjectRay r, float z) { return z / (r.sigma * vu.curved.z); }\n"
    "#endif\n"
    "#endif\n"
    "#ifndef VOL_MESH\n"
    "const float VOL_RAY_FAR = 50.0;\n"   // RAY_T_FAR del ray marcher, unita' dell'oggetto
    // Il campo, negativo DENTRO: VOL_SIGN e' -1 per un'equazione col segno
    // rovesciato (VolumeInside::ClosedInverted).
    "#ifdef VOL_CURVED\n"
    "float vol_boxDistance(vec3 q) {\n"
    "    vec3 bMin = vec3(ubuf.x_min, ubuf.y_min, ubuf.z_min);\n"
    "    vec3 bMax = vec3(ubuf.x_max, ubuf.y_max, ubuf.z_max);\n"
    "    vec3 d = abs(q - (bMax + bMin) * 0.5) - (bMax - bMin) * 0.5;\n"
    "    return max(d.x, max(d.y, d.z));\n"
    "}\n"
    "float vol_field(vec3 q) { return max(VOL_SIGN * rawField(q), vol_boxDistance(q)); }\n"
    "bool vol_inside(vec3 q) { return vol_field(q) < 0.0; }\n"
    "#ifdef VOL_OUTSIDE\n"
    // Il passo piu' lungo cresce lontano dal centro dell'oggetto, e dove il modello
    // rimpicciolisce tutto (verso il bordo) con la grandezza di qualche pixel.
    "float vol_stepCap(VolObjectRay r, float w, vec3 q) {\n"
    "    float pixel = vu.extra.y * vol_stretch(vec3(r.q, -vol_zOf(r, w))) / r.sigma;\n"
    "    return max(0.05, max(0.05 * length(q), 4.0 * pixel));\n"
    "}\n"
    "#else\n"
    // In S3 lontano dalla camera puo' voler dire di nuovo vicino (l'altra immagine):
    // conta la distanza dal centro dell'oggetto.
    "float vol_stepCap(VolObjectRay r, float w, vec3 q) {\n"
    "#ifdef VOL_SPHERICAL\n"
    "    return max(0.05, 0.05 * length(q));\n"
    "#else\n"
    "    return max(0.05, 0.02 * w);\n"
    "#endif\n"
    "}\n"
    "#endif\n"
    "#else\n"
    "float vol_field(vec3 q) { return VOL_SIGN * rawField(q); }\n"
    "bool vol_inside(vec3 q) {\n"
    "    vec3 bMin = vec3(ubuf.x_min, ubuf.y_min, ubuf.z_min);\n"
    "    vec3 bMax = vec3(ubuf.x_max, ubuf.y_max, ubuf.z_max);\n"
    "    vec3 d = abs(q - (bMax + bMin) * 0.5) - (bMax - bMin) * 0.5;\n"
    "    if (max(d.x, max(d.y, d.z)) > 0.0) return false;\n"
    "    return vol_field(q) < 0.0;\n"
    "}\n"
    "struct VolObjectRay {\n"
    "    vec3 q0;\n"
    "    vec3 qd;\n"
    "    float unit;\n"        // unita' dell'oggetto per unita' di z
    "    float zs;\n"          // da dove a dove guardare: la scatola e la marcia
    "    float ze;\n"
    "};\n"
    "VolObjectRay vol_objectRay(vec3 a, vec3 dir) {\n"
    "    VolObjectRay r;\n"
    "    r.q0 = (vol_objectFromEye * vec4(vol_rayPoint(a, dir, 0.0), 1.0)).xyz;\n"
    "    r.qd = (vol_objectFromEye * vec4(vol_rayPoint(a, dir, 1.0), 1.0)).xyz - r.q0;\n"
    "    r.unit = max(length(r.qd), 1e-12);\n"
    "    vec3 d = vec3(abs(r.qd.x) < 1e-12 ? 1e-12 : r.qd.x, abs(r.qd.y) < 1e-12 ? 1e-12 : r.qd.y,\n"
    "                  abs(r.qd.z) < 1e-12 ? 1e-12 : r.qd.z);\n"
    "    vec3 t0 = (vec3(ubuf.x_min, ubuf.y_min, ubuf.z_min) - r.q0) / d;\n"
    "    vec3 t1 = (vec3(ubuf.x_max, ubuf.y_max, ubuf.z_max) - r.q0) / d;\n"
    "    vec3 lo = min(t0, t1);\n"
    "    vec3 hi = max(t0, t1);\n"
    "    r.zs = max(max(lo.x, max(lo.y, lo.z)), ubuf.u_rayNear / r.unit);\n"
    "    r.ze = min(min(hi.x, min(hi.y, hi.z)), VOL_RAY_FAR / r.unit);\n"
    "    return r;\n"
    "}\n"
    "vec3 vol_rayAt(VolObjectRay r, float z) { return r.q0 + r.qd * z; }\n"
    "float vol_zOf(VolObjectRay r, float w) { return w; }\n"
    "float vol_wOf(VolObjectRay r, float z) { return z; }\n"
    "float vol_stepCap(VolObjectRay r, float z, vec3 q) { return max(0.05, 0.02 * z * r.unit); }\n"
    "#endif\n"
    // L'INIZIO DI UN TRATTO CHE COMINCIA DENTRO. La marcia comincia a u_rayNear,
    // un po' davanti alla camera, e il gas no: parte dalla camera, se anche
    // lei e' dentro, o dalla superficie fra lei e l'inizio della marcia (che
    // il marcher non disegna), per bisezione. Dal bordo della scatola: li'.
    "float vol_fromCamera(VolObjectRay r) {\n"
    "    if (r.zs * r.unit > ubuf.u_rayNear * 1.001) return r.zs;\n"
    "#ifdef VOL_OUTSIDE\n"
    "    return r.zs;\n"   // da fuori la colonna viene da oltre lo spazio: niente camera
    "#else\n"
    "    if (vol_inside(vol_rayAt(r, 0.0))) return 0.0;\n"
    "    float lo = 0.0, hi = r.zs;\n"
    "    for (int k = 0; k < 12; ++k) {\n"
    "        float m = 0.5 * (lo + hi);\n"
    "        if (vol_inside(vol_rayAt(r, m))) hi = m; else lo = m;\n"
    "    }\n"
    "    return hi;\n"
    "#endif\n"
    "}\n"
    // DA z AVANTI, FINO A DOVE IL CAMPO CAMBIA SEGNO (o a ze): il passo e' la
    // distanza stimata |f| / |grad f|, accorciata, come nel marcher (senza
    // soglie in unita' del campo, che dipendono da come e' scritta l'equazione),
    // con un tetto che cresce con la distanza dalla camera. Torna il punto del
    // cambio; z e f restano appena oltre.
    "float vol_nextCrossing(VolObjectRay r, float ze, inout float z, inout float f, inout int budget, out bool crossed) {\n"
    "    crossed = false;\n"
    "    bool neg = f < 0.0;\n"
    "    for (int i = 0; i < 1024; ++i) {\n"
    "        if (z >= ze || budget <= 0) break;\n"
    "        --budget;\n"
    "        vec3 q = vol_rayAt(r, z);\n"
    "        const float e = 0.002;\n"
    "        vec3 g = vec3(vol_field(q + vec3(e, 0.0, 0.0)) - f, vol_field(q + vec3(0.0, e, 0.0)) - f,\n"
    "                      vol_field(q + vec3(0.0, 0.0, e)) - f);\n"
    "        float cap = vol_stepCap(r, z, q);\n"
    // (la lunghezza senza i quadrati, che lontano escono dai float)
    "        float gm = max(abs(g.x), max(abs(g.y), abs(g.z)));\n"
    "        float est = gm > 0.0 ? 0.7 * (abs(f) / gm) * e / length(g / gm) : 1e30;\n"
    // In S3 il logaritmo allunga le distanze: il passo del marcher (s3RayAt).
    "        est *= RAY_STEP_SCALE;\n"
    "        float h = est < cap ? max(est, 0.002) : cap;\n"   // anche se est non e' un numero
    "        float zn = min(z + h / r.unit, ze);\n"
    "        float fn = vol_field(vol_rayAt(r, zn));\n"
    "        if ((fn < 0.0) != neg) {\n"
    "            float lo = z, hi = zn, flo = f, fhi = fn;\n"
    "            for (int k = 0; k < 8; ++k) {\n"
    "                float m = 0.5 * (lo + hi);\n"
    "                float fm = vol_field(vol_rayAt(r, m));\n"
    "                if ((fm < 0.0) == neg) { lo = m; flo = fm; } else { hi = m; fhi = fm; }\n"
    "            }\n"
    "            float w = flo / (flo - fhi);\n"
    "            z = zn;\n"
    "            f = fn;\n"
    "            crossed = true;\n"
    "            return w >= 0.0 && w <= 1.0 ? mix(lo, hi, w) : hi;\n"
    "        }\n"
    "        z = zn;\n"
    "        f = fn;\n"
    "    }\n"
    "    return ze;\n"
    "}\n"
    // I passi della ricerca, per raggio.
    "#define VOL_BUDGET %BUDGET%\n"
    "#else\n"
    // Una superficie parametrica: non c'e' un campo che dica dove si e'. Una stella
    // dentro un tratto del raggio e' dentro.
    "bool vol_inside(vec3 q) { return true; }\n"
    "#endif\n"
    "bool vol_opaqueObject() { return vu.extra.w > 0.5; }\n"
    // Le profondita' come interi che crescono con loro (kObjectRangeMain); da fuori
    // anche quelle negative.
    "#ifdef VOL_OUTSIDE\n"
    "uint vol_key(float z) {\n"
    "    uint b = floatBitsToUint(z);\n"
    "    return (b & 0x80000000u) != 0u ? ~b : (b | 0x80000000u);\n"
    "}\n"
    "float vol_unkey(uint k) { return uintBitsToFloat((k & 0x80000000u) != 0u ? (k & 0x7fffffffu) : ~k); }\n"
    "#else\n"
    "uint vol_key(float z) { return floatBitsToUint(max(z, 0.0)); }\n"
    "float vol_unkey(uint k) { return uintBitsToFloat(k); }\n"
    "#endif\n"
    // LE FETTE DELL'OGGETTO fra le due profondita' di rng: a passo
    // esponenziale, uniformi in ortogonale (nell'angolo nella stereografica di S3).
    "float vol_objectDepthAt(vec2 rng, float s) {\n"
    "    float f = s / vu.grid.z;\n"
    "    if (vol_tanSlices()) return tan(mix(atan(rng.x), atan(rng.y), f));\n"
    "    return vol_ortho() ? mix(rng.x, rng.y, f) : rng.x * exp(log(rng.y / rng.x) * f);\n"
    "}\n"
    "float vol_objectSliceOf(vec2 rng, float z) {\n"
    "    float f = vol_tanSlices() ? (atan(z) - atan(rng.x)) / (atan(rng.y) - atan(rng.x))\n"
    "            : vol_ortho() ? (z - rng.x) / (rng.y - rng.x) : log(max(z, 1e-30) / rng.x) / log(rng.y / rng.x);\n"
    "    return clamp(f, 0.0, 1.0) * vu.grid.z;\n"
    "}\n";

// I TRATTI DEL RAGGIO DI UN PIXEL DENTRO L'OGGETTO, chiusi sull'opaco, dal piu'
// vicino; torna quanti sono.
const char *kObjectPartsFunc =
    "const int VOL_PARTS = %PARTS%;\n"
    "float vol_opaqueDepth(vec2 uv, float d) {\n"
    "#if defined(VOL_CURVED) && !defined(VOL_OUTSIDE)\n"
    "    return vol_opaqueDistance(uv, d);\n"
    "#else\n"
    "    if (d >= 1.0) return 1e30;\n"
    "    vec2 ndc = vec2(uv.x * 2.0 - 1.0, vu.grid.w * (uv.y * 2.0 - 1.0));\n"
    "    vec4 e = vu.invProj * vec4(ndc, 2.0 * d - 1.0, 1.0);\n"
    "    return -e.z / e.w;\n"
    "#endif\n"
    "}\n"
    "#ifndef VOL_MESH\n"
    // La ricerca va in w (vol_wOf), la lista in profondita'.
    "int vol_findParts(VolObjectRay r, vec2 rng, float zOpaque, out float lo[VOL_PARTS], out float hi[VOL_PARTS]) {\n"
    "    for (int i = 0; i < VOL_PARTS; ++i) { lo[i] = 0.0; hi[i] = 0.0; }\n"
    "    if (r.ze <= r.zs) return 0;\n"
    "    float wOpaque = vol_wOf(r, zOpaque);\n"
    "#ifdef VOL_OUTSIDE\n"
    // Da fuori la colonna finisce col modello (un oggetto tagliato dall'orlo di una
    // palla di S3 arriva fin li'), anche senza opaco.
    "    zOpaque = min(zOpaque, vol_zOf(r, r.ze));\n"
    "#endif\n"
    "    float ze = min(r.ze, wOpaque);\n"
    "    if (vol_opaqueObject()) {\n"
    "        if (ze <= r.zs || !(vol_field(vol_rayAt(r, r.zs)) < 0.0)) return 0;\n"
    "        lo[0] = vol_zOf(r, vol_fromCamera(r));\n"
    "        hi[0] = ze >= wOpaque ? zOpaque : vol_zOf(r, ze);\n"
    "        return 1;\n"
    "    }\n"
    "    rng = vec2(vol_wOf(r, rng.x), vol_wOf(r, rng.y));\n"
    "    int parts = 0;\n"
    "    bool fromStart = r.zs >= rng.x;\n"   // l'inizio e' la marcia o la scatola, non le fette
    "    float z = max(r.zs, rng.x);\n"
    "    ze = min(ze, rng.y);\n"
    "    if (ze <= z) return 0;\n"
    "    float f = vol_field(vol_rayAt(r, z));\n"
    "    bool inside = f < 0.0;\n"
    "    float start = inside ? (fromStart ? vol_fromCamera(r) : z) : 0.0;\n"
    "    int budget = VOL_BUDGET;\n"
    "    for (int i = 0; i < 2 * VOL_PARTS; ++i) {\n"
    "        bool crossed;\n"
    "        float c = vol_nextCrossing(r, ze, z, f, budget, crossed);\n"
    "        if (inside && parts < VOL_PARTS) {\n"
    "            lo[parts] = vol_zOf(r, start);\n"
    "            hi[parts] = c >= wOpaque ? zOpaque : vol_zOf(r, c);\n"
    "            ++parts;\n"
    "        }\n"
    "        if (!crossed || parts >= VOL_PARTS) break;\n"
    "        inside = !inside;\n"
    "        start = c;\n"
    "    }\n"
    "    return parts;\n"
    "}\n"
    "#endif\n";

// LA PROFONDITA' DELL'INTERNO, dal buffer di kObjectRangeMain: allargata di poco
// (fra una colonna e l'altra l'oggetto puo' sporgere), e con la camera dentro la
// prima fetta comincia a un centesimo dell'ultima (il gas prima prende il suo
// valore). Vuota (0, 0): nessun interno in vista. Va anche nel texel dell'oggetto
// in rangeTex, per i disegni: i fragment di GLES possono non leggere i buffer.
const char *kObjectRangeRead =
    "layout(std430, binding = %RANGE%) readonly buffer VolObjectRange { uint lo; uint hi; uint odd; uint even; } rangeBuf;\n"
    "#ifdef VOL_MESH\n"
    // La camera e' dentro se quasi ogni raggio attraversa la superficie un numero
    // dispari di volte. In ortogonale i raggi partono dal piano della camera, che
    // puo' tagliare l'oggetto: lo dice ogni pixel per se'.
    "bool vol_cameraInside() {\n"
    "#if defined(VOL_OUTSIDE) || defined(VOL_SPHERICAL)\n"
    "    return false;\n"   // da fuori la colonna viene da oltre lo spazio; in S3 kMeshMap
    "#endif\n"
    "    return vol_ortho() ? rangeBuf.odd > 0u : rangeBuf.odd > rangeBuf.even;\n"
    "}\n"
    "#endif\n"
    "layout(binding = %RANGETEX%, rgba32f) uniform writeonly highp image2D rangeOut;\n"
    "vec2 vol_objectRange(ivec2 xy) {\n"
    "    vec2 rng = vec2(0.0);\n"
    "    if (rangeBuf.hi > 0u && rangeBuf.lo <= rangeBuf.hi) {\n"
    "        rng = vec2(vol_unkey(rangeBuf.lo), vol_unkey(rangeBuf.hi));\n"
    "#ifdef VOL_MESH\n"
    "        if (vol_cameraInside()) rng.x = 0.0;\n"
    "#endif\n"
    "        float pad = 0.03 * (rng.y - rng.x) + 1e-4 * abs(rng.y);\n"
    "        rng = vec2(max(rng.x - pad, vol_ortho() ? VOL_Z_FIRST : 0.01 * rng.y), rng.y + pad);\n"
    "    }\n"
    "    if (xy == ivec2(0)) imageStore(rangeOut, ivec2(int(vu.holes.x + 0.5), 0), vec4(rng, vu.holes.zw));\n"
    "    return rng;\n"
    "}\n";

// LA LISTA DEGLI INTERNI di un oggetto (si legge in kHolesFunc, che ne dice la
// forma).
const char *kObjectHolesMain =
    "layout(binding = %HOLES%, rgba16f) uniform writeonly highp image2DArray holesOut;\n"
    "layout(binding = %HOLESDEPTH%) uniform highp sampler2D depthTex;\n"
    "void main() {\n"
    "    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "    vec2 rng = vol_objectRange(xy);\n"
    "    if (rng.y <= rng.x || xy.x >= int(vu.view.x) || xy.y >= int(vu.view.y)) return;\n"
    "    vec2 uv = (vec2(xy) + 0.5) / vu.view.xy;\n"
    "    int base = int(vu.holes.z + 0.5);\n"
    "    int layers = int(vu.holes.w + 0.5);\n"
    "    float lo[VOL_PARTS];\n"
    "    float hi[VOL_PARTS];\n"
    "    int parts = 0;\n"
    "    float depth = texelFetch(depthTex, xy, 0).r;\n"
    "    float zOpaque = vol_opaqueDepth(uv, depth);\n"
    "    if (!(vol_panorama() && panoramaOutside(vol_panoramaAngles(uv)))) {\n"
    "        vec3 a, dir;\n"
    "        vol_eyeRay(uv, a, dir);\n"
    "#ifdef VOL_MESH\n"
    "        parts = vol_meshParts(xy, uv, depth, lo, hi);\n"
    "#else\n"
    "        parts = vol_findParts(vol_objectRay(a, dir), rng, zOpaque, lo, hi);\n"
    "#endif\n"
    "    }\n"
    "    for (int l = 0; l < layers; ++l) {\n"
    "        vec4 h = vec4(0.0);\n"
    "        for (int k = 0; k < 2; ++k) {\n"
    "            int i = 2 * l + k;\n"
    "            if (i >= parts) break;\n"
    "            float f0 = lo[i] <= VOL_Z_FIRST ? -1.0 : clamp((lo[i] - rng.x) / (rng.y - rng.x), -0.4, 1.2);\n"
    // Un tratto piu' sottile di un mezzo float resta un tratto: il vuoto chiude la lista.
    "            float f1 = hi[i] >= zOpaque ? 4.0 : max((hi[i] - rng.x) / (rng.y - rng.x), max(f0, -0.4) + 0.001);\n"
    "            if (k == 0) h.xy = vec2(f0, f1); else h.zw = vec2(f0, f1);\n"
    "        }\n"
    "        imageStore(holesOut, ivec3(xy, base + l), h);\n"
    "        if (parts <= 2 * l + 1) break;\n"
    "    }\n"
    "}\n";

// 1. LA PROFONDITA' DELL'INTERNO. I due estremi come interi (floatBitsToUint
// cresce coi numeri positivi) per le operazioni atomiche: il buffer parte da
// (massimo, 0) a ogni fotogramma (vol_key).
const char *kObjectRangeMain =
    "layout(std430, binding = %RANGE%) buffer VolObjectRange { uint lo; uint hi; } rangeBuf;\n"
    "void main() {\n"
    "    ivec3 g = ivec3(vu.grid.xyz);\n"
    "    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "    if (xy.x >= g.x || xy.y >= g.y) return;\n"
    "    vec2 uv = (vec2(xy) + 0.5) / vec2(g.xy);\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "    VolObjectRay r = vol_objectRay(a, dir);\n"
    "    if (r.ze <= r.zs) return;\n"
    "    float z = r.zs;\n"
    "    float f = vol_field(vol_rayAt(r, z));\n"
    "    if (vol_opaqueObject() && !(f < 0.0)) return;\n"
    "    int budget = VOL_BUDGET;\n"
    "    float last = -1.0e30;\n"
    "    bool inside = f < 0.0;\n"
    "    bool found = inside;\n"
    "    float first = inside ? vol_fromCamera(r) : 0.0;\n"
    "    for (int i = 0; i < 16; ++i) {\n"
    "        bool crossed;\n"
    "        float c = vol_nextCrossing(r, r.ze, z, f, budget, crossed);\n"
    "        if (inside) last = c;\n"
    "        if (!crossed) break;\n"
    "        inside = !inside;\n"
    "        if (inside && !found) { first = c; found = true; }\n"
    "        if (inside) last = max(last, z);\n"
    "        if (vol_opaqueObject()) break;\n"
    "    }\n"
    "    if (!found) return;\n"
    "    atomicMin(rangeBuf.lo, vol_key(vol_zOf(r, first)));\n"
    "    atomicMax(rangeBuf.hi, vol_key(vol_zOf(r, last)));\n"
    "}\n";

// LE SUPERFICI PARAMETRICHE (chiesto dall'utente, 2026-12-13). Non hanno un
// campo: l'interno si legge dal raggio, che entra ed esce dalla superficie. Una
// passata della mesh, senza profondita' e senza colore (surface.frag,
// VOLUME_CROSSINGS), scrive in un buffer la distanza di ogni frammento, in liste
// per pixel; un compute le ordina e fra un attraversamento e il successivo, a
// coppie, c'e' l'interno. Da li' tutto e' come per il ray marching: la lista degli
// interni, la griglia, il gas per pixel.
//  - LA CAMERA DENTRO: il numero di attraversamenti davanti e' dispari
//    (vol_cameraInside).
//  - UNA SUPERFICIE CHE SI ATTRAVERSA, anche non orientabile: la parita' basta, e
//    le zone coperte due volte risultano fuori. Una superficie percorsa due volte
//    (v fino a 4 pi) ha attraversamenti doppi alla stessa distanza: si
//    uniscono (VOL_SAME).
//  - LE CUCITURE: dove la superficie si richiude i vertici dei due lati possono
//    differire di un arrotondamento, e un pixel perde o conta due volte un
//    attraversamento. La sua parita' e' sbagliata, e si prende la lista di un
//    pixel vicino che l'ha giusta; senza, niente gas.
// Il buffer: larghezza, altezza, nodi disponibili, nodi usati, il massimo usato nel
// fotogramma; una testa per pixel (0 = lista vuota); i nodi, distanza e successivo. Uno
// solo, gli oggetti lo usano uno dopo l'altro: kMeshClearMain lo svuota.
// QUANTI NODI non si sa prima: dipende dalla figura e da dove la si guarda (segnalato
// dall'utente, 2026-12-14: da dentro una figura grande in S3 non bastavano, le pareti
// disegnate per ultime non ci stavano e mancava il gas a blocchi di 16 pixel, quelli
// in cui la GPU divide lo schermo). Il conteggio va avanti anche oltre lo spazio: si
// rilegge (readCrossingsPeak), e il buffer cresce prima di riempirsi.
constexpr float kMeshNodesPerPixel =
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
    2;
#else
    3;
#endif
const char *kMeshClearMain =
    "layout(local_size_x = 64) in;\n"
    "layout(std430, binding = %CROSSINGS%) buffer VolCrossings { uint width; uint height; uint capacity; uint count; uint peak; uint data[]; } crossings;\n"
    "void main() {\n"
    "    uint id = gl_WorkGroupID.y * 65472u + gl_GlobalInvocationID.x;\n"
    "    if (id == 0u) { crossings.peak = max(crossings.peak, crossings.count); crossings.count = 0u; }\n"
    "    if (id < crossings.width * crossings.height) crossings.data[id] = 0u;\n"
    "}\n";
const char *kMeshLists =
    "layout(std430, binding = %CROSSINGS%) readonly buffer VolCrossings { uint width; uint height; uint capacity; uint count; uint peak; uint data[]; } crossings;\n"
    "const int VOL_CROSS = 2 * VOL_PARTS;\n"
    // La profondita' di un attraversamento da cio' che ha scritto la mesh
    // (surface.frag, crossingDepth).
    "float vol_crossingDepth(ivec2 px, float d) {\n"
    "#if defined(VOL_HALFSPACE)\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay((vec2(px) + 0.5) / vu.view.xy, a, dir);\n"
    "    return (vol_hsA(a.xy) - d) / vol_hsSin();\n"
    "#elif defined(VOL_CURVED) && !defined(VOL_OUTSIDE)\n"
    "    return d * vu.curved.z;\n"
    "#else\n"
    "    return d;\n"
    "#endif\n"
    "}\n"
    // UNA SUPERFICIE CHE SI COPRE DUE VOLTE con vertici diversi (Spheroid: u fa quasi due
    // volte il giro; segnalato dall'utente, 2026-12-14): le sue pareti arrivano a coppie
    // quasi alla stessa distanza, e la parita' direbbe che dentro non c'e' niente. Quando
    // lo si e' riconosciuto (kMeshRangeMain, GLWidget::readMeshPairs) col2.w e' la
    // distanza entro cui due attraversamenti sono la stessa parete; negativo = la
    // figura non e' doppia, e il valore serve solo a riconoscerla. vol_merge: quella
    // in uso, che vol_meshParts prova a cambiare dove i conti non tornano (di striscio
    // le due copie si scostano di piu').
    "float vol_merge = 0.0;\n"
    "bool vol_doubled() { return vu.col2.w > 0.0; }\n"
    // Gli attraversamenti di un pixel dal piu' vicino, i primi VOL_CROSS; quanti
    // sono in tutto in total.
    "int vol_readCrossings(ivec2 px, out float z[VOL_CROSS], out int total) {\n"
    "    for (int i = 0; i < VOL_CROSS; ++i) z[i] = 0.0;\n"
    "    total = 0;\n"
    "    int n = 0;\n"
    "    if (px.x < 0 || px.y < 0 || px.x >= int(crossings.width) || px.y >= int(crossings.height)) return 0;\n"
    "    uint heads = crossings.width * crossings.height;\n"
    "    uint at = crossings.data[uint(px.y) * crossings.width + uint(px.x)];\n"
    "    for (int guard = 0; guard < 64; ++guard) {\n"
    "        if (at == 0u) break;\n"
    "        uint node = heads + 2u * (at - 1u);\n"
    "        float d = vol_crossingDepth(px, uintBitsToFloat(crossings.data[node]));\n"
    "        at = crossings.data[node + 1u];\n"
    "#if defined(VOL_SPHERICAL) && !defined(VOL_OUTSIDE)\n"
    // Solo l'immagine che si disegna: il suo mezzo giro.
    "        if ((d < VOL_PI * vu.curved.z) != (vu.col1.w < 1.5)) continue;\n"
    "#endif\n"
    "#ifdef VOL_CURVED\n"
    "        float same = 2e-5 * max(abs(d), 1.0);\n"   // sinh, log: piu' arrotondamenti
    "#else\n"
    "        float same = vol_panorama() ? 3e-7 : 4e-6 * max(d, 1.0);\n"
    "#endif\n"
    "        same = max(same, vol_merge);\n"
    "        int i = 0;\n"
    "        for (; i < n; ++i)\n"
    "            if (z[i] >= d) break;\n"
    "        if (i < n && z[i] - d <= same) continue;\n"
    "        if (i > 0 && d - z[i - 1] <= same) continue;\n"
    "        ++total;\n"
    "        if (i >= VOL_CROSS) continue;\n"
    "        if (n < VOL_CROSS) ++n;\n"
    "        for (int k = n - 1; k > i; --k) z[k] = z[k - 1];\n"
    "        z[i] = d;\n"
    "    }\n"
    "    if (vol_panorama())\n"
    "        for (int i = 0; i < n; ++i) z[i] = vol_opaqueDepth(vec2(0.5), z[i]);\n"
    "    return n;\n"
    "}\n";
// La prima e l'ultima profondita', e quanti raggi ne hanno un numero dispari: ogni
// gruppo fa i suoi conti e li versa una volta. Un pixel ogni 16, anche i conti per
// riconoscere una superficie doppia: fra quali profondita' sta la mesh, e in quanti
// pixel le pareti sono a coppie (piu' vicine di |col2.w|).
const char *kMeshRangeMain =
    "layout(std430, binding = %RANGE%) buffer VolObjectRange { uint lo; uint hi; uint odd; uint even;"
    " uint rawLo; uint rawHi; uint paired; uint counted; } rangeBuf;\n"
    "shared uint g_lo;\n"
    "shared uint g_hi;\n"
    "shared uint g_odd;\n"
    "shared uint g_even;\n"
    "void main() {\n"
    "    if (gl_LocalInvocationIndex == 0u) { g_lo = 0xffffffffu; g_hi = 0u; g_odd = 0u; g_even = 0u; }\n"
    "    memoryBarrierShared();\n"
    "    barrier();\n"
    "    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "    if (xy.x < int(vu.view.x) && xy.y < int(vu.view.y)) {\n"
    "        if ((xy.x & 3) == 1 && (xy.y & 3) == 1) {\n"
    "            float c[VOL_CROSS];\n"
    "            int all;\n"
    "            vol_merge = 0.0;\n"
    "            int m = vol_readCrossings(xy, c, all);\n"
    "            if (m > 0) {\n"
    "                int close = 0;\n"
    "                for (int i = 0; i < m; ++i)\n"
    "                    if ((i > 0 && c[i] - c[i - 1] < abs(vu.col2.w)) || (i + 1 < m && c[i + 1] - c[i] < abs(vu.col2.w))) ++close;\n"
    "                atomicMin(rangeBuf.rawLo, vol_key(c[0]));\n"
    "                atomicMax(rangeBuf.rawHi, vol_key(c[m - 1]));\n"
    "                atomicAdd(rangeBuf.counted, 1u);\n"
    "                if (5 * close >= 3 * m) atomicAdd(rangeBuf.paired, 1u);\n"
    "            }\n"
    "        }\n"
    "        vol_merge = max(vu.col2.w, 0.0);\n"
    "#ifdef VOL_SPHERICAL\n"
    // I tratti interni, che possono cominciare e finire senza un attraversamento.
    "        float lo[VOL_PARTS];\n"
    "        float hi[VOL_PARTS];\n"
    "        int parts = vol_meshParts(xy, (vec2(xy) + 0.5) / vu.view.xy, 1.0, lo, hi);\n"
    "        if (parts > 0) {\n"
    "            atomicMin(g_lo, vol_key(lo[0]));\n"
    "            atomicMax(g_hi, vol_key(hi[parts - 1]));\n"
    "        }\n"
    "        int total = vol_mapVote > 0 ? 1 : 0;\n"
    "        bool voted = vol_mapVote != 0;\n"
    "#else\n"
    "        const bool voted = true;\n"
    "        float z[VOL_CROSS];\n"
    "        int total;\n"
    "        int n = vol_readCrossings(xy, z, total);\n"
    "        if (n > 0) {\n"
    "            atomicMin(g_lo, vol_key(z[0]));\n"
    "            atomicMax(g_hi, vol_key(z[n - 1]));\n"
    "        }\n"
    "#endif\n"
    "        if (voted) { if ((total & 1) == 1) atomicAdd(g_odd, 1u); else atomicAdd(g_even, 1u); }\n"
    "    }\n"
    "    memoryBarrierShared();\n"
    "    barrier();\n"
    "    if (gl_LocalInvocationIndex == 0u) {\n"
    "        if (g_hi > 0u) { atomicMin(rangeBuf.lo, g_lo); atomicMax(rangeBuf.hi, g_hi); }\n"
    "        atomicAdd(rangeBuf.odd, g_odd);\n"
    "        atomicAdd(rangeBuf.even, g_even);\n"
    "    }\n"
    "}\n";
// LA CAMERA E' UNA SOLA (segnalato dall'utente, 2026-12-25: triangoli senza gas in un
// labirinto di corridoi sottili): da dentro tutti i raggi di un'immagine partono dallo
// stesso punto (la camera, o il suo antipodo), dentro o fuori per tutti. La mappa e'
// grossolana e in un corridoio sottile sbaglia qualche pixel: kMeshRangeMain conta le
// risposte sicure, e la lista degli interni prende quella dei piu' (vol_mapStart). Solo
// per una superficie OPACA, di cui conta il primo tratto: di una trasparente contano
// tutti, e a partire dalla camera una parete contata male (Spheroid, che si copre due
// volte) li rovescerebbe fino in fondo; vol_meshStart parte dal tratto piu' lungo.
// S3: DENTRO O FUORI NON LO DICE LA PARITA'. Lo spazio e' chiuso: un raggio che
// attraversa la superficie una volta puo' partire da dentro o finirci (all'antipodo
// della camera), e una colonna vicino all'orlo di una palla puo' stare tutta nella
// figura senza attraversarla. LA MAPPA DELL'INTERNO lo dice per ogni punto: la mesh
// disegnata nelle coordinate dell'oggetto (surface.vert, VOLUME_MAP), in un secondo
// buffer di liste; un punto e' dentro se sotto di lui, lungo z, la superficie passa un
// numero dispari di volte. I punti della figura sono tutti a meno di mezzo giro dal
// suo centro, e il suo antipodo resta fuori, all'infinito della mappa.
// La mappa e' grossolana (kMapSize): si interroga solo in mezzo al vuoto piu' lungo fra
// due attraversamenti, lontano dalle pareti, e da li' la parita' dice gli altri. Il
// secondo vuoto deve essere d'accordo: se no il pixel sta su una cucitura, e si prende la
// lista di un vicino.
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
constexpr int kMapSize = 256;
#else
constexpr int kMapSize = 512;
#endif
constexpr int kMapNodesPerPixel = 12;
const char *kMeshMap =
    "layout(std430, binding = %MAP%) readonly buffer VolMap { uint width; uint height; uint capacity; uint count; uint peak; uint data[]; } volMap;\n"
    "const int VOL_MAP_CROSS = 24;\n"
    // same: fra due attraversamenti della stessa parete, unita' dell'oggetto (la mappa le
    // comprime lontano dal centro, vol_mapOut le rende); 0 = solo quelli coincidenti.
    "float vol_mapOut(float c) { return c / max(1.0 - abs(c), 1e-6); }\n"
    "int vol_mapBelow(ivec2 px, float z, float same, out int total) {\n"
    "    float at[VOL_MAP_CROSS];\n"
    "    int n = 0;\n"
    "    total = 0;\n"
    "    uint heads = volMap.width * volMap.height;\n"
    "    uint node = volMap.data[uint(px.y) * volMap.width + uint(px.x)];\n"
    "    int below = 0;\n"
    "    for (int guard = 0; guard < 64; ++guard) {\n"
    "        if (node == 0u || n >= VOL_MAP_CROSS) break;\n"
    "        uint k = heads + 2u * (node - 1u);\n"
    "        float d = uintBitsToFloat(volMap.data[k]);\n"
    "        node = volMap.data[k + 1u];\n"
    "        bool seen = false;\n"
    "        for (int i = 0; i < n; ++i)\n"
    "            if (abs(at[i] - d) <= 2e-6 || abs(vol_mapOut(at[i]) - vol_mapOut(d)) < same) seen = true;\n"
    "        if (seen) continue;\n"
    "        at[n] = d;\n"
    "        ++n;\n"
    "        if (d < z) ++below;\n"
    "    }\n"
    "    total = n;\n"
    "    return below;\n"
    "}\n"
    "bool vol_mapInside(vec3 q) {\n"
    "    vec3 c = q / (1.0 + abs(q));\n"
    "    int size = int(volMap.width);\n"
    "    vec2 p = vec2(0.5 + 0.5 * c.x, 0.5 + %MAPY% * 0.5 * c.y) * float(size);\n"
    "    ivec2 px = clamp(ivec2(floor(p)), ivec2(0), ivec2(size - 1));\n"
    "    const ivec2 near[9] = ivec2[9](ivec2(0, 0), ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1),\n"
    "                                   ivec2(1, 1), ivec2(-1, -1), ivec2(1, -1), ivec2(-1, 1));\n"
    // Una superficie chiusa si attraversa un numero pari di volte: se no e' una fessura. Di
    // una doppia, con le coppie unite, una punta sottile puo' ingannare una casella: si
    // votano tutte e nove.
    "    int votes = 0;\n"
    "    float same = max(vu.col2.w, 0.0) * vu.range.w * vol_objectFromP[0][0];\n"
    "#ifdef VOL_TWO_BALLS\n"
    "    same *= vu.curved.z;\n"
    "#elif defined(VOL_OUTSIDE)\n"
    "    same *= 2.0 * vu.curved.z;\n"
    "#endif\n"
    "    for (int k = 0; k < 9; ++k) {\n"
    "        int total;\n"
    "        ivec2 at = clamp(px + near[k], ivec2(0), ivec2(size - 1));\n"
    "        int below = vol_mapBelow(at, c.z, same, total);\n"
    "        if (!vol_doubled()) {\n"
    "            if ((total & 1) == 0) return (below & 1) == 1;\n"
    "            continue;\n"
    "        }\n"
    "        for (int f = 0; f < 2 && (total & 1) == 1; ++f)\n"
    "            below = vol_mapBelow(at, c.z, f == 0 ? 4.0 * same : 0.25 * same, total);\n"
    "        if ((total & 1) == 0) votes += (below & 1) == 1 ? 1 : -1;\n"
    "    }\n"
    "    if (vol_doubled()) return votes > 0;\n"
    "    return false;\n"
    "}\n"
    // Un vuoto e' tutto dentro o tutto fuori: tre punti, a maggioranza. Uno solo, nel mezzo,
    // puo' sfiorare la parete piu' di quanto la mappa distingua (una colonna che passa
    // accanto alla figura ha li' il suo punto piu' vicino).
    "bool vol_gapInside(VolObjectRay r, vec2 gap) {\n"
    "    int votes = 0;\n"
    "    for (int k = 1; k <= 3; ++k)\n"
    "        if (vol_mapInside(vol_rayAt(r, mix(gap.x, gap.y, 0.25 * float(k))))) ++votes;\n"
    "    return votes >= 2;\n"
    "}\n"
    // Gli attraversamenti del pixel px, e se il raggio comincia dentro. Torna 2, o 0 se le
    // due risposte non vanno d'accordo; 1 se il raggio non attraversa niente ma i suoi
    // estremi stanno da due parti: o e' passato per una fessura, o un estremo e' a filo
    // della parete, e la mappa non lo distingue.
    "int vol_meshStart(ivec2 px, VolObjectRay r, vec2 span, out float z[VOL_CROSS], out int n, out bool inside) {\n"
    "    int total;\n"
    "    n = vol_readCrossings(px, z, total);\n"
    "    inside = false;\n"
    "    if (total > VOL_CROSS) return 0;\n"
    "    float w0 = vol_wOf(r, span.x);\n"
    "    float wEnd = vol_wOf(r, span.y);\n"
    "    float best = -1.0, next = -1.0;\n"
    "    vec2 bestAt = vec2(0.0), nextAt = vec2(0.0);\n"
    "    int bestGap = 0, nextGap = 0;\n"
    "    for (int i = 0; i <= n; ++i) {\n"
    "        float w1 = i < n ? vol_wOf(r, z[i]) : wEnd;\n"
    "        float gap = w1 - w0;\n"
    "        vec2 ends = vec2(w0, w1);\n"
    "        if (gap > best) {\n"
    "            next = best; nextAt = bestAt; nextGap = bestGap;\n"
    "            best = gap; bestAt = ends; bestGap = i;\n"
    "        } else if (gap > next) {\n"
    "            next = gap; nextAt = ends; nextGap = i;\n"
    "        }\n"
    "        w0 = w1;\n"
    "    }\n"
    "    bool there = vol_gapInside(r, bestAt);\n"
    "    inside = there != ((bestGap & 1) == 1);\n"
    "    if (n == 0) {\n"
    "        bool ends = vol_mapInside(vol_rayAt(r, vol_wOf(r, span.x))) == inside\n"
    "                 && vol_mapInside(vol_rayAt(r, vol_wOf(r, span.y))) == inside;\n"
    "        return ends ? 2 : 1;\n"
    "    }\n"
    "    if (next <= 0.02 * best) return 2;\n"   // troppo corto per chiedere
    "    return (vol_gapInside(r, nextAt) != ((nextGap & 1) == 1)) == inside ? 2 : 0;\n"
    "}\n"
    "int vol_mapVote = 0;\n"   // la risposta sicura di questo pixel: 1 dentro, -1 fuori, 0 nessuna
    "int vol_meshParts(ivec2 xy, vec2 uv, float depth, out float lo[VOL_PARTS], out float hi[VOL_PARTS]) {\n"
    "    for (int i = 0; i < VOL_PARTS; ++i) { lo[i] = 0.0; hi[i] = 0.0; }\n"
    "    vol_mapVote = 0;\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "    VolObjectRay r = vol_objectRay(a, dir);\n"
    "    if (!r.known) return 0;\n"
    // Il raggio: il mezzo giro dell'immagine, o la colonna nel modello.
    "#ifdef VOL_OUTSIDE\n"
    "    vec2 span = -vol_columnSpan(a.xy).yx;\n"
    "#else\n"
    "    vec2 span = VOL_PI * vu.curved.z * (vu.col1.w < 1.5 ? vec2(0.0, 1.0) : vec2(1.0, 2.0));\n"
    "#endif\n"
    "    float z[VOL_CROSS];\n"
    "    int n;\n"
    "    bool inside;\n"
    "    vol_merge = max(vu.col2.w, 0.0);\n"
    "    int sure = vol_meshStart(xy, r, span, z, n, inside);\n"
    "    for (int k = 0; k < 3 && sure < 2 && vol_doubled(); ++k) {\n"
    "        vol_merge = vu.col2.w * (k == 0 ? 4.0 : k == 1 ? 0.25 : 16.0);\n"
    "        sure = vol_meshStart(xy, r, span, z, n, inside);\n"
    "    }\n"
    "    if (sure < 2) {\n"
    "        vol_merge = max(vu.col2.w, 0.0);\n"
    "        sure = vol_meshStart(xy, r, span, z, n, inside);\n"
    "    }\n"
    "    if (sure == 2) vol_mapVote = inside ? 1 : -1;\n"
    "#ifdef VOL_MAP_START\n"
    "    int start = vol_opaqueObject() ? vol_mapStart() : 0;\n"
    "    if (start != 0 && (sure < 2 || inside != (start > 0))) {\n"
    "        int total;\n"
    "        n = vol_readCrossings(xy, z, total);\n"
    "        inside = start > 0;\n"
    "        sure = 2;\n"
    "    }\n"
    "#endif\n"
    "    if (sure < 2) {\n"
    "        const ivec2 near[8] = ivec2[8](ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1),\n"
    "                                       ivec2(1, 1), ivec2(-1, -1), ivec2(1, -1), ivec2(-1, 1));\n"
    "        bool found = false;\n"
    "        for (int k = 0; k < 8; ++k)\n"
    "            if (vol_meshStart(xy + near[k], r, span, z, n, inside) == 2) { found = true; break; }\n"
    "        if (!found && sure == 0) return 0;\n"
    "        if (!found) vol_meshStart(xy, r, span, z, n, inside);\n"
    "    }\n"
    "    bool opaqueObject = vol_opaqueObject();\n"
    "    if (opaqueObject && !inside) return 0;\n"
    "    float zOpaque = vol_opaqueDepth(uv, depth);\n"
    "    float wall = depth < 1.0 ? vol_opaqueDepth(uv, max(depth - 3e-7, 0.0)) : zOpaque;\n"
    "    int parts = 0;\n"
    "    float from = span.x;\n"
    "    for (int i = 0; i <= n && parts < VOL_PARTS; ++i) {\n"
    "        float to = i < n ? clamp(z[i], span.x, span.y) : span.y;\n"
    "        if (from >= zOpaque) break;\n"
    "        if (inside) {\n"
    "            lo[parts] = from;\n"
    "            hi[parts] = min(to, zOpaque);\n"
    "            if (hi[parts] > lo[parts]) ++parts;\n"
    "            if (opaqueObject) break;\n"
    "        }\n"
    "        if (to >= wall) break;\n"
    "        from = to;\n"
    "        inside = !inside;\n"
    "    }\n"
    "    return parts;\n"
    "}\n";

// I TRATTI DENTRO LA MESH, per la lista degli interni (kObjectHolesMain).
const char *kMeshParts =
    "int vol_meshParts(ivec2 xy, vec2 uv, float depth, out float lo[VOL_PARTS], out float hi[VOL_PARTS]) {\n"
    "    for (int i = 0; i < VOL_PARTS; ++i) { lo[i] = 0.0; hi[i] = 0.0; }\n"
    "    float z[VOL_CROSS];\n"
    "    int total;\n"
    "    vol_merge = max(vu.col2.w, 0.0);\n"
    "    int n = vol_readCrossings(xy, z, total);\n"
    "    const ivec2 near[8] = ivec2[8](ivec2(1, 0), ivec2(-1, 0), ivec2(0, 1), ivec2(0, -1),\n"
    "                                   ivec2(1, 1), ivec2(-1, -1), ivec2(1, -1), ivec2(-1, 1));\n"
    "    bool odd = (total & 1) == 1;\n"
    "    bool inside = odd;\n"
    "#ifdef VOL_OUTSIDE\n"
    "    const bool cut = false;\n"
    "#else\n"
    "    bool cut = vol_ortho();\n"   // il piano della camera puo' tagliare l'oggetto
    "#endif\n"
    "    if (!cut) {\n"
    "        inside = vol_cameraInside();\n"
    "    } else if (odd) {\n"
    // In ortogonale non c'e' un dentro o fuori della camera: una fessura e' un
    // pixel dispari fra vicini che, quasi tutti, non lo sono.
    "        int others = 0;\n"
    "        for (int k = 0; k < 8; ++k) {\n"
    "            float unused[VOL_CROSS];\n"
    "            int count;\n"
    "            vol_readCrossings(xy + near[k], unused, count);\n"
    "            if ((count & 1) == 0) ++others;\n"
    "        }\n"
    "        inside = others < 6;\n"
    "    }\n"
    // Opaca: da fuori si vede la sua superficie e basta (sul contorno le due
    // passate della mesh possono non coprire gli stessi pixel), da dentro il
    // tratto fino alla parete.
    "    bool opaqueObject = vol_opaqueObject();\n"
    "    if (opaqueObject && !inside) return 0;\n"
    "    float zOpaque = vol_opaqueDepth(uv, depth);\n"
    // Da dentro conta solo il primo tratto, fino alla parete che si vede: la parita' non
    // serve, e sulle giunture fra due mesh, dove non torna, lasciava pixel senza gas
    // (segnalato dall'utente, 2026-12-26: labirinto di corridoi in H3).
    "    if (opaqueObject && !cut && (n > 0 || depth < 1.0)) {\n"
    "        hi[0] = n > 0 ? min(z[0], zOpaque) : zOpaque;\n"
    "        return 1;\n"
    "    }\n"
    "    if (odd != inside) {\n"
    "        bool found = false;\n"
    "        for (int k = 0; k < 3 && vol_doubled(); ++k) {\n"
    "            vol_merge = vu.col2.w * (k == 0 ? 4.0 : k == 1 ? 0.25 : 16.0);\n"
    "            n = vol_readCrossings(xy, z, total);\n"
    "            if (((total & 1) == 1) == inside) { found = true; break; }\n"
    "        }\n"
    "        if (!found) vol_merge = max(vu.col2.w, 0.0);\n"
    "        for (int k = 0; k < 8 && !found; ++k) {\n"
    "            n = vol_readCrossings(xy + near[k], z, total);\n"
    "            if (n > 0 && ((total & 1) == 1) == inside) { found = true; break; }\n"
    "        }\n"
    "        if (!found) return 0;\n"
    "    }\n"
    // L'opaco a schermo puo' essere la parete stessa: la sua profondita', a 24
    // bit, lontano sbaglia di qualche centesimo.
    "    float wall = depth < 1.0 ? vol_opaqueDepth(uv, max(depth - 3e-7, 0.0)) : zOpaque;\n"
    "    int parts = 0;\n"
    "    float from = 0.0;\n"
    "    for (int i = 0; i < n && parts < VOL_PARTS; ++i) {\n"
    "        if (inside) {\n"
    "            lo[parts] = from;\n"
    "            hi[parts] = min(z[i], zOpaque);\n"
    "            ++parts;\n"
    "            if (opaqueObject || z[i] >= wall) break;\n"
    "        } else {\n"
    "            from = z[i];\n"
    "            if (from >= wall) break;\n"
    "        }\n"
    "        inside = !inside;\n"
    "    }\n"
    "    return parts;\n"
    "}\n";

// 2. LA GRIGLIA DELL'OGGETTO, fra le due profondita' (vol_objectRange). Il
// codice si valuta solo nella scatola di taglio e accanto; di una superficie
// parametrica, che non ha una scatola, dove la lista degli interni dice che c'e'
// qualcosa, in quella colonna e accanto (le celle vicine servono a interpolare).
const char *kObjectMediumMain =
    "layout(binding = %MEDIUM%, rgba16f) uniform writeonly highp image3D mediumOut;\n"
    "#ifdef VOL_MESH\n"
    "layout(binding = %HOLES%) uniform highp sampler2DArray holesTex;\n"
    "vec2 vol_columnReach(ivec2 xy, vec2 cell) {\n"
    "    vec2 reach = vec2(1e30, -1e30);\n"
    "    int layers = int(vu.holes.w + 0.5);\n"
    "    for (int j = -3; j <= 3; ++j)\n"
    "        for (int i = -3; i <= 3; ++i) {\n"
    "            ivec2 px = ivec2(clamp((vec2(xy) + 0.5 + 0.5 * vec2(float(i), float(j))) * cell, vec2(0.0), vu.view.xy - 1.0));\n"
    "            for (int l = 0; l < layers; ++l) {\n"
    "                vec4 h = texelFetch(holesTex, ivec3(px, int(vu.holes.z + 0.5) + l), 0);\n"
    "                if (h.y <= h.x) break;\n"
    "                reach = vec2(min(reach.x, h.x), max(reach.y, max(h.y, h.w)));\n"
    "            }\n"
    "        }\n"
    "    return reach;\n"
    "}\n"
    "#endif\n"
    "#ifndef VOL_CURVED\n"
    "void main() {\n"
    "    ivec3 g = ivec3(vu.grid.xyz);\n"
    "    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "    vec2 rng = vol_objectRange(xy);\n"
    "    if (rng.y <= rng.x || xy.x >= g.x || xy.y >= g.y) return;\n"
    "    vol_setGlobals();\n"
    "    vec2 uv = (vec2(xy) + 0.5) / vec2(g.xy);\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "    float alongRay = vol_alongRay(dir);\n"
    "    float perScene = length(vol_objectFromEye[0].xyz);\n"
    "#ifdef VOL_MESH\n"
    "    vec2 reach = vol_columnReach(xy, vu.view.xy / vec2(g.xy));\n"
    "    float first = reach.y < reach.x ? 1e30 : vol_objectSliceOf(rng, mix(rng.x, rng.y, clamp(reach.x, 0.0, 1.0))) - 1.5;\n"
    "    float last = reach.y < reach.x ? -1e30 : vol_objectSliceOf(rng, mix(rng.x, rng.y, clamp(reach.y, 0.0, 1.0))) + 1.5;\n"
    "#else\n"
    "    vec3 bMin = vec3(ubuf.x_min, ubuf.y_min, ubuf.z_min);\n"
    "    vec3 bMax = vec3(ubuf.x_max, ubuf.y_max, ubuf.z_max);\n"
    "#endif\n"
    "    for (int k = 0; k < g.z; ++k) {\n"
    "        float z0 = vol_objectDepthAt(rng, float(k));\n"
    "        float z1 = vol_objectDepthAt(rng, float(k + 1));\n"
    "        float zm = vol_objectDepthAt(rng, float(k) + 0.5);\n"
    "        vec3 eyeP = vol_rayPoint(a, dir, zm);\n"
    "        float cell = max((z1 - z0) * alongRay, (vol_ortho() ? 1.0 : zm) * vu.view.w);\n"
    "#ifdef VOL_MESH\n"
    "        bool here = float(k) + 1.0 >= first && float(k) <= last;\n"
    "#else\n"
    "        vec3 q = (vol_objectFromEye * vec4(eyeP, 1.0)).xyz;\n"
    "        vec3 d = abs(q - (bMax + bMin) * 0.5) - (bMax - bMin) * 0.5;\n"
    "        bool here = max(d.x, max(d.y, d.z)) <= 2.0 * cell * perScene;\n"
    "#endif\n"
    "        vec4 v = vec4(0.0);\n"
    "        if (here) {\n"
    "            footprint = cell * vu.range.w;\n"
    "            v = max(volume((vu.sceneFromEye * vec4(eyeP, 1.0)).xyz), vec4(0.0)) * (vu.extra.x * vu.range.w);\n"
    "        }\n"
    "        imageStore(mediumOut, ivec3(xy, k), v);\n"
    "    }\n"
    "}\n"
    "#else\n"
    // NELLA SCENA CURVA: il punto della fetta sul raggio curvo, la cella in lunghezza
    // vera. Da fuori, dove il modello schiaccia lo spazio, piu' campioni per fetta e la
    // loro media, come nella griglia della scena (kOutsideComputeMain).
    "void main() {\n"
    "    ivec3 g = ivec3(vu.grid.xyz);\n"
    "    ivec2 xy = ivec2(gl_GlobalInvocationID.xy);\n"
    "    vec2 rng = vol_objectRange(xy);\n"
    "    if (rng.y <= rng.x || xy.x >= g.x || xy.y >= g.y) return;\n"
    "    vol_setGlobals();\n"
    "    vec2 uv = (vec2(xy) + 0.5) / vec2(g.xy);\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "    VolObjectRay r = vol_objectRay(a, dir);\n"
    "    float pPerObject = 1.0 / vol_objectFromP[0][0];\n"
    "#ifdef VOL_MESH\n"
    "    vec2 reach = vol_columnReach(xy, vu.view.xy / vec2(g.xy));\n"
    "    float first = reach.y < reach.x ? 1e30 : vol_objectSliceOf(rng, mix(rng.x, rng.y, clamp(reach.x, 0.0, 1.0))) - 1.5;\n"
    "    float last = reach.y < reach.x ? -1e30 : vol_objectSliceOf(rng, mix(rng.x, rng.y, clamp(reach.y, 0.0, 1.0))) + 1.5;\n"
    "#endif\n"
    "    for (int k = 0; k < g.z; ++k) {\n"
    "        float z0 = vol_objectDepthAt(rng, float(k));\n"
    "        float z1 = vol_objectDepthAt(rng, float(k + 1));\n"
    "        float zm = vol_objectDepthAt(rng, float(k) + 0.5);\n"
    "        vec4 v = vec4(0.0);\n"
    "        if (r.known) {\n"
    "#ifdef VOL_OUTSIDE\n"
    "            float stretch = vol_stretch(vec3(r.q, -zm)) * vu.curved.x;\n"
    "            float cell = max(z1 - z0, vu.view.w) * stretch;\n"
    "            float len = vol_columnLength(r.q, z0, z1) * vu.curved.x;\n"
    "            int n = int(clamp(ceil((z1 - z0) * stretch / max(len, 0.15)), 1.0, 8.0));\n"
    "#else\n"
    "            float cell = max((z1 - z0) * vu.range.w, vol_spread(zm / vu.curved.z) * vu.curved.x * vu.view.w);\n"
    "            const int n = 1;\n"
    "#endif\n"
    "            vec3 q = vol_rayAt(r, vol_wOf(r, zm));\n"
    "#ifdef VOL_MESH\n"
    "            bool here = float(k) + 1.0 >= first && float(k) <= last;\n"
    "#else\n"
    "            bool here = vol_boxDistance(q) <= 2.0 * cell / pPerObject;\n"
    "#endif\n"
    "            if (here) {\n"
    "                footprint = cell;\n"
    "                for (int i = 0; i < n; ++i) {\n"
    "                    if (n > 1) q = vol_rayAt(r, vol_wOf(r, mix(z0, z1, (float(i) + 0.5) / float(n))));\n"
    "                    v += max(volume(q * pPerObject), vec4(0.0));\n"
    "                }\n"
    "                v *= vu.extra.x * vu.range.w / float(n);\n"
    "            }\n"
    "        }\n"
    "        imageStore(mediumOut, ivec3(xy, k), v);\n"
    "    }\n"
    "}\n"
    "#endif\n";

// 3. IL GAS PER PIXEL. Il gas della scena (la griglia froxels) c'e' gia' nel
// colore: prev = S(z) + T(z) C, fino all'opaco. Con l'oggetto in mezzo (To la
// sua trasparenza, che cala lungo il raggio) il colore giusto e'
//     somma di To T(z) luce  +  somma di S(z) (calo di To)  +  To(fine) prev :
// il gas della scena davanti all'oggetto lo vela e resta intero, quello dietro
// e' velato da lui. Dentro un tratto il gas della scena non c'e', quindi S e T
// sono quelli del suo inizio (env). Le stelle della scena davanti all'oggetto prendono anche
// loro To: approssimazione.
// LE STELLE dell'oggetto (la funzione star), come vol_stars, cella per cella
// nei soli tratti interni: solo dentro l'oggetto, spente a filo delle sue
// pareti. Una stella appena dietro una parete non la passa.
const char *kObjectComposeMain =
    "layout(location = 0) out vec4 fragColor;\n"
    "layout(binding = %DEPTH%) uniform highp sampler2D depthTex;\n"
    "layout(binding = %MEDIUM%) uniform highp sampler3D medium;\n"
    "layout(binding = %FROXELS%) uniform highp sampler3D froxels;\n"
    "%HOLES_FUNC%"
    // La strada del raggio fra due profondita', unita' della scena. Da fuori quella
    // che pesa il gas della scena (vol_columnLength).
    "struct VolPath { float along; vec2 q; };\n"
    "float vol_pathLength(VolPath p, float z0, float z1) {\n"
    "#if defined(VOL_OUTSIDE)\n"
    "    return max(vol_columnLength(p.q, z0, z1), 0.0) * vu.curved.z;\n"
    "#elif defined(VOL_CURVED)\n"
    "    return max(z1 - z0, 0.0);\n"
    "#else\n"
    "    return max(z1 - z0, 0.0) * p.along;\n"
    "#endif\n"
    "}\n"
    // La nebbia di S3 da dentro (curved.y, la densita' per raggio): la luce del gas
    // arriva attenuata come quella degli oggetti (kCurvedComputeMain).
    "float vol_fogTo(float z) {\n"
    "#if defined(VOL_SPHERICAL) && !defined(VOL_OUTSIDE)\n"
    "    return exp(-vu.curved.y * z / vu.curved.z);\n"
    "#else\n"
    "    return 1.0;\n"
    "#endif\n"
    "}\n"
    // Da una profondita' all'altra dentro l'oggetto, un campione per fetta.
    "void vol_integrate(vec2 uv, vec2 rng, VolPath path, float lo, float hi, vec4 env, inout vec3 light, inout float T) {\n"
    "    float s0 = vol_objectSliceOf(rng, lo);\n"
    "    float s1 = vol_objectSliceOf(rng, hi);\n"
    "    int n = int(clamp(ceil(s1 - s0), 1.0, vu.grid.z));\n"
    "    float z0 = lo;\n"
    "    for (int i = 0; i < n; ++i) {\n"
    "        float z1 = i == n - 1 ? hi : vol_objectDepthAt(rng, mix(s0, s1, float(i + 1) / float(n)));\n"
    "        float s = mix(s0, s1, (float(i) + 0.5) / float(n));\n"
    "        vec4 m = texture(medium, vec3(uv, s / vu.grid.z));\n"
    "        float len = vol_pathLength(path, z0, z1);\n"
    "        float tau = exp(-m.a * len);\n"
    "        vec3 sLoc = m.a > 1e-4 ? m.rgb * ((1.0 - tau) / m.a) : m.rgb * len;\n"
    "        light += T * (env.a * vol_fogTo(0.5 * (z0 + z1)) * sLoc + env.rgb * (1.0 - tau));\n"
    "        T *= tau;\n"
    "        z0 = z1;\n"
    "    }\n"
    "}\n"
    "#if defined(HAS_STARS) && defined(VOL_CURVED)\n"
    // UNA STELLA DELL'OGGETTO nella scena curva, misurata come quelle della scena
    // (vol_cellStar): dal suo punto vero, da dentro in angolo, da fuori nel modello.
    "vec3 vol_objectStar(vec3 cell, VolObjectRay r, vec3 u, float zLo, float zHi, out float zStar) {\n"
    "    zStar = 0.0;\n"
    "    vec3 pos = vec3(0.5);\n"
    "    vec3 col = vec3(1.0);\n"
    "    float b = star(cell, pos, col);\n"
    "    if (b <= 0.0) return vec3(0.0);\n"
    "    vec3 at = (vol_objectFromP * vec4(cell + clamp(pos, 0.0, 1.0), 1.0)).xyz;\n"
    "#ifdef VOL_SPHERICAL\n"
    "    vec4 E = s3Point(at);\n"
    "#else\n"
    "    vec4 E = h3Point(at);\n"
    "#endif\n"
    "    float pix = vu.extra.y;\n"
    "#ifdef VOL_OUTSIDE\n"
    "    vec3 m = vol_toModel(E);\n"
    "    float perUnit = vol_stretch(m) * vu.curved.x;\n"
    "    float perPixel = max(pix * perUnit, 1e-12);\n"
    "    float res = smoothstep(1.0, 3.0, 1.0 / perPixel);\n"
    "    vec3 off = vec3(m.xy - r.q, 0.0);\n"
    "    zStar = -m.z;\n"
    "    float eps = 0.1 / perUnit;\n"
    "#else\n"
    "    float n = length(E.xyz);\n"
    "    if (n < 1e-30) return vec3(0.0);\n"
    "    vec3 v = E.xyz / n;\n"
    "    float dist = vol_radius(E);\n"
    "#ifdef VOL_SPHERICAL\n"
    "    if (vu.col1.w > 1.5) { v = -v; dist = 2.0 * VOL_PI - dist; }\n"
    "#endif\n"
    "    float c = dot(v, u);\n"
    "    if (c <= 0.0) return vec3(0.0);\n"
    "    float perPixel = max(pix * vol_spread(dist) * vu.curved.x, 1e-12);\n"
    "    float res = 1.0;\n"
    "    vec3 off = v - u * c;\n"
    "    zStar = dist * vu.curved.z;\n"
    "    float eps = 0.1 / vu.range.w;\n"
    "#endif\n"
    "    float seen = smoothstep(0.0, eps, zHi - zStar)\n"
    "               * (zLo > VOL_Z_FIRST ? smoothstep(0.0, eps, zStar - zLo) : step(0.01 * eps, zStar));\n"
    "    if (seen * res <= 0.0) return vec3(0.0);\n"
    "    float px = length(off) / pix;\n"
    "    float size = max(0.75 + 0.5 * sqrt(b), 0.03 * sqrt(b) / perPixel);\n"
    "    float core = exp(-0.5 * px * px / (size * size));\n"
    "    float halo = 0.12 * exp(-px / min(2.5 * size, 0.04 / perPixel));\n"
    "    float dx = abs(off.x) / pix;\n"
    "    float dy = abs(off.y) / pix;\n"
    "    float spikes = 0.5 * max(b - 1.0, 0.0)\n"
    "                 * (exp(-dy / 0.7 - dx / min(6.0 * size, 0.1 / perPixel))\n"
    "                    + exp(-dx / 0.7 - dy / min(6.0 * size, 0.1 / perPixel)));\n"
    "    float shine = b * (core + halo + spikes) * seen * res * vol_fogTo(zStar);\n"
    "    return shine > 1e-3 && vol_inside(at) ? col * shine : vec3(0.0);\n"
    "}\n"
    "#endif\n"
    "void main() {\n"
    "    fragColor = vec4(0.0, 0.0, 0.0, 1.0);\n"
    "    vec2 rng = texelFetch(rangeTex, ivec2(int(vu.holes.x + 0.5), 0), 0).xy;\n"
    "    if (rng.y <= rng.x) return;\n"
    "    vec2 uv = gl_FragCoord.xy / vu.view.xy;\n"
    "    if (vol_panorama() && panoramaOutside(vol_panoramaAngles(uv))) return;\n"
    "    ivec2 px = ivec2(gl_FragCoord.xy);\n"
    "    float zOpaque = vol_opaqueDepth(uv, texelFetch(depthTex, px, 0).r);\n"
    "    vec3 a, dir;\n"
    "    vol_eyeRay(uv, a, dir);\n"
    "    VolPath path;\n"
    "    path.along = vol_alongRay(dir);\n"
    "    path.q = a.xy;\n"
    // I TRATTI DENTRO L'OGGETTO: dalla lista, se c'e', o cercati qui.
    "    float lo[VOL_PARTS];\n"
    "    float hi[VOL_PARTS];\n"
    "    int parts = 0;\n"
    "    if (vu.holes.z > -0.5) {\n"
    "        int base = int(vu.holes.z + 0.5);\n"
    "        int layers = int(vu.holes.w + 0.5);\n"
    "        for (int l = 0; l < layers; ++l) {\n"
    "            vec4 h = texelFetch(holesTex, ivec3(px, base + l), 0);\n"
    "            if (h.y <= h.x) break;\n"
    "            lo[parts] = vol_holeDepth(h.x, rng, zOpaque);\n"
    "            hi[parts] = vol_holeDepth(h.y, rng, zOpaque);\n"
    "            ++parts;\n"
    "            if (h.w <= h.z) break;\n"
    "            lo[parts] = vol_holeDepth(h.z, rng, zOpaque);\n"
    "            hi[parts] = vol_holeDepth(h.w, rng, zOpaque);\n"
    "            ++parts;\n"
    "        }\n"
    "    } else {\n"
    "#ifndef VOL_MESH\n"
    "        parts = vol_findParts(vol_objectRay(a, dir), rng, zOpaque, lo, hi);\n"
    "#endif\n"
    "    }\n"
    "    if (parts == 0) return;\n"
    "    bool sceneGas = vu.view.z > 0.5;\n"
    "    if (sceneGas) vol_readHoles(px, zOpaque);\n"
    "    vol_envStart();\n"
    "    vec3 light = vec3(0.0);\n"
    "    float T = 1.0;\n"
    "#if (defined(HAS_STARS) || defined(HAS_SOLIDS)) && defined(VOL_CURVED)\n"
    // Le celle lungo il raggio curvo, a corde come nella scena (vol_starsOutside,
    // curved.w), al piu' 64 per tratto.
    "    vol_setGlobals();\n"
    "    VolObjectRay ray = vol_objectRay(a, dir);\n"
    "    vec3 u = normalize(dir);\n"
    "    float pPerObject = 1.0 / vol_objectFromP[0][0];\n"
    "#ifdef VOL_OUTSIDE\n"
    "    float bend = vol_columnBend(a.xy);\n"
    "#elif defined(VOL_SPHERICAL)\n"
    "    const float bend = 3.2;\n"
    "#else\n"
    "    const float bend = 1.0;\n"
    "#endif\n"
    "    float chord = min(sqrt(0.4 / (bend * vu.curved.x)), 8.0 / vu.curved.x) / ray.sigma;\n"
    "    int cells = vu.extra.x > 0.0 && ray.known ? 160 : 0;\n"
    "#elif defined(HAS_STARS) || defined(HAS_SOLIDS)\n"
    "    vol_setGlobals();\n"
    "    vec3 ro = (vu.sceneFromEye * vec4(vol_rayPoint(a, dir, 0.0), 1.0)).xyz;\n"
    "    vec3 rd = normalize(mat3(vu.sceneFromEye) * dir);\n"
    "    float pPerDepth = path.along * vu.range.w;\n"
    "    vec3 rightEye = vec3(1.0, 0.0, 0.0);\n"
    "    vec3 upEye = vec3(0.0, 1.0, 0.0);\n"
    "    if (vol_panorama()) {\n"
    "        rightEye = normalize(vec3(-dir.z, 0.0, dir.x) + vec3(1e-9, 0.0, 0.0));\n"
    "        upEye = cross(-dir, rightEye);\n"
    "    }\n"
    "    vec3 right = normalize(mat3(vu.sceneFromEye) * rightEye);\n"
    "    vec3 up = normalize(mat3(vu.sceneFromEye) * upEye);\n"
    "    vec3 st = vec3(rd.x < 0.0 ? -1.0 : 1.0, rd.y < 0.0 ? -1.0 : 1.0, rd.z < 0.0 ? -1.0 : 1.0);\n"
    "    vec3 tDelta = 1.0 / max(abs(rd), vec3(1e-6));\n"
    "    int cells = vu.extra.x > 0.0 ? 160 : 0;\n"   // Density a 0: niente
    "#endif\n"
    "    for (int i = 0; i < parts; ++i) {\n"
    "        if (sceneGas) vol_envTo(uv, lo[i]);\n"
    "        vec4 env = vec4(vol_envS, vol_envT);\n"
    "#ifdef HAS_SOLIDS\n"
    // I CORPI SOLIDI (kSolidWalk) del tratto, col gas fra l'uno e l'altro; prima delle
    // stelle, che si fermano dove il raggio si chiude. La somma entra in fondo.
    "        vec3 solidLight = vec3(0.0);\n"
    "        float solidT = T;\n"
    "        float zFrom = lo[i];\n"
    "        float zTop = hi[i];\n"
    "#ifdef VOL_CURVED\n"
    "        float wa = vol_wOf(ray, lo[i]);\n"
    "        float wb = vol_wOf(ray, hi[i]);\n"
    "        int pieces = vu.extra.x > 0.0 && ray.known ? int(clamp(ceil((wb - wa) / (0.5 * chord)), 1.0, 128.0)) : 0;\n"
    "#else\n"
    "        int pieces = vu.extra.x > 0.0 ? 1 : 0;\n"
    "#endif\n"
    "        vol_solidBudget = 320;\n"
    "        for (int j = 0; j < pieces && solidT > 0.004; ++j) {\n"
    "#ifdef VOL_CURVED\n"
    "            float w0 = mix(wa, wb, float(j) / float(pieces));\n"
    "            float w1 = mix(wa, wb, float(j + 1) / float(pieces));\n"
    "            vec3 from = vol_rayAt(ray, w0) * pPerObject;\n"
    "            vec3 d = vol_rayAt(ray, w1) * pPerObject - from;\n"
    "            float len = length(d);\n"
    "            if (len < 1e-9) continue;\n"
    "            float zMid = vol_zOf(ray, 0.5 * (w0 + w1));\n"
    "#ifdef VOL_OUTSIDE\n"
    "            float pixel = vu.extra.y * vol_stretch(vec3(a.xy, -zMid)) * vu.curved.x;\n"
    "#else\n"
    "            float pixel = vu.extra.y * vol_spread(zMid / vu.curved.z) * vu.curved.x;\n"
    "#endif\n"
    "            VolWalk walk = vol_walk(from, d / len, 0.0, len, pixel, 0.0);\n"
    "#else\n"
    "            float pix = vu.extra.y;\n"
    "            VolWalk walk = vol_walk(ro, rd, lo[i] * pPerDepth, zTop * pPerDepth,\n"
    "                                    vol_ortho() ? pix * vu.range.w : 0.0, vol_ortho() ? 0.0 : pix);\n"
    "#endif\n"
    "            float at;\n"
    "            vec4 c;\n"
    "            for (int n = 0; n < 64; ++n) {\n"
    "                if (!vol_nextSolid(walk, at, c)) break;\n"
    "#ifdef VOL_CURVED\n"
    "                float z = clamp(vol_zOf(ray, mix(w0, w1, at / len)), zFrom, zTop);\n"
    "#else\n"
    "                float z = clamp(at / pPerDepth, zFrom, zTop);\n"
    "#endif\n"
    "                vol_integrate(uv, rng, path, zFrom, z, env, solidLight, solidT);\n"
    "                solidLight += solidT * c.a * (env.rgb + env.a * mix(vu.fog.rgb, c.rgb, vol_fogTo(z)));\n"
    "                solidT *= 1.0 - c.a;\n"
    "                zFrom = z;\n"
    "                if (solidT < 0.5 * T) hi[i] = min(hi[i], z);\n"
    "                if (solidT < 0.004) break;\n"
    "            }\n"
    "        }\n"
    "#endif\n"
    "#if defined(HAS_STARS) && defined(VOL_CURVED)\n"
    "        float w0 = vol_wOf(ray, lo[i]);\n"
    "        float w1 = vol_wOf(ray, hi[i]);\n"
    "        int chords = int(clamp(ceil((w1 - w0) / chord), 1.0, 64.0));\n"
    "        vec3 pa = vol_rayAt(ray, w0) * pPerObject;\n"
    "        vec3 last = vec3(1e9);\n"
    "        for (int j = 0; j < chords && cells > 0; ++j) {\n"
    "            vec3 pb = vol_rayAt(ray, mix(w0, w1, float(j + 1) / float(chords))) * pPerObject;\n"
    "            vec3 d = pb - pa;\n"
    "            float len = length(d);\n"
    "            vec3 rd = len > 1e-9 ? d / len : vec3(0.0, 0.0, 1.0);\n"
    "            vec3 cell = floor(pa);\n"
    "            vec3 st = vec3(rd.x < 0.0 ? -1.0 : 1.0, rd.y < 0.0 ? -1.0 : 1.0, rd.z < 0.0 ? -1.0 : 1.0);\n"
    "            vec3 tDelta = 1.0 / max(abs(rd), vec3(1e-6));\n"
    "            vec3 tMax = (st * (cell - pa) + st * 0.5 + 0.5) * tDelta;\n"
    "            for (int k = 0; k < 32; ++k) {\n"
    "                if (cells <= 0) break;\n"
    "                if (cell != last) {\n"
    "                    last = cell;\n"
    "                    --cells;\n"
    "                    float zStar;\n"
    "                    vec3 shine = vol_objectStar(cell, ray, u, lo[i], hi[i], zStar);\n"
    "                    if (max(shine.r, max(shine.g, shine.b)) > 0.0) {\n"
    "                        vec3 unused = vec3(0.0);\n"
    "                        float Tstar = T;\n"
    "                        vol_integrate(uv, rng, path, lo[i], zStar, env, unused, Tstar);\n"
    "                        light += shine * Tstar * env.a;\n"
    "                    }\n"
    "                }\n"
    "                if (min(tMax.x, min(tMax.y, tMax.z)) > len) break;\n"
    "                if (tMax.x < tMax.y && tMax.x < tMax.z) { tMax.x += tDelta.x; cell.x += st.x; }\n"
    "                else if (tMax.y < tMax.z) { tMax.y += tDelta.y; cell.y += st.y; }\n"
    "                else { tMax.z += tDelta.z; cell.z += st.z; }\n"
    "            }\n"
    "            pa = pb;\n"
    "        }\n"
    "#elif defined(HAS_STARS)\n"
    "        float sLo = lo[i] * pPerDepth;\n"
    "        float sHi = hi[i] * pPerDepth;\n"
    "        vec3 from = ro + rd * sLo;\n"
    "        vec3 cell = floor(from);\n"
    "        vec3 tMax = (st * (cell - from) + st * 0.5 + 0.5) * tDelta;\n"
    "        for (int j = 0; j < 160; ++j) {\n"
    "            if (--cells < 0) break;\n"
    "            vec3 pos = vec3(0.5);\n"
    "            vec3 col = vec3(1.0);\n"
    "            float b = star(cell, pos, col);\n"
    "            if (b > 0.0) {\n"
    "                vec3 at = cell + clamp(pos, 0.0, 1.0);\n"
    "                float along = dot(at - ro, rd);\n"
    // Dentro il tratto, e spenta in 0.1 di p verso i suoi estremi (dalla parte
    // della camera solo se e' una parete).
    "                float seen = smoothstep(0.0, 0.1, sHi - along)\n"
    "                           * (sLo > 0.0 ? smoothstep(0.0, 0.1, along - sLo) : step(1e-3, along));\n"
    "                if (seen > 0.0) {\n"
    "                    vec3 off = at - ro - rd * along;\n"
    "                    float perPixel = vol_ortho() ? vu.extra.y * vu.range.w : along * vu.extra.y;\n"
    "                    float px = length(off) / perPixel;\n"
    "                    float size = max(0.75 + 0.5 * sqrt(b), 0.03 * sqrt(b) / perPixel);\n"
    "                    float core = exp(-0.5 * px * px / (size * size));\n"
    "                    float halo = 0.12 * exp(-px / min(2.5 * size, 0.04 / perPixel));\n"
    "                    float dx = abs(dot(off, right)) / perPixel;\n"
    "                    float dy = abs(dot(off, up)) / perPixel;\n"
    "                    float spikes = 0.5 * max(b - 1.0, 0.0)\n"
    "                                 * (exp(-dy / 0.7 - dx / min(6.0 * size, 0.1 / perPixel))\n"
    "                                    + exp(-dx / 0.7 - dy / min(6.0 * size, 0.1 / perPixel)));\n"
    "                    float shine = b * (core + halo + spikes) * seen;\n"
    "                    if (shine > 1e-3 && vol_inside((vol_objectFromP * vec4(at, 1.0)).xyz)) {\n"
    "                        float zStar = along / pPerDepth;\n"
    "                        vec3 unused = vec3(0.0);\n"
    "                        float Tstar = T;\n"
    "                        vol_integrate(uv, rng, path, lo[i], zStar, env, unused, Tstar);\n"
    "                        light += col * shine * Tstar * env.a;\n"
    "                    }\n"
    "                }\n"
    "            }\n"
    "            if (min(tMax.x, min(tMax.y, tMax.z)) > sHi - sLo) break;\n"
    "            if (tMax.x < tMax.y && tMax.x < tMax.z) { tMax.x += tDelta.x; cell.x += st.x; }\n"
    "            else if (tMax.y < tMax.z) { tMax.y += tDelta.y; cell.y += st.y; }\n"
    "            else { tMax.z += tDelta.z; cell.z += st.z; }\n"
    "        }\n"
    "#endif\n"
    "#ifdef HAS_SOLIDS\n"
    "        vol_integrate(uv, rng, path, zFrom, zTop, env, solidLight, solidT);\n"
    "        light += solidLight;\n"
    "        T = solidT;\n"
    "#else\n"
    "        vol_integrate(uv, rng, path, lo[i], hi[i], env, light, T);\n"
    "#endif\n"
    "    }\n"
    "    fragColor = vec4(light, T);\n"
    "}\n";

// UN'IMPLICITA APERTA O CHIUSA (segnalato dall'utente, 2026-12-12): il gas sta
// dove il campo e' negativo, e dentro una superficie aperta -- un piano, un
// iperboloide, un giroide senza fine -- quella zona non e' un interno: arriva
// all'infinito. Il giudizio e' sul campo, non sull'equazione, e vale per script,
// rilievi e sezioni 4D:
//  - LONTANO: un punto negativo sulle facce di un cubo di semilato VOL_OPEN_FAR
//    (poco meno di quanto marcia il raggio), dentro il cubo di taglio. Pieno o
//    guscio, la superficie non si chiude.
//  - A GUSCIO (u_renderMode 1) anche un punto negativo sulle facce del cubo di
//    taglio: li' la superficie e' tagliata e si vede dentro. Nel pieno il
//    taglio ha il suo coperchio, e chiude.
// LA PARTE POSITIVA si guarda allo stesso modo: con un meno davanti
// all'equazione l'interno e' lei. Solo a guscio: nel pieno si disegna la parte
// negativa, che li' non ha fine. Un bit per parte (1 la negativa, 2 la positiva).
// UNA GRIGLIA SOLA NON BASTA: un tubo di raggio 0.1 sulla faccia di un cubo di
// lato 90 sta fra un nodo e l'altro. Da ogni nodo si scende lungo la faccia
// verso lo zero del campo (Newton, col solo gradiente tangente): trova il tubo
// da lontano, e il verdetto "aperto" resta sempre un punto negativo vero. La
// soglia, un millesimo oltre la superficie, lascia chiusa una superficie che il
// cubo sfiora soltanto.
constexpr int kOpenProbeNodes = 32;   // per lato di una faccia
const char *kVolumeOpenMain = R"(
layout(local_size_x = 64) in;
layout(std430, binding = %RANGE%) buffer VolObjectOpen { uint open; } openBuf;
const float VOL_OPEN_FAR = 45.0;
const float VOL_OPEN_DEPTH = 1e-3;
void main() {
    const int n = %NODES%;
    int id = int(gl_GlobalInvocationID.x);
    if (id >= 24 * n * n) return;
    float side = id < 12 * n * n ? 1.0 : -1.0;
    id = id % (12 * n * n);
    int face = id / (n * n);
    bool cut = face >= 6;
    if (cut) {
        if (ubuf.u_renderMode != 1) return;
        face -= 6;
    }
    vec3 bMin = vec3(ubuf.x_min, ubuf.y_min, ubuf.z_min);
    vec3 bMax = vec3(ubuf.x_max, ubuf.y_max, ubuf.z_max);
    vec3 lo = max(bMin, vec3(-VOL_OPEN_FAR));
    vec3 hi = min(bMax, vec3(VOL_OPEN_FAR));
    if (lo.x >= hi.x || lo.y >= hi.y || lo.z >= hi.z) return;
    int axis = face / 2;
    bool upper = (face & 1) == 1;
    // La faccia: del cubo lontano se il taglio e' oltre, se no del taglio.
    bool isCut = upper ? bMax[axis] < VOL_OPEN_FAR : bMin[axis] > -VOL_OPEN_FAR;
    if (isCut != cut) return;
    int k = id % (n * n);
    vec2 uv = (vec2(float(k % n), float(k / n)) + 0.5) / float(n);
    vec3 free = vec3(axis == 0 ? 0.0 : 1.0, axis == 1 ? 0.0 : 1.0, axis == 2 ? 0.0 : 1.0);
    vec3 w = axis == 0 ? vec3(0.0, uv) : axis == 1 ? vec3(uv.x, 0.0, uv.y) : vec3(uv, 0.0);
    vec3 at = upper ? hi : lo;
    vec3 q = mix(at, mix(lo, hi, w), free);
    for (int i = 0; i < 20; ++i) {
        float f = side * rawField(q);
        float e = max(1e-3, 1e-4 * max(abs(q.x), max(abs(q.y), abs(q.z))));
        vec3 g = vec3(side * rawField(q + vec3(e, 0.0, 0.0)) - f, side * rawField(q + vec3(0.0, e, 0.0)) - f,
                      side * rawField(q + vec3(0.0, 0.0, e)) - f) / e;
        // IN UNITA' DEL GRADIENTE: lontano un prodotto di piu' fattori (Chain)
        // vale 1e21, e i quadrati dentro length e dot escono dai float: su AMD
        // il confronto saltava e la superficie risultava chiusa, su Apple no
        // (trovato su Linux, 2026-12-12). Un numero non finito conta come dentro.
        float m = max(abs(g.x), max(abs(g.y), abs(g.z)));
        if (m > 0.0 && m < 1e38) {
            f /= m;
            g /= m;
        }
        float slope = length(g);
        if (f < 0.0 && !(-f < VOL_OPEN_DEPTH * slope)) {
            atomicOr(openBuf.open, side > 0.0 ? 1u : 2u);
            return;
        }
        vec3 gt = g * free;
        float g2 = dot(gt, gt);
        if (!(g2 > 0.0) || !(g2 < 1e36)) return;
        vec3 next = clamp(q - gt * ((f + 2.0 * VOL_OPEN_DEPTH * slope) / g2), lo, hi);
        q = mix(at, next, free);
    }
}
)";

// LA MISURA DEL VOLUME DI UN OGGETTO (scelta dell'utente, 2026-12-11): le
// texture Volumes sono fatte per riempire una scena (Nebula: nubi di ~6
// unita', le stelle che la illuminano a 12-14 dal centro), e dentro una sfera
// di raggio 1 se ne vedeva un frammento buio. Nel volume di un oggetto
// un'unita' dell'oggetto vale kObjectVolumeUnits unita' di p: a Scale 1 una
// sfera di raggio 1 contiene una nebulosa intera.
constexpr float kObjectVolumeUnits = 10.0f;

// I passi della ricerca dei tratti interni, per raggio (vol_nextCrossing).
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
constexpr int kObjectVolumeBudget = 160;
#else
constexpr int kObjectVolumeBudget = 400;
#endif

// I binding dei programmi di un oggetto: 0 e 1 sono del campo (il blocco
// dell'oggetto e la sua texture, come nella sonda della guida), poi questi. Le
// immagini dei compute sotto 8: OpenGL usa il binding come unita', e 8 sono
// quelle garantite.
constexpr int kObjBindRangeTex = 2;   // la profondita' dell'interno, un texel per oggetto
constexpr int kObjBindHoles = 3;      // la lista degli interni
constexpr int kObjBindHolesDepth = 4; // la profondita' della scena (nella lista)
constexpr int kObjBindUbo = 5;        // il blocco del volume
constexpr int kObjBindRange = 6;      // la profondita' dell'interno (buffer, nei compute)
constexpr int kObjBindDepth = 6;      // la profondita' della scena (nel disegno)
constexpr int kObjBindMedium = 7;     // la griglia dell'oggetto
constexpr int kObjBindCrossings = 8;  // gli attraversamenti di una mesh (nei compute)
// L'intestazione di un buffer di attraversamenti (kMeshLists), in parole; e quanto
// possono occupare i suoi nodi.
constexpr int kCrossingsHeader = 5;
constexpr int kRangeWords = 8;        // il buffer della profondita' dell'interno (kMeshRangeMain)
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
constexpr quint64 kCrossingsMaxBytes = 256ull << 20;
#else
constexpr quint64 kCrossingsMaxBytes = 1536ull << 20;
#endif
constexpr int kObjBindFroxels = 9;    // la griglia della scena
constexpr int kObjBindMap = 10;       // la mappa dell'interno di una mesh in S3 (nei compute)
// Nella passata della mesh (surface.frag, VOLUME_CROSSINGS), dopo i suoi 0..5.
constexpr int kMeshBindCrossings = 6;
// Nella composizione della scena (VOL_HOLED): dopo blocco, profondita' e griglia.
constexpr int kEnvBindHoles = 3;
constexpr int kEnvBindRangeTex = 4;

// LA LISTA DEGLI INTERNI: i tratti di un raggio in un oggetto, due per strato
// (8 byte a pixel), e quanti oggetti al piu' ne hanno una, i piu' vicini: gli
// altri cercano i tratti nel disegno e il gas della scena entra in loro. Un
// oggetto opaco ha un tratto solo.
constexpr int kObjectParts = 8;
constexpr int kHoleLayers = kObjectParts / 2;
#if defined(Q_OS_ANDROID) || defined(Q_OS_IOS)
constexpr int kHoleObjects = 3;
#else
constexpr int kHoleObjects = 8;
#endif

// I programmi di un oggetto (objectVolumeSource).
enum ObjectProgram { ObjectRange = 0, ObjectMedium = 1, ObjectCompose = 2, ObjectHoles = 3 };

QString uboBlockAt(int binding)
{
    return QString::fromLatin1(kUboBlock).replace(QStringLiteral("binding = 0"),
                                                  QStringLiteral("binding = %1").arg(binding));
}

QString holesFunc(int holesBinding, int rangeBinding)
{
    return QString::fromLatin1(kHolesFunc).replace(QStringLiteral("%HOLES%"), QString::number(holesBinding))
        .replace(QStringLiteral("%RANGETEX%"), QString::number(rangeBinding));
}

template <typename T>
void dropResource(T *&r)
{
    delete r;
    r = nullptr;
}

void releaseMeshCrossings(SurfaceObject::Volume &v)
{
    dropResource(v.crossings);
    dropResource(v.crossingsSrb);
    dropResource(v.clear);
    dropResource(v.clearSrb);
    dropResource(v.map);
    dropResource(v.mapSrb);
    dropResource(v.mapClearSrb);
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
    forgetVolumePrograms();   // i programmi si rifanno al prossimo frame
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

// Lo spazio e la vista di adesso, per i programmi del volume (scena e oggetti).
QString GLWidget::volumeSpaceDefines() const
{
    const bool outside = curvedOutsideView();
    QString src;
    if (curvedSpace()) src += QStringLiteral("#define VOL_CURVED 1\n");
    if (m_spherical) {
        src += QStringLiteral("#define VOL_SPHERICAL 1\n");
        // Il fondo della profondita' di S3 da dentro (sphericalDepthShaderCode).
        src += QStringLiteral("#define VOL_S3_DEPTH_FAR %1\n").arg(kS3DepthFar, 0, 'f', 9);
    }
    if (outside) src += QStringLiteral("#define VOL_OUTSIDE 1\n");
    if (outside && sphericalChartView()) src += QStringLiteral("#define VOL_TWO_BALLS 1\n");
    if (outside && hyperbolicHalfSpaceView()) src += QStringLiteral("#define VOL_HALFSPACE 1\n");
    return src;
}

// Il raggio di un pixel, e nella scena curva la geodetica, le carte e il modello
// della vista.
QString GLWidget::volumeRayCode() const
{
    QString src = QString::fromLatin1(kRayFunc);
    if (curvedSpace()) src += QString::fromLatin1(kCurvedFunc);
    if (curvedOutsideView()) {
        // Il centro delle palle della carta ortogonale, lo stesso di surface.vert.
        src += QStringLiteral("const float VOL_BALL_C = %1;\n").arg(kS3ChartBallCentre, 0, 'f', 6);
        src += QString::fromLatin1(kOutsideFunc);
    }
    return src;
}

// LE FUNZIONI FACOLTATIVE del codice, chieste cella per cella a ogni pixel: le
// stelle (star) e i corpi solidi (solid). Vuoto se non c'e' ne' l'una ne' l'altra.
static QString volumeCellDefines(const QString &code)
{
    static const QRegularExpression starRe(QStringLiteral("\\bfloat\\s+star\\s*\\("));
    static const QRegularExpression solidRe(QStringLiteral("\\bfloat\\s+solid\\s*\\("));
    QString out;
    if (code.contains(starRe)) out += QStringLiteral("#define HAS_STARS 1\n");
    if (code.contains(solidRe)) out += QStringLiteral("#define HAS_SOLIDS 1\n");
    return out;
}

// IL SORGENTE DI UN PROGRAMMA DEL VOLUME: il blocco, il raggio, cio' che il
// codice trova, il codice (quello della libreria o la prova), il main. Nella
// scena curva (lo spazio e la vista di adesso: i programmi si rifanno
// cambiandoli) anche la geodetica e le carte, e il main suo; da fuori il
// modello della vista e la colonna. holed: col gas della scena fuori dagli
// oggetti che hanno il loro (kHolesFunc).
QString GLWidget::volumeSource(bool compute, const QString &userCode, bool holed) const
{
    const QString code = userCode.trimmed().isEmpty() ? QString::fromLatin1(kTestVolume) : userCode;
    const bool curved = curvedSpace();
    const bool outside = curved && curvedOutsideView();
    QString src = QStringLiteral("#version 450\n");
    if (holed) src += QStringLiteral("#define VOL_HOLED 1\n");
    src += volumeSpaceDefines();
    if (compute) {
        src += QStringLiteral("layout(local_size_x = %1, local_size_y = %1, local_size_z = 1) in;\n").arg(kGroup);
    }
    src += QString::fromLatin1(kUboBlock);
    if (compute) src += QStringLiteral("layout(binding = 1, rgba16f) uniform writeonly highp image3D froxels;\n");
    src += panoramaShaderCode();
    src += halfSpaceShaderCode();
    src += volumeRayCode();
    if (compute) {
        src += QString::fromLatin1(kPrelude);
        src += QStringLiteral("// ---- il codice del volume ----\n") + code + QStringLiteral("\n// ----\n");
        if (curved) src += QString::fromLatin1(kCurvedSample);
        src += QString::fromLatin1(!curved ? kComputeMain : outside ? kOutsideComputeMain : kCurvedComputeMain);
    } else {
        // Le stelle, se il codice le da' (float star(vec3 cell, out vec3 pos,
        // out vec3 color)), e i corpi solidi (solid, kSolidWalk): la composizione
        // ha anche il codice.
        const QString cells = volumeCellDefines(code);
        if (!cells.isEmpty()) {
            src += cells;
            src += QString::fromLatin1(kPrelude);
            src += QStringLiteral("// ---- il codice del volume ----\n") + code + QStringLiteral("\n// ----\n");
            src += QString::fromLatin1(kSolidWalk);
        }
        src += QString::fromLatin1(kCompositeMain)
                   .replace(QStringLiteral("%HOLES_FUNC%"), holesFunc(kEnvBindHoles, kEnvBindRangeTex));
    }
    return src;
}

void GLWidget::forgetVolumePrograms()
{
    m_vol.programsBuiltFor.clear();
    m_vol.holedBuiltFor.clear();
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
    dropResource(m_vol.objMedium);
    dropResource(m_vol.objRangeTex);
    dropResource(m_vol.holes);
    dropResource(m_vol.crossings);
    dropResource(m_vol.map);
    m_vol.crossingsSize = QSize();
    dropResource(m_vol.holedCompute);
    dropResource(m_vol.holedComposite);
    dropResource(m_vol.holedCompositeSrb);
    m_vol.objMediumSize = QSize();
    // I programmi degli oggetti legano quelle texture: si rifanno.
    for (const auto &obj : m_objects) releaseObjectVolume(*obj);
    m_vol.targetsFor = nullptr;
    m_vol.targetsSize = QSize();
    m_vol.gridSize = QSize();
    forgetVolumePrograms();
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
    forgetVolumePrograms();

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
        forgetVolumePrograms();
    }
    if (!m_vol.compositeSrb) {
        m_vol.compositeSrb = rhi()->newShaderResourceBindings();
        m_vol.compositeSrb->setBindings({ B::uniformBuffer(0, B::FragmentStage, m_vol.ubo),
                                          B::sampledTexture(1, B::FragmentStage, m_vol.depth, m_vol.nearest),
                                          B::sampledTexture(2, B::FragmentStage, m_vol.froxels, m_vol.linear) });
        if (!m_vol.compositeSrb->create()) return false;
        dropResource(m_vol.composite);
        forgetVolumePrograms();
    }

    // Senza il volume della scena (solo volumi di oggetti) bastano le risorse:
    // i programmi degli oggetti sono loro (ensureObjectVolumePrograms).
    if (!env) return true;

    // I programmi: una volta per codice, spazio e vista (e quando le risorse
    // cambiano). Un codice che non compila spegne il volume finche' non cambia.
    const int space = m_spherical ? 2 : m_hyperbolic ? 1 : 0;
    const QString key = m_vol.code + QStringLiteral("|%1|%2|%3").arg(quintptr(m_vol.rpCompose)).arg(space).arg(int(curvedView()));
    if (m_vol.programsBuiltFor == key && m_vol.composite && m_vol.compute) return true;
    if (!buildVolumePrograms(false, m_vol.compute, m_vol.composite, m_vol.compositeSrb)) {
        m_vol.failed = true;
        return false;
    }
    m_vol.programsBuiltFor = key;
    m_vol.error.clear();
    return true;
}

// I due programmi della scena, la griglia e la composizione, nella variante di
// sempre o in quella col gas fuori dagli oggetti (kHolesFunc).
bool GLWidget::buildVolumePrograms(bool holed, QRhiComputePipeline *&compute, QRhiGraphicsPipeline *&composite,
                                   QRhiShaderResourceBindings *compositeSrb)
{
    dropResource(compute);
    dropResource(composite);
    QShader cs;
    if (!TubeCurveSampler::bakeCompute(rhi(), volumeSource(true, m_vol.code, holed), &cs, &m_vol.error)) {
        qWarning().noquote() << "Volume: il codice non compila:" << m_vol.error;
        return false;
    }
    compute = rhi()->newComputePipeline();
    compute->setShaderStage({ QRhiShaderStage::Compute, cs });
    compute->setShaderResourceBindings(m_vol.computeSrb);
    if (!compute->create()) {
        dropResource(compute);
        return false;
    }
    const QShader vs = bakeShader(QByteArray(kCompositeVs), QShader::VertexStage);
    const QShader fs = bakeShader(volumeSource(false, m_vol.code, holed).toUtf8(), QShader::FragmentStage);
    if (!vs.isValid() || !fs.isValid()) return false;
    // S + T * dst: il colore del gas si somma, la sua trasparenza moltiplica
    // cio' che c'e'. L'alfa della vista resta com'e'.
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::SrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::Zero;
    blend.dstAlpha = QRhiGraphicsPipeline::One;
    composite = rhi()->newGraphicsPipeline();
    composite->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
    composite->setSampleCount(1);
    composite->setDepthTest(false);
    composite->setDepthWrite(false);
    composite->setCullMode(QRhiGraphicsPipeline::None);
    composite->setTargetBlends({ blend });
    composite->setShaderResourceBindings(compositeSrb);
    composite->setRenderPassDescriptor(m_vol.rpCompose);
    if (!composite->create()) {
        dropResource(composite);
        return false;
    }
    return true;
}

// LA LISTA DEGLI INTERNI per quegli strati. Senza (layers = 0) e' di un texel: i
// disegni degli oggetti la legano comunque.
bool GLWidget::ensureVolumeHoles(const QSize &outputSize, int layers)
{
    const QSize size = layers > 0 ? outputSize : QSize(1, 1);
    const int wanted = std::max(layers, 1);
    if (!m_vol.holes || m_vol.holes->pixelSize() != size || m_vol.holes->arraySize() < wanted) {
        dropResource(m_vol.holes);
        m_vol.holes = rhi()->newTextureArray(QRhiTexture::RGBA16F, wanted, size, 1, QRhiTexture::UsedWithLoadStore);
        if (!m_vol.holes->create()) {
            dropResource(m_vol.holes);
            // Memoria finita: almeno quella di un texel, per i disegni.
            if (layers > 0) ensureVolumeHoles(outputSize, 0);
            return false;
        }
    }
    return true;
}

// IL GAS DELLA SCENA FUORI DAGLI OGGETTI (kHolesFunc): i programmi della scena che
// leggono la lista. false = il gas della scena resta dappertutto.
bool GLWidget::ensureHoledPrograms()
{
    using B = QRhiShaderResourceBinding;
    const bool fresh = !m_vol.holedCompositeSrb;
    if (fresh) m_vol.holedCompositeSrb = rhi()->newShaderResourceBindings();
    m_vol.holedCompositeSrb->setBindings({ B::uniformBuffer(0, B::FragmentStage, m_vol.ubo),
                                           B::sampledTexture(1, B::FragmentStage, m_vol.depth, m_vol.nearest),
                                           B::sampledTexture(2, B::FragmentStage, m_vol.froxels, m_vol.linear),
                                           B::sampledTexture(kEnvBindHoles, B::FragmentStage, m_vol.holes, m_vol.nearest),
                                           B::sampledTexture(kEnvBindRangeTex, B::FragmentStage, m_vol.objRangeTex, m_vol.nearest) });
    if (!fresh) m_vol.holedCompositeSrb->updateResources();
    else if (!m_vol.holedCompositeSrb->create()) {
        dropResource(m_vol.holedCompositeSrb);
        return false;
    }
    // Gli stessi ingressi dei programmi di sempre, gia' fatti (ensureVolumeGrid).
    if (m_vol.holedBuiltFor == m_vol.programsBuiltFor) return m_vol.holedCompute && m_vol.holedComposite;
    m_vol.holedBuiltFor = m_vol.programsBuiltFor;
    if (buildVolumePrograms(true, m_vol.holedCompute, m_vol.holedComposite, m_vol.holedCompositeSrb)) return true;
    dropResource(m_vol.holedCompute);
    dropResource(m_vol.holedComposite);
    return false;
}

// PRIMA DEL MAIN PASS: le risorse, il blocco uniforme e la griglia del gas.
// false = niente volume in questo fotogramma (il main pass resta quello di sempre).
bool GLWidget::renderVolumeGrid(QRhiCommandBuffer *cb, const QSize &outputSize,
                                QRhiResourceUpdateBatch *&updates, const std::vector<UboData> &ubos)
{
    m_vol.gasObjects.clear();
    m_vol.sceneGas = false;
    m_vol.holed = false;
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
        // Non "far": su Windows e' una macro di windows.h, e l'app non si compila.
        const float farEdge = std::abs(eyeProj(2, 2)) > 1e-12f ? 1.0f / std::abs(eyeProj(2, 2)) : 1.0f;
        u.range[0] = stereographic ? -std::atan(farEdge) : halfSpace ? -farEdge : -1.0f;
        u.range[1] = stereographic ? std::atan(farEdge) : halfSpace ? farEdge : 1.0f;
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
    u.fog[0] = m_bgColor.x(); u.fog[1] = m_bgColor.y(); u.fog[2] = m_bgColor.z();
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
    const int groupsX = (m_vol.gridSize.width() + kGroup - 1) / kGroup;
    const int groupsY = (m_vol.gridSize.height() + kGroup - 1) / kGroup;

    // I VOLUMI DEGLI OGGETTI (kObjectInside): i blocchi ora, il resto dopo gli
    // opachi, un oggetto alla volta dal piu' lontano (composeVolume).
    using Gas = VolumeState::Gas;
    std::vector<Gas> ready;
    if (!objs.empty() && ensureObjectVolumeTextures() && (m_vol.holes || ensureVolumeHoles(outputSize, 0)))
        for (SurfaceObject *o : objs)
            if (ensureObjectVolumePrograms(*o)
                && (o->engineMode == SurfaceObject::ModeImplicit || (ensureCrossings(outputSize) && ensureMeshCrossings(*o))))
                for (int image = 0; image < o->volume.imageCount; ++image) ready.push_back({ o, image });
    const auto depthOf = [this, curved, outside](const Gas &gas) -> double {
        const SurfaceObject *o = gas.object;
        if (!curved) return (m_view * o->model).map(QVector3D()).z();
        // Nella scena curva: da dentro la distanza (dell'altra immagine di S3, quel
        // che resta del giro), da fuori la z del modello.
        const auto it = std::find_if(m_objects.begin(), m_objects.end(), [o](const auto &p) { return p.get() == o; });
        const Space4::Vec4 p = objectCentreInView(int(it - m_objects.begin()));
        if (!outside) {
            const double d = curvedGeometry().distance(Curved::Space::origin(), p);
            return gas.image == 1 ? d - 2.0 * M_PI : -d;
        }
        if (hyperbolicHalfSpaceView()) {
            const double s = std::max(p.w - p.y, 1e-300);
            return halfSpaceView().map(QVector3D(float(p.x / s), float(1.0 / s), float(p.z / s))).z();
        }
        return sphericalChartView() ? p.z : p.z / (1.0 + p.w);
    };
    std::stable_sort(ready.begin(), ready.end(),
                     [&](const Gas &a, const Gas &b) { return depthOf(a) < depthOf(b); });
    if (!envOn && ready.empty()) return false;
    // La lista degli interni, col volume della scena: i posti ai piu' vicini.
    int places = 0, layers = 0;
    for (const Gas &gas : ready) gas.view().holeSlot = -1;
    // Una superficie parametrica ne ha bisogno comunque: i suoi tratti sono li'.
    for (auto it = ready.rbegin(); it != ready.rend() && places < kHoleObjects; ++it) {
        SurfaceObject &o = *it->object;
        const bool mesh = o.engineMode != SurfaceObject::ModeImplicit;
        if ((!envOn && !mesh) || !ensureObjectHoles(o)) continue;
        SurfaceObject::Volume::Image &view = it->view();
        view.holeSlot = places++;
        view.holeBase = layers;
        view.holeLayers = volumeSeeThrough(o) ? kHoleLayers : 1;
        layers += view.holeLayers;
    }
    if (!ready.empty()) {
        const bool listed = ensureVolumeHoles(outputSize, layers) && layers > 0;
        m_vol.holed = envOn && listed && ensureHoledPrograms();
        if (!listed) {
            places = 0;
            for (const Gas &gas : ready) gas.view().holeSlot = -1;
        }
        // Senza la lista una mesh non ha tratti da riempire.
        ready.erase(std::remove_if(ready.begin(), ready.end(), [this](const Gas &gas) {
            return !m_vol.holes || (gas.object->engineMode != SurfaceObject::ModeImplicit && gas.view().holeSlot < 0);
        }), ready.end());
    }
    u.holes[1] = float(places);
    updates->updateDynamicBuffer(m_vol.ubo, 0, sizeof(u), &u);
    for (const Gas &gas : ready) {
        SurfaceObject *o = gas.object;
        const SurfaceObject::Volume::Image &view = gas.view();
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
        // Nella scena curva il punto dell'oggetto lo da' il raggio del marcher, e
        // sceneFromEye resta quella della vista (il semispazio).
        if (!curved) std::memcpy(uo.sceneFromEye, pFromEye.constData(), sizeof(uo.sceneFromEye));
        std::memcpy(uo.eyeFromWorld, objectFromEye.constData(), sizeof(uo.eyeFromWorld));
        std::memcpy(uo.worldFromEye, objectFromP.constData(), sizeof(uo.worldFromEye));
        uo.range[3] = pPerObject / modelScale;
        if (curved) uo.curved[0] = radius * uo.range[3];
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
        uo.view[2] = m_vol.holed ? 1.0f : 0.0f;
        // La distanza fra le due copie di una superficie doppia (vol_merge).
        if (const auto &p = o->volumePairs) uo.col2[3] = 0.01f * p->extent * (p->doubled ? 1.0f : -1.0f);
        // L'immagine di S3: 1 il mezzo giro vicino, 2 quello lontano, 0 tutto il raggio.
        uo.col1[3] = o->volume.imageCount > 1 ? float(gas.image + 1) : 0.0f;
        const bool listed = view.holeSlot >= 0;
        uo.holes[0] = float(listed ? view.holeSlot : kHoleObjects);
        uo.holes[2] = listed ? float(view.holeBase) : -1.0f;
        uo.holes[3] = listed ? float(view.holeLayers) : 0.0f;
        uo.extra[3] = volumeSeeThrough(*o) ? 0.0f : 1.0f;
        updates->updateDynamicBuffer(view.ubo, 0, sizeof(uo), &uo);
        if (o->engineMode != SurfaceObject::ModeImplicit) {
            const quint32 header[kCrossingsHeader] = { quint32(outputSize.width()), quint32(outputSize.height()),
                                                       m_vol.crossingsNodes, 0u, 0u };
            updates->uploadStaticBuffer(m_vol.crossings, 0, sizeof(header), header);
            if (m_vol.map) {
                const quint32 side = quint32(m_vol.mapSize);
                const quint32 mapHeader[kCrossingsHeader] = { side, side, side * side * kMapNodesPerPixel, 0u, 0u };
                updates->uploadStaticBuffer(m_vol.map, 0, sizeof(mapHeader), mapHeader);
            }
        }
        // La profondita' dell'interno riparte da (massimo, 0).
        const quint32 emptyRange[kRangeWords] = { 0xffffffffu, 0u, 0u, 0u, 0xffffffffu, 0u, 0u, 0u };
        updates->uploadStaticBuffer(view.rangeBuf, 0, sizeof(emptyRange), emptyRange);
        if (gas.image == 0) setObjectVolumeBindings(*o);
    }
    m_vol.gasObjects = ready;
    // Nessuna mesh col gas: il buffer degli attraversamenti, il piu' grande, si rende.
    if (std::none_of(ready.begin(), ready.end(),
                     [](const Gas &gas) { return gas.object->engineMode != SurfaceObject::ModeImplicit; })) {
        dropResource(m_vol.crossings);
        dropResource(m_vol.map);
        m_vol.crossingsSize = QSize();
    }

    if (envOn) {
        cb->beginComputePass(updates);
        updates = nullptr;
        cb->setComputePipeline(m_vol.holed ? m_vol.holedCompute : m_vol.compute);
        cb->setShaderResources(m_vol.computeSrb);
        cb->dispatch(groupsX, groupsY, 1);
        cb->endComputePass();
        m_vol.sceneGas = true;
    }
    return true;
}

// DOPO GLI OPACHI: chiude il passo della scena, compone il gas, e riapre il
// passo per trasparenti e linee con colore e profondita' conservati.
void GLWidget::composeVolume(QRhiCommandBuffer *cb, const QSize &outputSize)
{
    cb->endPass();
    const int groupsX = (m_vol.gridSize.width() + kGroup - 1) / kGroup;
    const int groupsY = (m_vol.gridSize.height() + kGroup - 1) / kGroup;
    const QRhiCommandBuffer::DynamicOffset dyn(0, 0);
    const auto compute = [&](QRhiComputePipeline *pipeline, QRhiShaderResourceBindings *srb, int x, int y) {
        cb->beginComputePass();
        cb->setComputePipeline(pipeline);
        cb->setShaderResources(srb, 1, &dyn);
        cb->dispatch(x, y, 1);
        cb->endComputePass();
    };
    // La profondita' dell'interno di ogni oggetto col gas, e la lista dei suoi
    // tratti: prima del gas della scena, che li salta.
    const int pixelsX = (outputSize.width() + kGroup - 1) / kGroup;
    const int pixelsY = (outputSize.height() + kGroup - 1) / kGroup;
    bool anyMesh = false;
    for (const VolumeState::Gas &gas : m_vol.gasObjects) {
        SurfaceObject *o = gas.object;
        const bool mesh = o->engineMode != SurfaceObject::ModeImplicit;
        if (mesh) {
            // Un'invocazione per testa, 1023 gruppi di 64 per riga (kMeshClearMain).
            const auto clear = [&](QRhiShaderResourceBindings *srb, int heads) {
                compute(o->volume.clear, srb, std::min(1023, (heads + 63) / 64), (heads + 65471) / 65472);
            };
            clear(o->volume.clearSrb, outputSize.width() * outputSize.height());
            drawMeshCrossings(*o, cb, outputSize, false);
            if (o->volume.map) {
                clear(o->volume.mapClearSrb, m_vol.mapSize * m_vol.mapSize);
                drawMeshCrossings(*o, cb, outputSize, true);
            }
        }
        compute(o->volume.range, gas.view().rangeSrb, mesh ? pixelsX : groupsX, mesh ? pixelsY : groupsY);
        if (gas.view().holeSlot >= 0) compute(o->volume.holes, gas.view().holesSrb, pixelsX, pixelsY);
        if (mesh && gas.image == 0) readMeshPairs(*o, cb);
        anyMesh = anyMesh || mesh;
    }
    if (anyMesh) readCrossingsPeak(cb);
    if (m_vol.sceneGas) {
        cb->beginPass(m_vol.rtCompose, QColor(0, 0, 0, 0), { 1.0f, 0 });
        cb->setGraphicsPipeline(m_vol.holed ? m_vol.holedComposite : m_vol.composite);
        cb->setViewport(QRhiViewport(0, 0, outputSize.width(), outputSize.height()));
        cb->setShaderResources(m_vol.holed ? m_vol.holedCompositeSrb : m_vol.compositeSrb);
        cb->draw(3);
        cb->endPass();
    }
    // Il gas dentro gli oggetti: la griglia di ciascuno e il disegno sopra cio'
    // che c'e'.
    for (const VolumeState::Gas &gas : m_vol.gasObjects) {
        SurfaceObject *o = gas.object;
        compute(o->volume.medium, gas.view().mediumSrb, groupsX, groupsY);
        cb->beginPass(m_vol.rtCompose, QColor(0, 0, 0, 0), { 1.0f, 0 });
        cb->setGraphicsPipeline(o->volume.compose);
        cb->setViewport(QRhiViewport(0, 0, outputSize.width(), outputSize.height()));
        cb->setShaderResources(gas.view().composeSrb, 1, &dyn);
        cb->draw(3);
        cb->endPass();
    }
    cb->beginPass(m_vol.rtRest, QColor(0, 0, 0, 0), { 1.0f, 0 });
}

// =====================================================================
// I VOLUMI DEGLI OGGETTI (kObjectInside; scelta dell'utente, 2026-12-11)
// =====================================================================

SurfaceObject *GLWidget::objectAt(int index) const
{
    return index > 0 && index < int(m_objects.size()) ? m_objects[size_t(index)].get() : nullptr;
}

std::vector<SurfaceObject *> GLWidget::objectVolumesToDraw() const
{
    std::vector<SurfaceObject *> list;
    if (m_isFlatView || !m_scene3D) return list;
    for (size_t k = 1; k < m_objects.size(); ++k) {
        SurfaceObject &o = *m_objects[k];
        if (!o.volume.enabled || !o.ubo || !isOnStage(o)) continue;
        using Inside = SurfaceObject::VolumeInside;
        const Inside::State state = volumeInsideState(o);
        // Di una superficie parametrica non ancora saputa il gas si disegna: se e'
        // aperta la parita' non torna, e resta quasi vuota per qualche fotogramma.
        if (state == Inside::Closed || state == Inside::ClosedInverted
            || (state == Inside::Unknown && o.engineMode != SurfaceObject::ModeImplicit))
            list.push_back(&o);
    }
    return list;
}

// CHIUSO O APERTO. Il ray marching lo chiede alla sua sonda (runVolumeInsideProbes).
// Una superficie parametrica e' chiusa se non ha un bordo da disegnare: la sonda
// dei lati coperti (borderAvailability), o i conti della CPU per un flusso
// geodetico. Un tubo, se si chiude la sua curva, in ogni sua copia.
SurfaceObject::VolumeInside::State GLWidget::volumeInsideState(const SurfaceObject &o) const
{
    using Inside = SurfaceObject::VolumeInside;
    if (o.engineMode == SurfaceObject::ModeImplicit) return o.volumeInside ? o.volumeInside->state : Inside::Unknown;
    if (!o.engine || o.indexCount <= 0) return Inside::Open;
    if (o.isCustomMesh) {
        if (o.borderEdgeWidth <= 0) return Inside::Unknown;
        const float *info = o.borderEdgeData.data() + size_t(8) * o.borderEdgeWidth * 4;
        for (int side = 0; side < 4; ++side)
            if (info[4 + side] < 0.5f) return Inside::Open;
        return Inside::Closed;
    }
    if (o.engine->isTubeModeActive()) {
        for (const MeshPart &p : o.engine->getMeshParts())
            if (!p.uClosed) return Inside::Open;
        return Inside::Closed;
    }
    switch (o.borderAvailability) {
    case BorderAvailability::None: return Inside::Closed;
    case BorderAvailability::Visible: return Inside::Open;
    case BorderAvailability::Unknown: break;
    }
    return Inside::Unknown;
}

// Si vede dentro: trasparente, o (una superficie parametrica) a fil di ferro.
bool GLWidget::volumeSeeThrough(const SurfaceObject &o) const
{
    if (hasTransparentPart(o)) return true;
    if (o.engineMode == SurfaceObject::ModeImplicit || !o.engine) return false;
    for (const MeshPart &p : o.engine->getMeshParts())
        if (effectivePartRenderMode(o, p) == 2) return true;
    return o.renderMode == 2;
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
    // Finche' la risposta non c'e' (il primo fotogramma) vale chiusa: il dock
    // non cambia bersaglio per un'attesa.
    // Una superficie che il tempo apre e chiude (H3 Hyperboloid) il comando lo
    // tiene: il gas c'e' quando e' chiusa, ma il dock non salta a ogni giro.
    if (!o || !m_scene3D) return false;
    if (o->engineMode != SurfaceObject::ModeImplicit) return !objectVolumeOpen(index);
    return !objectVolumeOpen(index) || (o->volumeInside->usesTime && o->volumeInside->wasClosed);
}

bool GLWidget::objectVolumeShown(int index) const
{
    const SurfaceObject *o = objectAt(index);
    return o && o->volume.enabled && !o->volume.failed && objectVolumeHasInside(index) && !objectVolumeOpen(index)
           && isOnStage(*o)
           && !m_isFlatView && rhi() && rhi()->isFeatureSupported(QRhi::Compute);
}

// IL RAGGIO CURVO NELL'OGGETTO, per una mesh: la parte del ray marcher che precede il
// campo (blocco, h3SetupRay o s3SetupRay, RAY_AT), che le matrici dell'oggetto,
// le stesse per le mesh, bastano a far girare.
QString GLWidget::curvedRayLibrary(SurfaceObject &o)
{
    const bool inner = o.raymarchHasInner;   // createImplicitFragmentShader lo riscrive
    QString src = implicitFieldLibrary(createImplicitFragmentShader(o, 0));
    o.raymarchHasInner = inner;
    for (const QString &end : { QStringLiteral("float getCustomImplicit(vec3 pos) {"), QStringLiteral("float rawField(vec3 pos) {") })
        if (const qsizetype at = src.indexOf(end); at >= 0) src.truncate(at);
    src.remove(QStringLiteral("layout(binding=1) uniform sampler2D tex;"));   // non legata per una mesh
    return src;
}

// I PROGRAMMI DI UN OGGETTO: il campo del suo ray marcher (la stessa parte che
// legge la sonda della guida), poi il blocco del volume, il raggio, il dentro,
// cio' che il codice trova, il codice e il main (kObjectInside).
QString GLWidget::objectVolumeSource(SurfaceObject &o, int kind, const QString &code)
{
    const bool mesh = o.engineMode != SurfaceObject::ModeImplicit;
    const QString lib = mesh ? (curvedSpace() ? curvedRayLibrary(o)
                                              : QStringLiteral("#version 450\n") + panoramaShaderCode() + halfSpaceShaderCode())
                                   + QStringLiteral("\n#define VOL_MESH 1\n")
                             : implicitFieldLibrary(createImplicitFragmentShader(o, 0));
    if (lib.isEmpty()) return QString();
    const QString userCode = code.trimmed().isEmpty() ? QString::fromLatin1(kTestVolume) : code;
    const bool draw = kind == ObjectCompose;
    const QString cells = draw ? volumeCellDefines(userCode) : QString();
    QString src = lib + QLatin1Char('\n');
    const bool inverted = o.volumeInside && o.volumeInside->state == SurfaceObject::VolumeInside::ClosedInverted;
    src += inverted ? QStringLiteral("#define VOL_SIGN -1.0\n") : QStringLiteral("#define VOL_SIGN 1.0\n");
    src += cells;
    src += volumeSpaceDefines();
    if (!draw) src += QStringLiteral("layout(local_size_x = %1, local_size_y = %1, local_size_z = 1) in;\n").arg(kGroup);
    src += uboBlockAt(kObjBindUbo);
    // Panorama e semispazio li porta gia' il campo (createImplicitFragmentShader).
    src += volumeRayCode();
    src += QString::fromLatin1(kObjectInside).replace(QStringLiteral("%BUDGET%"), QString::number(kObjectVolumeBudget));
    if (draw || mesh || kind == ObjectHoles)
        src += QString::fromLatin1(kObjectPartsFunc).replace(QStringLiteral("%PARTS%"), QString::number(kObjectParts));
    if (kind == ObjectMedium || !cells.isEmpty()) {
        src += QString::fromLatin1(kPrelude);
        src += QStringLiteral("// ---- il codice del volume ----\n") + userCode + QStringLiteral("\n// ----\n");
        src += QString::fromLatin1(kSolidWalk);
    }
    QString body;
    if (kind == ObjectMedium || kind == ObjectHoles) body = QString::fromLatin1(kObjectRangeRead);
    if (mesh && (kind == ObjectRange || kind == ObjectHoles)) body += QString::fromLatin1(kMeshLists);
    if (mesh && m_spherical && (kind == ObjectRange || kind == ObjectHoles)) {
        // I voti dei pixel li ha contati la passata prima (kMeshRangeMain).
        if (kind == ObjectHoles)
            body += QStringLiteral("#ifndef VOL_OUTSIDE\n#define VOL_MAP_START 1\n"
                                   "int vol_mapStart() { return rangeBuf.odd > rangeBuf.even ? 1 : rangeBuf.even > 0u ? -1 : 0; }\n"
                                   "#endif\n");
        body += QString::fromLatin1(kMeshMap);
        body.replace(QStringLiteral("%MAP%"), QString::number(kObjBindMap));
        // Il verso di y fra lo schermo e il buffer della mappa, del backend.
        body.replace(QStringLiteral("%MAPY%"), rhi()->isYUpInFramebuffer() == rhi()->isYUpInNDC() ? QStringLiteral("1.0")
                                                                                                  : QStringLiteral("-1.0"));
    } else if (mesh && kind == ObjectHoles) {
        body += QString::fromLatin1(kMeshParts);
    }
    body.replace(QStringLiteral("%CROSSINGS%"), QString::number(kObjBindCrossings));
    body += QString::fromLatin1(kind == ObjectRange ? (mesh ? kMeshRangeMain : kObjectRangeMain)
                                : kind == ObjectMedium ? kObjectMediumMain
                                : kind == ObjectHoles ? kObjectHolesMain : kObjectComposeMain);
    body.replace(QStringLiteral("%HOLES_FUNC%"), holesFunc(kObjBindHoles, kObjBindRangeTex));
    body.replace(QStringLiteral("%HOLES%"), QString::number(kObjBindHoles));
    body.replace(QStringLiteral("%HOLESDEPTH%"), QString::number(kObjBindHolesDepth));
    body.replace(QStringLiteral("%RANGE%"), QString::number(kObjBindRange));
    body.replace(QStringLiteral("%DEPTH%"), QString::number(kObjBindDepth));
    body.replace(QStringLiteral("%MEDIUM%"), QString::number(kObjBindMedium));
    body.replace(QStringLiteral("%RANGETEX%"), QString::number(kObjBindRangeTex));
    body.replace(QStringLiteral("%FROXELS%"), QString::number(kObjBindFroxels));
    return src + body;
}

// LA GRIGLIA DI UN OGGETTO (della grandezza di quella della scena): una sola,
// gli oggetti la usano uno dopo l'altro. E la profondita' dell'interno: un texel
// per ogni oggetto della lista, piu' uno per chi non ce l'ha.
bool GLWidget::ensureObjectVolumeTextures()
{
    if (!m_vol.objRangeTex) {
        m_vol.objRangeTex = rhi()->newTexture(QRhiTexture::RGBA32F, QSize(kHoleObjects + 1, 1), 1, QRhiTexture::UsedWithLoadStore);
        if (!m_vol.objRangeTex->create()) {
            dropResource(m_vol.objRangeTex);
            return false;
        }
    }
    if (m_vol.objMedium && m_vol.objMediumSize == m_vol.gridSize) return true;
    dropResource(m_vol.objMedium);
    m_vol.objMedium = rhi()->newTexture(QRhiTexture::RGBA16F, m_vol.gridSize.width(), m_vol.gridSize.height(), kSlices, 1,
                                        QRhiTexture::ThreeDimensional | QRhiTexture::UsedWithLoadStore);
    if (!m_vol.objMedium->create()) {
        dropResource(m_vol.objMedium);
        return false;
    }
    m_vol.objMediumSize = m_vol.gridSize;
    return true;
}

// I binding dei tre programmi, a ogni fotogramma: il blocco dell'oggetto
// (o.ubo) e la sua texture, che il campo puo' leggere, la griglia e la
// profondita' della scena possono essere rifatti.
void GLWidget::setObjectVolumeBindings(SurfaceObject &o)
{
    using B = QRhiShaderResourceBinding;
    SurfaceObject::Volume &v = o.volume;
    QRhiTexture *tex = o.surfaceTexture ? o.surfaceTexture : m_dummyTexture;
    for (int k = 0; k < v.imageCount; ++k) {
        SurfaceObject::Volume::Image &view = v.images[k];
        if (o.engineMode != SurfaceObject::ModeImplicit) {
            // Una mesh: niente campo, gli attraversamenti al suo posto.
            QVarLengthArray<B, 8> range = { B::uniformBufferWithDynamicOffset(0, B::ComputeStage, o.ubo, sizeof(UboData)),
                                            B::uniformBuffer(kObjBindUbo, B::ComputeStage, view.ubo),
                                            B::bufferLoadStore(kObjBindRange, B::ComputeStage, view.rangeBuf),
                                            B::bufferLoad(kObjBindCrossings, B::ComputeStage, m_vol.crossings) };
            if (m_vol.map) range.append(B::bufferLoad(kObjBindMap, B::ComputeStage, m_vol.map));
            view.rangeSrb->setBindings(range.cbegin(), range.cend());
            view.mediumSrb->setBindings({ B::uniformBufferWithDynamicOffset(0, B::ComputeStage, o.ubo, sizeof(UboData)),
                                       B::imageStore(kObjBindRangeTex, B::ComputeStage, m_vol.objRangeTex, 0),
                                       B::sampledTexture(kObjBindHoles, B::ComputeStage, m_vol.holes, m_vol.nearest),
                                       B::uniformBuffer(kObjBindUbo, B::ComputeStage, view.ubo),
                                       B::bufferLoad(kObjBindRange, B::ComputeStage, view.rangeBuf),
                                       B::imageStore(kObjBindMedium, B::ComputeStage, m_vol.objMedium, 0) });
        } else {
        view.rangeSrb->setBindings({ B::uniformBufferWithDynamicOffset(0, B::ComputeStage, o.ubo, sizeof(UboData)),
                                  B::sampledTexture(1, B::ComputeStage, tex, m_sampler),
                                  B::uniformBuffer(kObjBindUbo, B::ComputeStage, view.ubo),
                                  B::bufferLoadStore(kObjBindRange, B::ComputeStage, view.rangeBuf) });
        view.mediumSrb->setBindings({ B::uniformBufferWithDynamicOffset(0, B::ComputeStage, o.ubo, sizeof(UboData)),
                                   B::sampledTexture(1, B::ComputeStage, tex, m_sampler),
                                   B::uniformBuffer(kObjBindUbo, B::ComputeStage, view.ubo),
                                   B::bufferLoad(kObjBindRange, B::ComputeStage, view.rangeBuf),
                                   B::imageStore(kObjBindMedium, B::ComputeStage, m_vol.objMedium, 0),
                                   B::imageStore(kObjBindRangeTex, B::ComputeStage, m_vol.objRangeTex, 0) });
        }
        view.composeSrb->setBindings({ B::uniformBufferWithDynamicOffset(0, B::FragmentStage, o.ubo, sizeof(UboData)),
                                    B::sampledTexture(1, B::FragmentStage, tex, m_sampler),
                                    B::uniformBuffer(kObjBindUbo, B::FragmentStage, view.ubo),
                                    B::sampledTexture(kObjBindDepth, B::FragmentStage, m_vol.depth, m_vol.nearest),
                                    B::sampledTexture(kObjBindMedium, B::FragmentStage, m_vol.objMedium, m_vol.linear),
                                    B::sampledTexture(kObjBindRangeTex, B::FragmentStage, m_vol.objRangeTex, m_vol.nearest),
                                    B::sampledTexture(kObjBindHoles, B::FragmentStage, m_vol.holes, m_vol.nearest),
                                    B::sampledTexture(kObjBindFroxels, B::FragmentStage, m_vol.froxels, m_vol.linear) });
    }
    if (v.holes) {
        setObjectHolesBindings(o);
        for (int k = 0; k < v.imageCount; ++k) v.images[k].holesSrb->updateResources();
    }
    if (v.crossingsSrb) {
        setMeshCrossingsBindings(o);
        v.crossingsSrb->updateResources();
        v.clearSrb->updateResources();
        if (v.mapSrb) {
            v.mapSrb->updateResources();
            v.mapClearSrb->updateResources();
        }
    }
    if (!v.ready) return;   // i primi, prima di create()
    for (int k = 0; k < v.imageCount; ++k) {
        v.images[k].rangeSrb->updateResources();
        v.images[k].mediumSrb->updateResources();
        v.images[k].composeSrb->updateResources();
    }
}

void GLWidget::setObjectHolesBindings(SurfaceObject &o)
{
    using B = QRhiShaderResourceBinding;
    SurfaceObject::Volume &v = o.volume;
    QRhiTexture *tex = o.surfaceTexture ? o.surfaceTexture : m_dummyTexture;
    for (int k = 0; k < v.imageCount; ++k) {
        SurfaceObject::Volume::Image &view = v.images[k];
        if (o.engineMode != SurfaceObject::ModeImplicit) {
            QVarLengthArray<B, 10> list = { B::uniformBufferWithDynamicOffset(0, B::ComputeStage, o.ubo, sizeof(UboData)),
                                      B::imageStore(kObjBindRangeTex, B::ComputeStage, m_vol.objRangeTex, 0),
                                      B::imageStore(kObjBindHoles, B::ComputeStage, m_vol.holes, 0),
                                      B::sampledTexture(kObjBindHolesDepth, B::ComputeStage, m_vol.depth, m_vol.nearest),
                                      B::uniformBuffer(kObjBindUbo, B::ComputeStage, view.ubo),
                                      B::bufferLoad(kObjBindRange, B::ComputeStage, view.rangeBuf),
                                      B::bufferLoad(kObjBindCrossings, B::ComputeStage, m_vol.crossings) };
            if (m_vol.map) list.append(B::bufferLoad(kObjBindMap, B::ComputeStage, m_vol.map));
            view.holesSrb->setBindings(list.cbegin(), list.cend());
            continue;
        }
        view.holesSrb->setBindings({ B::uniformBufferWithDynamicOffset(0, B::ComputeStage, o.ubo, sizeof(UboData)),
                                  B::sampledTexture(1, B::ComputeStage, tex, m_sampler),
                                  B::imageStore(kObjBindRangeTex, B::ComputeStage, m_vol.objRangeTex, 0),
                                  B::imageStore(kObjBindHoles, B::ComputeStage, m_vol.holes, 0),
                                  B::sampledTexture(kObjBindHolesDepth, B::ComputeStage, m_vol.depth, m_vol.nearest),
                                  B::uniformBuffer(kObjBindUbo, B::ComputeStage, view.ubo),
                                  B::bufferLoad(kObjBindRange, B::ComputeStage, view.rangeBuf) });
    }
}

// LA SUPERFICIE SI COPRE DUE VOLTE? (vol_doubled) Lo dicono i conti di kMeshRangeMain, che
// tornano qualche fotogramma dopo: prima quanto e' profonda la figura (extent), poi, con
// la centesima parte di quella come misura, in quanti pixel le pareti sono a coppie. Una
// figura normale ne ha solo sull'orlo: in tutta la libreria, da dentro, al piu' 7 su
// cento; una doppia da 36 (Spheroid) a 79 (Rose Curves). Vale finche' i conti non
// dicono chiaramente il contrario.
void GLWidget::readMeshPairs(SurfaceObject &o, QRhiCommandBuffer *cb)
{
    if (!o.volumePairs) o.volumePairs = std::make_shared<SurfaceObject::VolumePairs>();
    const auto keep = o.volumePairs;
    if (keep->reading) return;
    keep->reading = true;
    keep->result = {};
    // Con quale misura sono fatti questi conti: senza, valgono solo per la profondita'.
    const bool measured = keep->extent > 0.0f;
    const bool outside = curvedOutsideView();
    keep->result.completed = [this, keep, measured, outside] {
        QMetaObject::invokeMethod(this, [this, keep, measured, outside] {
            keep->result.completed = nullptr;
            keep->reading = false;
            quint32 w[kRangeWords] = {};
            if (size_t(keep->result.data.size()) < sizeof(w)) return;
            std::memcpy(w, keep->result.data.constData(), sizeof(w));
            const quint32 paired = w[6], counted = w[7];
            if (counted < 50 || w[5] < w[4]) return;   // quasi niente in vista
            // Come vol_unkey.
            const auto depth = [outside](quint32 k) {
                const quint32 b = !outside ? k : (k & 0x80000000u) ? (k & 0x7fffffffu) : ~k;
                float f;
                std::memcpy(&f, &b, sizeof(f));
                return f;
            };
            const float extent = depth(w[5]) - depth(w[4]);
            bool redraw = false;
            keep->share = measured ? float(paired) / float(counted) : 0.0f;
            if (extent > 0.0f && std::abs(extent - keep->extent) > 0.1f * extent) {
                keep->extent = extent;
                redraw = true;
            }
            const bool doubled = paired * 100 > counted * (keep->doubled ? 8 : 20);
            if (measured && doubled != keep->doubled) {
                keep->doubled = doubled;
                redraw = true;
            }
            if (redraw) update();
        }, Qt::QueuedConnection);
    };
    QRhiResourceUpdateBatch *rb = rhi()->nextResourceUpdateBatch();
    TubeCurveSampler::readComputedBuffer(rb, o.volume.images[0].rangeBuf, kRangeWords * sizeof(quint32), &keep->result);
    cb->resourceUpdate(rb);
}

// QUANTI NODI SERVIVANO in questo fotogramma (il piu' esigente dei suoi oggetti). Sopra
// i quattro quinti dello spazio il buffer cresce, al fotogramma dopo la risposta: di
// solito prima di riempirsi, muovendosi. La misura e' a pixel, e vale anche per una
// cattura o una vista di un'altra grandezza.
void GLWidget::readCrossingsPeak(QRhiCommandBuffer *cb)
{
    if (!m_vol.crossings || m_vol.crossingsRead) return;
    auto read = std::make_shared<QRhiReadbackResult>();
    m_vol.crossingsRead = read;
    const double pixels = double(m_vol.crossingsSize.width()) * double(m_vol.crossingsSize.height());
    const double nodes = double(m_vol.crossingsNodes);
    // Il risultato si tiene da se' finche' non arriva, e si legge fuori da render.
    read->completed = [this, read, pixels, nodes] {
        QMetaObject::invokeMethod(this, [this, read, pixels, nodes] {
            read->completed = nullptr;
            m_vol.crossingsRead.reset();
            quint32 header[kCrossingsHeader] = {};
            if (size_t(read->data.size()) >= sizeof(header)) std::memcpy(header, read->data.constData(), sizeof(header));
            const double peak = double(std::max(header[3], header[4]));
            m_vol.crossingsPeak = pixels > 0.0 ? float(peak / pixels) : 0.0f;
            if (pixels <= 0.0) return;
            const float wanted = float(1.4 * peak / pixels);
            // Cala solo se per un pezzo ne serve meno di un quarto.
            m_vol.crossingsIdle = peak < 0.25 * nodes ? m_vol.crossingsIdle + 1 : 0;
            if (m_vol.crossingsIdle > 120 && m_vol.crossingsPerPixel > 2.0f * wanted) {
                m_vol.crossingsIdle = 0;
                m_vol.crossingsPerPixel = wanted;
                m_vol.crossingsSize = QSize();   // si rifa'
                return;
            }
            if (peak <= 0.8 * nodes || wanted <= m_vol.crossingsPerPixel) return;
            m_vol.crossingsPerPixel = wanted;
            update();
        }, Qt::QueuedConnection);
    };
    QRhiResourceUpdateBatch *rb = rhi()->nextResourceUpdateBatch();
    TubeCurveSampler::readComputedBuffer(rb, m_vol.crossings, kCrossingsHeader * sizeof(quint32), read.get());
    cb->resourceUpdate(rb);
}

// GLI ATTRAVERSAMENTI (kMeshLists): il buffer della vista di adesso.
bool GLWidget::ensureCrossings(const QSize &outputSize)
{
    // In S3 anche la mappa dell'interno (kMeshMap). Si disegna in un angolo della
    // vista, senza colore: non puo' essere piu' grande.
    const int side = m_spherical ? std::min({ kMapSize, outputSize.width(), outputSize.height() }) : 0;
    if (m_vol.mapSize != side || bool(m_vol.map) != (side > 0)) {
        dropResource(m_vol.map);
        m_vol.mapSize = side;
        if (side > 0) {
            m_vol.map = rhi()->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer,
                                         quint32(kCrossingsHeader + side * side * (1 + 2 * kMapNodesPerPixel)) * quint32(sizeof(quint32)));
            if (!m_vol.map->create()) {
                dropResource(m_vol.map);
                return false;
            }
        }
    }
    const quint64 pixels = quint64(outputSize.width()) * quint64(outputSize.height());
    const float perPixel = std::max(m_vol.crossingsPerPixel, kMeshNodesPerPixel * float(volumeImageCount()));
    const quint64 most = kCrossingsMaxBytes / (2 * sizeof(quint32));
    const quint32 nodes = quint32(std::min(quint64(double(pixels) * double(perPixel)), most));
    if (m_vol.crossings && m_vol.crossingsSize == outputSize && m_vol.crossingsNodes >= nodes) return true;
    dropResource(m_vol.crossings);
    m_vol.crossingsNodes = nodes;
    m_vol.crossings = rhi()->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer,
                                       quint32((kCrossingsHeader + pixels + 2 * quint64(nodes)) * sizeof(quint32))
                                           + TubeCurveSampler::kReadbackTail);
    if (!m_vol.crossings->create()) {
        dropResource(m_vol.crossings);
        return false;
    }
    m_vol.crossingsSize = outputSize;
    return true;
}

void GLWidget::setMeshCrossingsBindings(SurfaceObject &o)
{
    using B = QRhiShaderResourceBinding;
    SurfaceObject::Volume &v = o.volume;
    // Quelli della superficie (ensureDynamicBindings), piu' il buffer: gli attraversamenti
    // o la mappa.
    const auto bind = [&](QRhiShaderResourceBindings *draw, QRhiShaderResourceBindings *clear, QRhiBuffer *buffer) {
        draw->setBindings({ B::uniformBufferWithDynamicOffset(0, B::VertexStage | B::FragmentStage, o.ubo, sizeof(UboData)),
                            B::sampledTexture(1, B::FragmentStage,
                                              o.bindingsDynTexture ? o.bindingsDynTexture : m_dummyTexture, m_sampler),
                            tubeFramesBinding(o), borderEdgesBinding(o), sharedEdgesBinding(o), peelPrevBinding(),
                            B::bufferLoadStore(kMeshBindCrossings, B::FragmentStage, buffer) });
        clear->setBindings({ B::uniformBufferWithDynamicOffset(0, B::ComputeStage, o.ubo, sizeof(UboData)),
                             B::bufferLoadStore(kObjBindCrossings, B::ComputeStage, buffer) });
    };
    bind(v.crossingsSrb, v.clearSrb, m_vol.crossings);
    if (v.mapSrb) bind(v.mapSrb, v.mapClearSrb, m_vol.map);
}

// La passata della mesh che li scrive, e il compute che svuota le liste. Il vertex
// e' quello della superficie, compilato per le versioni coi buffer (bakeStorage).
bool GLWidget::ensureMeshCrossings(SurfaceObject &o)
{
    SurfaceObject::Volume &v = o.volume;
    if (v.crossings) return true;
    const auto fail = [&](const QString &why) {
        v.error = why;
        v.failed = true;
        v.ready = false;   // non si ritenta finche' la chiave non cambia
        qWarning().noquote() << "Volume dell'oggetto: gli attraversamenti della mesh non si disegnano:" << why;
        return false;
    };
    if (o.volumeVsSource.isEmpty() || o.peelFsSource.isEmpty()) return fail(QStringLiteral("no surface shader"));
    QString fsSource = o.peelFsSource;
    fsSource.replace(QLatin1String("#define PEEL\n"), QLatin1String("#define VOLUME_CROSSINGS\n"));
    QString clearSource = QStringLiteral("#version 450\n") + QString::fromLatin1(kMeshClearMain);
    clearSource.replace(QStringLiteral("%CROSSINGS%"), QString::number(kObjBindCrossings));
    QShader vs, fs, cs;
    QString error;
    if (!TubeCurveSampler::bakeStorage(rhi(), o.volumeVsSource, QShader::VertexStage, &vs, &error)
        || !TubeCurveSampler::bakeStorage(rhi(), fsSource, QShader::FragmentStage, &fs, &error)
        || !TubeCurveSampler::bakeCompute(rhi(), clearSource, &cs, &error))
        return fail(error);
    // La mappa: gli stessi due shader, con un'altra posizione (VOLUME_MAP).
    QShader mapVs, mapFs;
    const bool map = m_spherical && m_vol.map;
    if (map) {
        const auto mapped = [](QString source) {
            return source.insert(source.indexOf(QLatin1Char('\n')) + 1, QStringLiteral("#define VOLUME_MAP\n"));
        };
        if (!TubeCurveSampler::bakeStorage(rhi(), mapped(o.volumeVsSource), QShader::VertexStage, &mapVs, &error)
            || !TubeCurveSampler::bakeStorage(rhi(), mapped(fsSource), QShader::FragmentStage, &mapFs, &error))
            return fail(error);
        v.mapSrb = rhi()->newShaderResourceBindings();
        v.mapClearSrb = rhi()->newShaderResourceBindings();
    }
    v.crossingsSrb = rhi()->newShaderResourceBindings();
    v.clearSrb = rhi()->newShaderResourceBindings();
    setMeshCrossingsBindings(o);
    v.clear = rhi()->newComputePipeline();
    v.clear->setShaderStage({ QRhiShaderStage::Compute, cs });
    v.clear->setShaderResourceBindings(v.clearSrb);
    QRhiVertexInputLayout layout;
    layout.setBindings({ { sizeof(Vertex) } });
    layout.setAttributes({ { 0, 0, QRhiVertexInputAttribute::Float4, offsetof(Vertex, position) },
                           { 0, 1, QRhiVertexInputAttribute::Float4, offsetof(Vertex, normal) },
                           { 0, 2, QRhiVertexInputAttribute::Float2, offsetof(Vertex, texCoord) } });
    // Nel colore della vista, senza scriverci.
    QRhiGraphicsPipeline::TargetBlend none;
    none.colorWrite = {};
    const auto pass = [&](const QShader &vertex, const QShader &fragment, QRhiShaderResourceBindings *srb) {
        QRhiGraphicsPipeline *p = rhi()->newGraphicsPipeline();
        p->setVertexInputLayout(layout);
        p->setShaderStages({ { QRhiShaderStage::Vertex, vertex }, { QRhiShaderStage::Fragment, fragment } });
        p->setSampleCount(1);
        p->setDepthTest(false);
        p->setDepthWrite(false);
        p->setCullMode(QRhiGraphicsPipeline::None);
        p->setTargetBlends({ none });
        p->setShaderResourceBindings(srb);
        p->setRenderPassDescriptor(m_vol.rpCompose);
        return p;
    };
    bool made = v.crossingsSrb->create() && v.clearSrb->create() && v.clear->create();
    v.crossings = pass(vs, fs, v.crossingsSrb);
    made = made && v.crossings->create();
    if (map) {
        made = made && v.mapSrb->create() && v.mapClearSrb->create();
        v.map = pass(mapVs, mapFs, v.mapSrb);
        made = made && v.map->create();
    }
    if (!made) {
        releaseMeshCrossings(v);
        return fail(QStringLiteral("cannot create the pipeline"));
    }
    return true;
}

// Tutte le parti della mesh, opache, trasparenti o a fil di ferro: la superficie
// e' una sola (drawObject, il disegno del solido).
void GLWidget::drawMeshCrossings(SurfaceObject &o, QRhiCommandBuffer *cb, const QSize &outputSize, bool map)
{
    cb->beginPass(m_vol.rtCompose, QColor(0, 0, 0, 0), { 1.0f, 0 });
    if (o.indexCount > 0 && o.vbo && o.ibo) {
        cb->setGraphicsPipeline(map ? o.volume.map : o.volume.crossings);
        // La mappa nell'angolo da cui gl_FragCoord conta.
        if (map) cb->setViewport(QRhiViewport(0, rhi()->isYUpInFramebuffer() ? 0 : outputSize.height() - m_vol.mapSize,
                                              m_vol.mapSize, m_vol.mapSize));
        else cb->setViewport(QRhiViewport(0, 0, outputSize.width(), outputSize.height()));
        const QRhiCommandBuffer::VertexInput vertices(o.vbo, 0);
        const std::vector<MeshPart> &parts = o.engine->getMeshParts();
        // Le copie della superficie: nel Panorama quelle per la cucitura dietro la camera.
        // In S3 le due immagini, o le due palle; nella mappa una sola.
        const quint32 images = map ? 1u : objectImageCount(o);
        const auto draw = [&](quint32 block, int indexOffset, int indexCount, int vertexOffset) {
            const QRhiCommandBuffer::DynamicOffset ofs(0, block * o.uboBlockStride);
            cb->setShaderResources(map ? o.volume.mapSrb : o.volume.crossingsSrb, 1, &ofs);
            cb->setVertexInput(0, 1, &vertices, o.ibo, quint32(indexOffset * sizeof(unsigned int)), QRhiCommandBuffer::IndexUInt32);
            cb->drawIndexed(indexCount, images, 0, vertexOffset);
        };
        if (parts.size() > 1) {
            for (const MeshPart &p : parts)
                if (p.indexCount > 0) draw(quint32(p.meshIndex), p.indexOffset, p.indexCount, p.vertexOffset);
        } else {
            draw(0, 0, o.indexCount, 0);
        }
    }
    cb->endPass();
}

// Il programma che scrive la lista degli interni di un oggetto: solo quando serve,
// cioe' col volume della scena acceso, o per una superficie parametrica. Si butta con gli altri (releaseObjectVolume).
bool GLWidget::ensureObjectHoles(SurfaceObject &o)
{
    SurfaceObject::Volume &v = o.volume;
    if (v.holes || v.holesFailed) return v.holes;
    QShader cs;
    QString error;
    v.holesFailed = true;
    if (!TubeCurveSampler::bakeCompute(rhi(), objectVolumeSource(o, ObjectHoles, v.code), &cs, &error)) {
        qWarning().noquote() << "Volume dell'oggetto: la lista dell'interno non compila, il gas della scena ci entra:" << error;
        return false;
    }
    if (!m_vol.holes && !ensureVolumeHoles(QSize(), 0)) return false;
    for (int k = 0; k < v.imageCount; ++k) v.images[k].holesSrb = rhi()->newShaderResourceBindings();
    setObjectHolesBindings(o);
    v.holes = rhi()->newComputePipeline();
    v.holes->setShaderStage({ QRhiShaderStage::Compute, cs });
    bool made = true;
    for (int k = 0; k < v.imageCount; ++k) made = v.images[k].holesSrb->create() && made;
    v.holes->setShaderResourceBindings(v.images[0].holesSrb);
    if (!made || !v.holes->create()) {
        dropResource(v.holes);
        for (SurfaceObject::Volume::Image &view : v.images) dropResource(view.holesSrb);
        return false;
    }
    v.holesFailed = false;
    return true;
}

// I programmi di un oggetto: una volta per codice e per pipeline del marcher
// (implicitPipelineGen: equazione, script, rilievi, sezione). Un codice o un
// campo che non compilano lo spengono finche' non cambiano.
bool GLWidget::ensureObjectVolumePrograms(SurfaceObject &o)
{
    SurfaceObject::Volume &v = o.volume;
    const bool mesh = o.engineMode != SurfaceObject::ModeImplicit;
    if (mesh && !ensureCrossings(m_vol.targetsSize)) return false;
    const QString key = (mesh ? QStringLiteral("mesh%1").arg(o.peelSourceGen) : QString::number(o.implicitPipelineGen))
                      + QStringLiteral("|%1|%2|%3|").arg(quintptr(m_vol.rpCompose)).arg(int(curvedView()))
                            .arg(o.volumeInside && o.volumeInside->state == SurfaceObject::VolumeInside::ClosedInverted)
                      + v.code;
    if (v.builtFor == key) return v.ready;
    releaseObjectVolume(o);
    v.builtFor = key;
    v.failed = true;   // finche' non c'e' tutto
    v.error.clear();

    QShader rangeCs, mediumCs;
    const QString rangeSrc = objectVolumeSource(o, ObjectRange, v.code);
    if (rangeSrc.isEmpty()) v.error = QStringLiteral("the object has no ray marching field");
    if (rangeSrc.isEmpty() || !TubeCurveSampler::bakeCompute(rhi(), objectVolumeSource(o, ObjectMedium, v.code), &mediumCs, &v.error)
        || !TubeCurveSampler::bakeCompute(rhi(), rangeSrc, &rangeCs, &v.error)) {
        qWarning().noquote() << "Volume dell'oggetto: non compila:" << v.error;
        return false;
    }
    const QShader vs = bakeShader(QByteArray(kCompositeVs), QShader::VertexStage);
    const QShader fs = bakeShader(objectVolumeSource(o, ObjectCompose, v.code).toUtf8(), QShader::FragmentStage);
    if (!vs.isValid() || !fs.isValid()) {
        v.error = m_lastCompilationError;
        qWarning().noquote() << "Volume dell'oggetto: il disegno non compila:" << v.error;
        return false;
    }

    v.imageCount = volumeImageCount();
    for (int k = 0; k < v.imageCount; ++k) {
        SurfaceObject::Volume::Image &view = v.images[k];
        view.ubo = rhi()->newBuffer(QRhiBuffer::Dynamic, QRhiBuffer::UniformBuffer, sizeof(VolumeUbo));
        view.rangeBuf = rhi()->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer,
                                         kRangeWords * sizeof(quint32) + TubeCurveSampler::kReadbackTail);
        view.rangeSrb = rhi()->newShaderResourceBindings();
        view.mediumSrb = rhi()->newShaderResourceBindings();
        view.composeSrb = rhi()->newShaderResourceBindings();
    }
    setObjectVolumeBindings(o);
    v.range = rhi()->newComputePipeline();
    v.range->setShaderStage({ QRhiShaderStage::Compute, rangeCs });
    v.range->setShaderResourceBindings(v.images[0].rangeSrb);
    v.medium = rhi()->newComputePipeline();
    v.medium->setShaderStage({ QRhiShaderStage::Compute, mediumCs });
    v.medium->setShaderResourceBindings(v.images[0].mediumSrb);
    // Come la composizione della scena: luce + trasparenza * colore, l'alfa resta.
    QRhiGraphicsPipeline::TargetBlend blend;
    blend.enable = true;
    blend.srcColor = QRhiGraphicsPipeline::One;
    blend.dstColor = QRhiGraphicsPipeline::SrcAlpha;
    blend.srcAlpha = QRhiGraphicsPipeline::Zero;
    blend.dstAlpha = QRhiGraphicsPipeline::One;
    v.compose = rhi()->newGraphicsPipeline();
    v.compose->setShaderStages({ { QRhiShaderStage::Vertex, vs }, { QRhiShaderStage::Fragment, fs } });
    v.compose->setSampleCount(1);
    v.compose->setDepthTest(false);
    v.compose->setDepthWrite(false);
    v.compose->setCullMode(QRhiGraphicsPipeline::None);
    v.compose->setTargetBlends({ blend });
    v.compose->setShaderResourceBindings(v.images[0].composeSrb);
    v.compose->setRenderPassDescriptor(m_vol.rpCompose);
    bool made = true;
    for (int k = 0; k < v.imageCount; ++k) {
        SurfaceObject::Volume::Image &view = v.images[k];
        made = made && view.ubo->create() && view.rangeBuf->create() && view.rangeSrb->create()
               && view.mediumSrb->create() && view.composeSrb->create();
    }
    if (!made || !v.range->create() || !v.medium->create() || !v.compose->create()) {
        releaseObjectVolume(o);
        v.builtFor = key;
        return false;
    }
    v.failed = false;
    v.ready = true;
    return true;
}

bool GLWidget::validateObjectVolumeCode(int index, const QString &code, QString *error)
{
    if (error) error->clear();
    SurfaceObject *o = objectAt(index);
    if (!rhi() || !o) return true;
    // Senza un dentro (una superficie parametrica): la sola sintassi, come il
    // volume della scena. Col dentro: col campo dell'oggetto, e anche il
    // disegno, che ha le stelle.
    if (!objectVolumeHasInside(index)) return validateVolumeCode(code, error);
    const QString src = objectVolumeSource(*o, ObjectMedium, code);
    QShader cs;
    if (src.isEmpty() || !TubeCurveSampler::bakeCompute(rhi(), src, &cs, error)) return false;
    if (bakeShader(objectVolumeSource(*o, ObjectCompose, code).toUtf8(), QShader::FragmentStage).isValid()) return true;
    if (error) *error = m_lastCompilationError;
    return false;
}

void GLWidget::releaseObjectVolume(SurfaceObject &o)
{
    SurfaceObject::Volume &v = o.volume;
    dropResource(v.range);
    dropResource(v.medium);
    dropResource(v.compose);
    dropResource(v.holes);
    for (SurfaceObject::Volume::Image &view : v.images) {
        dropResource(view.rangeSrb);
        dropResource(view.mediumSrb);
        dropResource(view.composeSrb);
        dropResource(view.holesSrb);
        dropResource(view.rangeBuf);
        dropResource(view.ubo);
        view.holeSlot = -1;
    }
    releaseMeshCrossings(v);
    v.holesFailed = false;
    v.builtFor.clear();
    v.ready = false;
    m_vol.gasObjects.erase(std::remove_if(m_vol.gasObjects.begin(), m_vol.gasObjects.end(),
                                          [&o](const VolumeState::Gas &gas) { return gas.object == &o; }), m_vol.gasObjects.end());
}

// =====================================================================
// APERTA O CHIUSA (kVolumeOpenMain)
// =====================================================================

bool GLWidget::objectVolumeOpen(int index) const
{
    const SurfaceObject *o = objectAt(index);
    return o && volumeInsideState(*o) == SurfaceObject::VolumeInside::Open;
}

void GLWidget::releaseVolumeInside(SurfaceObject &o)
{
    if (!o.volumeInside) return;
    SurfaceObject::VolumeInside &v = *o.volumeInside;
    dropResource(v.pipeline);
    dropResource(v.srb);
    dropResource(v.buffer);
    v.gen = -1;
    v.key.clear();
}

QRhiResourceUpdateBatch *GLWidget::runVolumeInsideProbes(QRhiCommandBuffer *cb, QRhiResourceUpdateBatch *updates,
                                                         const std::vector<UboData> &ubos)
{
    using Inside = SurfaceObject::VolumeInside;
    if (!m_scene3D || !rhi()->isFeatureSupported(QRhi::Compute)) return updates;
    for (size_t k = 1; k < m_objects.size() && k < ubos.size(); ++k) {
        SurfaceObject &o = *m_objects[k];
        if (o.engineMode != SurfaceObject::ModeImplicit && int(k) == selectedObject()) {
            // Una superficie parametrica non ha una sonda sua: si avvisa il dock
            // quando la risposta cambia (volumeInsideState).
            const Inside::State state = volumeInsideState(o);
            if (state != o.volumeMeshState) {
                o.volumeMeshState = state;
                QMetaObject::invokeMethod(this, [this] { emit objectVolumeInsideChanged(); }, Qt::QueuedConnection);
            }
        }
        if (o.engineMode != SurfaceObject::ModeImplicit || !o.ubo) continue;
        if (!o.volume.enabled && int(k) != selectedObject()) continue;
        if (!o.volumeInside) o.volumeInside = std::make_shared<Inside>();
        Inside &v = *o.volumeInside;
        if (v.reading) {
            update();   // una scena ferma non disegnerebbe il fotogramma che porta la lettura
            continue;
        }
        if (v.gen != o.implicitPipelineGen) {
            releaseVolumeInside(o);
            v.gen = o.implicitPipelineGen;
            v.wasClosed = false;
            const QString code = implicitUserCode(o);
            v.usesTime = implicitCodeReadsTime(code);
            v.usesTexture = implicitCodeReadsTexture(code);
            QString body = QString::fromLatin1(kVolumeOpenMain);
            body.replace(QStringLiteral("%RANGE%"), QString::number(kObjBindRange));
            body.replace(QStringLiteral("%NODES%"), QString::number(kOpenProbeNodes));
            const QString lib = implicitFieldLibrary(createImplicitFragmentShader(o, 0));
            QShader cs;
            QString error;
            v.failed = lib.isEmpty() || !TubeCurveSampler::bakeCompute(rhi(), lib + body, &cs, &error);
            if (!v.failed) {
                v.buffer = rhi()->newBuffer(QRhiBuffer::Static, QRhiBuffer::StorageBuffer,
                                            4 * sizeof(quint32) + TubeCurveSampler::kReadbackTail);
                v.srb = rhi()->newShaderResourceBindings();
                setVolumeInsideBindings(o);
                v.pipeline = rhi()->newComputePipeline();
                v.pipeline->setShaderStage({ QRhiShaderStage::Compute, cs });
                v.pipeline->setShaderResourceBindings(v.srb);
                v.failed = !v.buffer->create() || !v.srb->create() || !v.pipeline->create();
            }
            if (v.failed) {
                qWarning().noquote() << "Volume dell'oggetto: aperto o chiuso non si sa, vale chiuso:" << error;
                v.state = Inside::Closed;
            }
        }
        if (v.failed) continue;

        // GLI INGRESSI DEL CAMPO, come nella sonda della guida (runDriveFieldProbe).
        const UboData &u = ubos[k];
        QByteArray key;
        const auto add = [&key](const void *field, size_t bytes) {
            key.append(reinterpret_cast<const char *>(field), qsizetype(bytes));
        };
        add(&u.mathParams, sizeof(QVector4D));
        add(&u.mathParams2, 3 * sizeof(float));
        if (v.usesTime) add(&u.time, sizeof(float));
        add(&u.omega, 3 * sizeof(float));
        const float *dummy = reinterpret_cast<const float *>(&u.dummyZero);
        if (v.usesTexture) add(dummy, sizeof(float));
        add(dummy + 1, 3 * sizeof(float));
        add(&u.renderMode, sizeof(int));
        add(&u.x_min, 6 * sizeof(float));   // x_min .. z_max
        if (key == v.key) continue;
        v.key = key;

        setVolumeInsideBindings(o);
        v.srb->updateResources();
        if (!updates) updates = rhi()->nextResourceUpdateBatch();
        const quint32 zero[4] = { 0u, 0u, 0u, 0u };
        updates->uploadStaticBuffer(v.buffer, 0, sizeof(zero), zero);
        cb->beginComputePass(updates);
        updates = nullptr;
        cb->setComputePipeline(v.pipeline);
        const QRhiCommandBuffer::DynamicOffset dyn(0, 0);
        cb->setShaderResources(v.srb, 1, &dyn);
        cb->dispatch((24 * kOpenProbeNodes * kOpenProbeNodes + 63) / 64, 1, 1);
        cb->endComputePass();

        // La risposta arriva dentro un fotogramma successivo e si prende fuori
        // da render, in coda; finche' non arriva vale quella di prima.
        QRhiResourceUpdateBatch *rb = rhi()->nextResourceUpdateBatch();
        v.result = {};
        const int gen = v.gen;
        const bool shell = u.renderMode == 1;
        v.result.completed = [this, keep = o.volumeInside, gen, shell] {
            QMetaObject::invokeMethod(this, [this, keep, gen, shell] {
                keep->result.completed = nullptr;
                keep->reading = false;
                if (gen != keep->gen || size_t(keep->result.data.size()) < sizeof(quint32)) {
                    keep->key.clear();   // un altro campo nel frattempo: si richiede
                    update();
                    return;
                }
                quint32 open = 0;
                std::memcpy(&open, keep->result.data.constData(), sizeof(open));
                const Inside::State state = !(open & 1u) ? Inside::Closed
                                          : shell && !(open & 2u) ? Inside::ClosedInverted : Inside::Open;
                if (state != Inside::Open) keep->wasClosed = true;
                if (state == keep->state) return;
                keep->state = state;
                update();
                emit objectVolumeInsideChanged();
            }, Qt::QueuedConnection);
        };
        TubeCurveSampler::readComputedBuffer(rb, v.buffer, sizeof(quint32), &v.result);
        cb->resourceUpdate(rb);
        v.reading = true;
        update();
    }
    return updates;
}

void GLWidget::setVolumeInsideBindings(SurfaceObject &o)
{
    using B = QRhiShaderResourceBinding;
    QRhiTexture *tex = o.surfaceTexture ? o.surfaceTexture : m_dummyTexture;
    o.volumeInside->srb->setBindings({ B::uniformBufferWithDynamicOffset(0, B::ComputeStage, o.ubo, sizeof(UboData)),
                                       B::sampledTexture(1, B::ComputeStage, tex, m_sampler),
                                       B::bufferLoadStore(kObjBindRange, B::ComputeStage, o.volumeInside->buffer) });
}
