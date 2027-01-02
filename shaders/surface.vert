#version 440

// INPUT
#ifdef HAS_WIRE_QUAD
// WIREFRAME A STRISCE DI TRIANGOLI (solo nelle catture di immagini): ogni segmento
// e' una istanza con i due estremi (i vertici della griglia, come nel buffer della
// superficie) e il vertice li legge da qui. Gli altri attributi non servono al
// wireframe: restano variabili locali, cosi' il resto dello shader non cambia.
// La z degli estremi, che nella griglia parametrica vale 0 e qui non si legge
// come coordinata, porta l'immagine di S3 (sphericalImage): una copia dei
// segmenti per immagine (GLWidget::prepareWireQuads).
layout(location = 0) in vec4 wireA;
layout(location = 1) in vec4 wireB;
vec4 vertex;
vec4 normal;
vec2 texCoord;
#else
layout(location = 0) in vec4 vertex;
layout(location = 1) in vec4 normal;
layout(location = 2) in vec2 texCoord;
#endif

// OUTPUT
layout(location = 0) out vec3 v_pos;
layout(location = 1) out vec4 v_normal;
layout(location = 2) out vec2 v_texCoord;
layout(location = 3) out float v_light4D;
layout(location = 4) out float v_spec4D;
// Lato del bordo a cui appartiene il vertice (0-3), -1 per tutto il resto: il
// fragment scarta i tratti coperti del lato (borderFragmentCovered).
layout(location = 5) out float v_borderSide;
// Quanto il tubo prosegue oltre l'inizio di un tratto coperto, in frazione del
// lato: tre quarti del raggio (vedi borderFragmentCovered).
layout(location = 6) out float v_borderReach;
// Punto e normale nella scena prima della rotazione col mouse: la texture
// GLOBALE (multimesh in ambito All, u_globalTexture) li proietta sui tre piani
// (surfaceTextureColor nel fragment), cosi' resta ferma sulla figura girandola.
layout(location = 7) out vec3 v_objPos;
layout(location = 8) out vec3 v_objNormal;
// STEREOGRAFICA, LE CORDE OLTRE IL TETTO (stereoS3): x = 1 se il vertice sta oltre
// il tetto del raggio proiettato, y = la sua distanza dall'origine della
// proiezione. Il fragment ci riconosce i triangoli che attraversano la sfera
// del tetto invece di starci sopra (surface.frag). Zero fuori dalla
// stereografica e nei rami che non la usano.
layout(location = 10) out vec2 v_stereoChord;
// SCENA S3 (sphericalClip). x, LA NEBBIA: la distanza lungo il raggio di luce
// dalla camera al vertice, in raggi di curvatura (da 0 a pi l'immagine
// diretta, da pi a 2 pi l'altra); il fragment ne fa la nebbia (sphericalFog).
// Zero fuori da S3 e nelle viste da fuori. y, LA CARTA ORTOGONALE: dalla
// parte giusta della palla (>= 0) o no; il fragment scarta la meta' di un
// triangolo che passa nell'altra semisfera. 1 altrove.
layout(location = 12) out vec2 v_spherical;
#ifdef SPHERICAL
// Da dentro, il punto di S3 nel riferimento della camera (tutte e quattro le
// componenti): e' affine sul triangolo, la distanza lungo il raggio no. Il
// fragment ne ricava distanza e profondita' esatte (sphericalAlong), e
// v_spherical.y gli dice l'immagine (1 la diretta, 2 l'altra).
layout(location = 14) out vec4 v_sphericalPoint;
#endif
// PANORAMA 360 (panoramaClip, scene R3): la longitudine del vertice in tre
// tagli, x in (-pi, pi] (la cucitura dietro la camera), y in [0, 2 pi) (la
// cucitura davanti) e z in (-pi/2, 3 pi/2] (una cucitura di lato), e w la copia
// che lo disegna (0 la vista, 1 e 2 la stessa spostata di un giro a destra e a
// sinistra). Il fragment ne ricava se il triangolo passa dietro la camera e
// quale copia lo disegna giusto (panoramaWrongCopy, GLWidget::
// panoramaFragmentShaderCode). Zero fuori
// dal Panorama.
layout(location = 13) out vec4 v_panorama;
// Cio' che panoramaClip ha calcolato per l'ultimo punto: chi ne prende la
// posizione lo copia in v_panorama (il wireframe a strisce chiama sceneClip
// anche per l'altro estremo del segmento, che non deve sovrascriverlo).
vec4 g_panorama = vec4(0.0);
#ifdef HAS_WIRE_QUAD
// Posizione del pixel nel riferimento del segmento, in pixel: (distanza di lato
// dall'asse, distanza lungo l'asse da A, lunghezza del segmento, meta' spessore).
// Il fragment ne ricava la copertura con la distanza dal SEGMENTO: estremi
// arrotondati e bordo sfumato, cosi' i segmenti che si incontrano si fondono senza
// spuntoni.
// Sono distanze SULLO SCHERMO: vanno interpolate linearmente in pixel, non con
// la correzione prospettica che la GPU applica ai varying. Con la camera sulla
// superficie i due estremi di un segmento hanno w molto diversi (fino a 1e4
// col taglio al piano della camera), e la correzione prospettica spostava il
// centro della striscia verso il bordo: la linea si assottigliava lungo il
// segmento (meta' spessore in Mobius Racing, scatto 28 della sezione
// image-capture a 1622x880). `noperspective` non esiste in GLSL ES 3.0
// (Android): si scrive invece il valore moltiplicato per w, piu' w a parte
// (v_wireW), e il fragment divide: (sum b_i f_i w_i / w_i) / (sum b_i w_i / w_i)
// = sum b_i f_i, l'interpolazione lineare sullo schermo. Vale anche per i
// vertici nuovi del taglio al piano vicino, interpolati nel clip space.
layout(location = 9) out vec4 v_wireDist;
layout(location = 11) out float v_wireW;
#endif

layout(std140, binding = 0) uniform SceneUBO {
    mat4 u_mvpMatrix;
    mat4 u_mvMatrix;
    mat4 u_mMatrix;
    vec4 u_dummyZero;
    vec4 u_observerPos;
    vec4 u_cameraPos4D;
    vec4 u_mathParams;
    vec4 u_mathParams2;
    vec3 color;
    float alpha;
    vec3 u_col1;
    float u_lightIntensity;
    vec3 u_col2;
    float u_zoom;
    vec2 u_center;
    float u_rotation;
    float u_omega;
    float u_phi;
    float u_psi;
    float u_time;
    int u_projMode;
    int u_lightingMode;
    int u_renderMode;
    int u_isFlat;
    int useTexture;
    int useSpecular;
    float u_min;
    float u_max;
    float v_min;
    float v_max;
    int u_hasExplicitW;
    // Da qui in poi il blocco deve rispecchiare la coda di UboData (glwidget.h):
    // std140 permette di dichiarare solo un PREFISSO del blocco, ma non di
    // saltare campi in mezzo. u_meshIndex sta dopo i limiti x/y/z, quindi questi
    // vanno dichiarati anche se il vertex shader non li usa.
    int u_raySteps;
    float x_min;
    float x_max;
    float y_min;
    float y_max;
    float z_min;
    float z_max;
    // MULTI-MESH: indice della parte in corso di disegno (0 se mesh singola).
    // Permette allo script di distinguere il ramo.
    float u_meshIndex;
    // NON USATO QUI, ma il blocco deve combaciare campo per campo con quello del
    // fragment: Adreno rifiuta il link con "Uniform ubuf type mismatch with other
    // stage" se i due stage dichiarano lo stesso binding con code diverse, e
    // fallivano TUTTE le pipeline (schermo vuoto su Android, desktop ok perche'
    // li' il prefisso std140 e' tollerato). Ultimo campo di UboData: aggiungerlo
    // non sposta nessun offset.
    int u_noImage;
    // NON USATO QUI (la luce di riempimento e' un termine del fragment), ma il
    // blocco deve combaciare campo per campo con quello del fragment: vedi la
    // nota su u_noImage qui sopra. Ultimo campo di UboData.
    float u_fillLight;
    // NON USATA QUI (il guscio e' solo del ray marching), ma il blocco deve
    // combaciare col fragment. Ultimo campo di UboData.
    float u_shellThickness;
    // NON USATA QUI (la scelta del marcher e' solo del ray marching), ma il
    // blocco deve combaciare col fragment.
    float u_marcherMode;
    // Raggio del tubo (sotto-tab Tubes): lo legge il getRawPosition generato
    // per i tubi (GLWidget::createVertexShaderSource).
    float u_tubeRadius;
    // Raggio del bordo (Border Thickness): lo usa solo il ramo HAS_BORDER qui
    // sotto.
    float u_borderRadius;
    // NON USATO QUI (lo legge il fragment per la texture del bordo), ma il
    // blocco deve combaciare campo per campo col fragment.
    int u_isBorder;
    // Direzione di riferimento della sezione del tubo, per parte: la legge il
    // ramo dei tubi (tubeSceneFrame).
    float u_tubeRefX;
    float u_tubeRefY;
    float u_tubeRefZ;
    // Numero di copie (campo Meshes): `meshes` nelle equazioni e negli script.
    float u_meshCount;
    // Sezione trasportata dei tubi: anelli della parte e 1 se anelli e
    // sezione sono in u_tubeFrames (tubeTransportedRing). Ultimi campi di
    // UboData.
    float u_tubeRings;
    float u_tubeFramesOn;
    // Smorzamento della sezione dei tubi: lo legge solo il compute.
    float u_tubeFrameBlend;
    // 1 se u_sharedEdges e' valida in questo frame (borderEdgeShared).
    // Ultimo campo di UboData.
    float u_sharedEdgesOn;
    // Texture globale (multimesh in ambito All): NON USATO QUI (lo legge il
    // fragment), dichiarato per la regola Adreno. Ultimo campo di UboData.
    float u_globalTexture;
    // Wireframe a strisce di triangoli (HAS_WIRE_QUAD, solo nelle catture di
    // immagini): meta' spessore della linea in pixel e dimensione dell'immagine in
    // pixel. NON USATI DAL FRAGMENT (che riceve la distanza dal varying), ma il
    // blocco deve combaciare col vertex campo per campo (regola Adreno, vedi
    // CLAUDE.md). In coda: il blocco cresce di una riga (512 byte).
    float u_wireHalfWidth;
    float u_wireViewW;
    float u_wireViewH;
    // La fascia di una cattura piu' larga della vista: NON USATO QUI (lo legge
    // il ray marching in stereografica), dichiarato per la regola Adreno.
    float u_captureVerticalScale;
    // Dove comincia la marcia del ray marching: NON USATO QUI (lo legge
    // raymarch_template.txt), dichiarato per la regola Adreno.
    float u_rayNear;
    // La luce dell'oggetto (Front/Side): NON USATO QUI (la applica il
    // fragment), dichiarato per la regola Adreno.
    float u_lightStyle;
    // La nebbia della scena S3 (colore, densita'): NON USATO QUI (la applica
    // il fragment, sphericalFog; il vertex passa solo la distanza lungo il
    // raggio, v_spherical), dichiarato per la regola Adreno. Ultimo campo di
    // UboData.
    vec4 u_fog;
} ubuf;

// SCENA S3: v_spherical dell'ultimo sphericalClip (nebbia e lato della carta
// ortogonale; (0, 1) fuori da S3). Ogni ramo che emette un vertice lo copia
// in v_spherical subito dopo il suo clip: le strisce del wireframe ne
// chiedono poi un secondo, per l'altro estremo, che non deve contare. Lo copia
// passSpherical, col punto per la profondita' esatta (v_sphericalPoint).
vec2 g_spherical = vec2(0.0, 1.0);
#ifdef SPHERICAL
vec4 g_sphericalPoint = vec4(0.0, 0.0, 0.0, 1.0);
#endif
void passSpherical() {
    v_spherical = g_spherical;
#ifdef SPHERICAL
    v_sphericalPoint = g_sphericalPoint;
#endif
}

// LA SCENA CURVA: H3 (HYPERBOLIC) o S3 (SPHERICAL). I punti che i due spazi
// fanno allo stesso modo (tubi, bordo, spareggio di profondita') chiedono CURVED.
#if defined(HYPERBOLIC) || defined(SPHERICAL)
#define CURVED
#endif

// POSA NELLA SCENA: dal punto dell'oggetto (sue coordinate, dopo rotazioni 4D e
// proiezione) alla camera. sceneViewPosition e sceneViewNormal danno posizione e
// normale per la luce (v_pos, v_normal), sceneClip la posizione sullo schermo.
// Tutti i rami (superficie, tubi, bordo, wireframe) passano da qui: una sola posa.
#ifdef HYPERBOLIC
// SCENA IN H3 (GLWidget::hyperbolicObjectMatrices). L'isometria che porta il
// centro dell'oggetto nel riferimento della camera e' k * spinta lungo z di R * kp
// (H3::splitAlongZ): u_mMatrix = kp * rotazione e scala dell'oggetto, in raggi di
// curvatura; u_mvMatrix = k nel 3x3 e R in [3][3]; u_mvpMatrix = la sola
// proiezione. Il punto: mappa esponenziale nel centro dell'oggetto (distanza r,
// direzione w), la spinta, k.
// La spinta e' scritta con sinh(R - r) e cosh(R - r): un punto lontano dal centro
// ma vicino alla camera nasce dalla differenza di numeri grandi come e^r, che il
// prodotto diretto della matrice in float perde gia' a 5 raggi; cosi' la
// differenza e' esatta, e resta l'errore della direzione w, 1e-7 * sinh(r)
// (visibile da vicino oltre 8 raggi, hyperbolic-test).
// Sullo schermo la carta di Klein, in cui le geodetiche sono rette: i triangoli
// della mesh sono triangoli geodetici. Nella vista da fuori (ortogonale) il
// riferimento e' quello della palla invece della camera, e la carta e' quella
// di Poincare' (hyperbolicClip). LA LUCE NON PASSA DA UNA CARTA: v_pos e'
// la parte spaziale del punto sull'iperboloide e v_normal la normale (vettore
// tangente unitario, 4 componenti), nel riferimento della camera; il fragment
// ne ricava il coseno col raggio che arriva all'occhio. La carta di Poincare'
// vicino al bordo schiaccia tutto, e in float la normale perdeva ogni cifra
// oltre ~10 raggi (luce a caso: 90 gradi di errore a 12 raggi).
void hyperbolicLocal(vec3 p, out vec3 w, out float r) {
    vec3 v = mat3(ubuf.u_mMatrix) * p;
    r = length(v);
    w = (r > 1.0e-6) ? v / r : vec3(0.0, 0.0, 1.0);
}
// 1 + w.z senza cancellazione quando w punta verso la camera (w.z vicino a -1).
float hyperbolicOnePlusZ(vec3 w) {
    return (w.z < 0.0) ? (w.x * w.x + w.y * w.y) / (1.0 - w.z) : 1.0 + w.z;
}
vec4 hyperbolicPoint(vec3 p) {
    vec3 w;
    float r;
    hyperbolicLocal(p, w, r);
    float R = ubuf.u_mvMatrix[3][3];
    float e = hyperbolicOnePlusZ(w);
    float sr = sinh(r);
    vec4 z = vec4(sr * w.x, sr * w.y, sinh(R - r) + e * cosh(R) * sr, cosh(R - r) + e * sinh(R) * sr);
    return vec4(mat3(ubuf.u_mvMatrix) * z.xyz, z.w);
}
vec3 sceneViewPosition(vec3 p) { return hyperbolicPoint(p).xyz; }
// La normale e' un covettore: la mappa esponenziale allunga di sinh(r)/r le
// direzioni perpendicolari al raggio e lascia quella radiale, quindi la parte
// perpendicolare della normale si accorcia dello stesso fattore. La parte
// radiale (cosh r w, sinh r) passa dalla spinta con la stessa riscrittura del
// punto. La lunghezza viene dalla base ortonormale, senza sottrazioni:
// nr^2 + k^2 |nt|^2. Verificata in float contro le differenze finite.
vec4 sceneViewNormal(vec3 p, vec3 n) {
    vec3 w;
    float r;
    hyperbolicLocal(p, w, r);
    // kp * rotazione * scala uniforme: n trasformata cosi' ha la direzione giusta.
    vec3 nl = mat3(ubuf.u_mMatrix) * n;
    float R = ubuf.u_mvMatrix[3][3];
    float e = hyperbolicOnePlusZ(w);
    float nr = dot(nl, w);
    vec3 nt = nl - nr * w;
    float cr = cosh(r);
    float k = (r > 1.0e-6) ? r / sinh(r) : 1.0;
    vec4 t = nr * vec4(cr * w.x, cr * w.y, e * cosh(R) * cr - cosh(R - r), e * sinh(R) * cr - sinh(R - r))
           + k * vec4(nt.x, nt.y, cosh(R) * nt.z, sinh(R) * nt.z);
    float len = sqrt(max(nr * nr + k * k * dot(nt, nt), 1.0e-24));
    return vec4(mat3(ubuf.u_mvMatrix) * t.xyz, t.w) / len;
}
// Sullo schermo, dal punto dell'iperboloide (x, y, z, w) allo spazio di clip.
// Prospettiva: Klein, la divisione prospettica per w fa (x, y, z) / w; la
// profondita' da hyperbolicPerspectiveClip (common.glsl), la stessa del ray
// marching e del reticolo.
// Ortogonale (u_projMode 0, la vista da fuori, GLWidget::hyperbolicOutsideView):
// il punto e' gia' nel riferimento della palla, centrata nel centro della
// scena (hyperbolicObjectMatrices), e la carta e' quella di Poincare',
// (x, y, z) / (1 + w): la divisione la fa la proiezione ortogonale, che lascia
// w com'e'.
// Il semispazio (u_projMode 2, GLWidget::hyperbolicHalfSpaceView): lo stesso
// riferimento della palla, e la carta (x, 1, z) / (w - y) come punto omogeneo
// (x, 1, z, w - y); w - y > 0 su tutto l'iperboloide, e la proiezione
// (GLWidget::halfSpaceProjection) e' la camera inclinata sul pavimento.
vec4 hyperbolicClip(vec4 P) {
    if (ubuf.u_projMode == 2) return ubuf.u_mvpMatrix * vec4(P.x, 1.0, P.z, P.w - P.y);
    return (ubuf.u_projMode == 0) ? ubuf.u_mvpMatrix * vec4(P.xyz, 1.0 + P.w)
                                  : hyperbolicPerspectiveClip(ubuf.u_mvpMatrix, P);
}
vec4 sceneClip(vec3 p) { return hyperbolicClip(hyperbolicPoint(p)); }
// TUBO IN H3 (tubi, lati e giunti del bordo): lo spessore e' una distanza vera
// in H3, la stessa ovunque (portato dalla carta come il resto dell'oggetto si
// gonfiava di sinh(r)/r lontano dal centro: era una scelta per oggetto, tolta
// dall'utente). Il punto dell'asse va sull'iperboloide
// (Y); direzione e tangente dell'asse ci vanno col differenziale della mappa
// esponenziale (la parte perpendicolare al raggio si allunga di sinh(r)/r),
// nella base ortonormale del punto, dove si raddrizzano (perpendicolare
// all'asse, unitaria) senza sottrazioni di numeri grandi; poi la spinta, come
// la normale. Il punto del tubo e' a distanza rho sulla geodetica:
// cosh(rho) Y + sinh(rho) D, e la normale e' la tangente di quella geodetica,
// sinh(rho) Y + cosh(rho) D, unitaria. Verificata in double (distanza
// dall'asse = rho, scarto 1e-8).
void sceneTubeVertex(vec3 axis, vec3 tangent, vec3 dir, float radius,
                     out vec3 viewPos, out vec4 viewNormal, out vec4 clip) {
    vec3 w;
    float r;
    hyperbolicLocal(axis, w, r);
    float R = ubuf.u_mvMatrix[3][3];
    float e = hyperbolicOnePlusZ(w);
    float cr = cosh(r);
    float s = (r > 1.0e-6) ? sinh(r) / r : 1.0;
    vec3 ld = mat3(ubuf.u_mMatrix) * dir;
    vec3 lt = mat3(ubuf.u_mMatrix) * tangent;
    float ad = dot(ld, w);
    vec3 ud = (ld - ad * w) * s;
    float at = dot(lt, w);
    vec3 ut = (lt - at * w) * s;
    float tt = at * at + dot(ut, ut);
    if (tt > 1.0e-24) {
        float k = (ad * at + dot(ud, ut)) / tt;
        ad -= k * at;
        ud -= k * ut;
    }
    float len = sqrt(max(ad * ad + dot(ud, ud), 1.0e-24));
    ad /= len;
    ud /= len;
    vec4 d = ad * vec4(cr * w.x, cr * w.y, e * cosh(R) * cr - cosh(R - r), e * sinh(R) * cr - sinh(R - r))
           + vec4(ud.x, ud.y, cosh(R) * ud.z, sinh(R) * ud.z);
    d = vec4(mat3(ubuf.u_mvMatrix) * d.xyz, d.w);
    vec4 y = hyperbolicPoint(axis);
    float rho = radius * length(mat3(ubuf.u_mMatrix)[0]);   // in raggi: la scala dell'oggetto
    vec4 p = cosh(rho) * y + sinh(rho) * d;
    viewPos = p.xyz;
    viewNormal = sinh(rho) * y + cosh(rho) * d;
    clip = hyperbolicClip(p);
}
#elif defined(SPHERICAL)
// SCENA IN S3 (GLWidget::sphericalObjectMatrices). u_mMatrix = rotazione e
// scala dell'oggetto, in raggi di curvatura; u_mvMatrix = l'isometria
// (ortogonale 4x4) che porta il centro dell'oggetto nel riferimento di chi
// guarda; u_mvpMatrix = la sola proiezione. Il punto: mappa esponenziale nel
// centro dell'oggetto (distanza r, direzione w), poi l'isometria. In S3 le
// coordinate non superano 1: niente scomposizione come in H3, il prodotto in
// float basta.
// LA DOPPIA IMMAGINE: la luce di un punto p arriva alla camera nei due versi
// del cerchio massimo, dalla direzione di p.xyz a distanza d e da quella
// opposta a 2 pi - d (sphericalspace.h). Ogni draw ha due istanze
// (GLWidget::objectImageCount): l'istanza 1 disegna -p con la vista cambiata
// di segno (-I e' un'isometria di S3: in 4D ha determinante 1), e la sua
// profondita' parte da pi (sphericalClip). Punti e normali passano dalla
// stessa matrice: la luce del fragment vede da li' l'altro lato
// dell'oggetto, come deve.
// Sullo schermo la carta gnomonica (xyz / w: i cerchi massimi sono rette, i
// triangoli della mesh restano geodetici), scritta come la sola direzione di
// xyz, che vale anche oltre l'equatore (w < 0).
// LE TRE VISTE DI S3, il tasto Projection (decisioni dell'utente, 2026-11-30
// e 2026-12-01). Perspective (u_projMode 1): da dentro, con le due immagini.
// Stereographic (2): da fuori, la proiezione stereografica dall'antipodo del
// centro della scena, xyz / (1 + w), un'immagine sola. Orthogonal (0): da
// fuori, la carta ortogonale: le due semisfere, w >= 0 (attorno al centro
// della scena) e w <= 0, proiettate sulla palla unitaria (xyz) e affiancate,
// a sinistra e a destra (S3_CHART_BALL_CENTRE). Le due istanze di ogni draw
// sono li' le due palle; il fragment scarta la meta' di un triangolo che
// passa nell'altra semisfera (v_spherical.y). Il ray marching in S3 non c'e'.
// LA PALLA DI DESTRA E' SPECCHIATA lungo x (decisione dell'utente,
// 2026-12-02), come il disco sud di un atlante visto da sotto: i due bordi
// che si guardano sono lo stesso punto dell'equatore (x = 1), e un oggetto
// trascinato da una palla all'altra passa li' senza salti
// (GLWidget::dragObjectOnScreen). Lo specchio raddrizza l'orientazione: la
// sola proiezione xyz della semisfera w <= 0 la rovescia (e' quella di
// w >= 0 dopo la riflessione w -> -w). Cosi' in tutte e due le palle gli
// oggetti hanno la loro mano, e il verso dei triangoli dice il davanti e il
// dietro come altrove: le due passate dei trasparenti vanno da se'.
float sphericalImage() {
#ifdef HAS_WIRE_QUAD
    // Le strisce del wireframe delle catture usano le istanze per i segmenti:
    // l'immagine (o la palla) la porta il segmento, nella z dei suoi estremi
    // (GLWidget::prepareWireQuads).
    return wireA.z;
#else
    return float(gl_InstanceIndex & 1);
#endif
}
bool sphericalInside() { return ubuf.u_projMode == 1; }
bool sphericalChart() { return ubuf.u_projMode == 0; }
// Il centro delle due palle della carta ortogonale, a sinistra e a destra del
// centro della vista: GLWidget::kS3ChartBallCentre, che il segnaposto riceve
// da createVertexShaderSource.
const float S3_CHART_BALL_CENTRE = %S3_CHART_BALL_CENTRE%;
// Il punto xyz della semisfera nella sua palla: a sinistra com'e', a destra
// specchiato (x cambia segno) attorno al centro della palla.
vec3 sphericalChartPoint(vec3 x) {
    return (sphericalImage() > 0.5) ? vec3(S3_CHART_BALL_CENTRE - x.x, x.yz)
                                    : vec3(x.x - S3_CHART_BALL_CENTRE, x.yz);
}
// Un vettore (la normale) nella palla: a destra specchiato come i punti.
vec3 sphericalChartVector(vec3 v) { return (sphericalImage() > 0.5) ? vec3(-v.x, v.yz) : v; }
mat4 sphericalView() {
    return (sphericalInside() && sphericalImage() > 0.5) ? -ubuf.u_mvMatrix : ubuf.u_mvMatrix;
}
void sphericalLocal(vec3 p, out vec3 w, out float r) {
    vec3 v = mat3(ubuf.u_mMatrix) * p;
    r = length(v);
    w = (r > 1.0e-6) ? v / r : vec3(0.0, 0.0, 1.0);
}
#ifdef S3_NATIVE
// UNA SUPERFICIE DI S3 (GLWidget::sphericalNativeObject: cartella S3 della
// Library, il vec4 della formula sulla 3-sfera). Il punto e' gia' di S3: la
// sua direzione da (0,0,0,0) dice dove, la lunghezza non conta (nel preset da
// solo e' lo zoom). Non va portato in S3 dalla mappa esponenziale, che lo
// sposterebbe una seconda volta. Lo si scrive invece nella carta logaritmica
// dell'oggetto (il vettore dal suo centro (0,0,0,1), lungo r = la distanza),
// diviso per la scala di u_mMatrix: sphericalLocal ne rifa' esattamente r e la
// direzione, ruotata dalla rotazione dell'oggetto (un'isometria che tiene
// fermo il centro), e sphericalPoint rida' il punto di partenza, esatto, per
// ogni via della mesh (superficie, normale, bordo, tubi, wireframe). La Scale
// quindi non cambia la grandezza: in S3 non e' un'isometria. Le rotazioni 4D
// (rotate4D) vengono prima: sono isometrie di S3. Limite della carta:
// nell'antipodo del centro (r = pi) la direzione non e' definita, e li' le
// differenze finite della normale saltano (il toro di Clifford sta fra pi/4
// e 3 pi/4).
vec3 sphericalNativeChart(vec4 p) {
    float len = length(p);
    if (len < 1.0e-12) return vec3(0.0);
    vec4 q = p / len;
    float sxyz = length(q.xyz);
    float r = atan(sxyz, q.w);
    vec3 dir = (sxyz > 1.0e-9) ? q.xyz / sxyz : vec3(0.0, 0.0, 1.0);
    float scale = max(length(vec3(ubuf.u_mMatrix[0])), 1.0e-6);
    return dir * (r / scale);
}
#endif
vec4 sphericalPoint(vec3 p) {
    vec3 w;
    float r;
    sphericalLocal(p, w, r);
    return sphericalView() * vec4(sin(r) * w, cos(r));
}
// PUNTO E NORMALE PER LA LUCE (v_pos, v_normal). Da dentro il punto di S3 e
// la sua normale: il fragment ne fa il coseno col raggio verso la camera.
// LE VISTE DA FUORI: la luce e' euclidea sul modello, come in H3, ma qui la
// carta la fa il vertex shader (dalla sola parte xyz il fragment non sa il
// segno di w): v_pos e' il punto della carta, v_normal la normale del
// modello, perpendicolare alle tangenti portate nella carta (spherical-test).
// Stereografica, conforme: N.xyz - P.xyz N.w / (1 + P.w). Carta ortogonale,
// non conforme: N.w P.xyz - P.w N.xyz (le tangenti T hanno <P,T> = <N,T> = 0,
// e la loro parte xyz e' perpendicolare a questa combinazione).
vec3 sphericalViewPositionOf(vec4 P) {
    if (sphericalInside()) return P.xyz;
    if (sphericalChart()) return sphericalChartPoint(P.xyz);
    return P.xyz / (1.0 + P.w);
}
vec4 sphericalViewNormalOf(vec4 P, vec4 N) {
    if (sphericalInside()) return N;
    if (sphericalChart()) return vec4(sphericalChartVector(N.w * P.xyz - P.w * N.xyz), 0.0);
    return vec4(N.xyz - P.xyz * (N.w / (1.0 + P.w)), 0.0);
}
vec3 sceneViewPosition(vec3 p) { return sphericalViewPositionOf(sphericalPoint(p)); }
// La normale e' un covettore: la mappa esponenziale accorcia di sin(r)/r le
// direzioni perpendicolari al raggio e lascia quella radiale, quindi la parte
// perpendicolare della normale si allunga di r / sin(r) (in H3 r / sinh r).
// La parte radiale va sulla tangente del raggio, (cos r w, -sin r).
// Verificata contro le differenze finite (spherical-test).
vec4 sceneViewNormal(vec3 p, vec3 n) {
    vec3 w;
    float r;
    sphericalLocal(p, w, r);
    vec3 nl = mat3(ubuf.u_mMatrix) * n;
    float nr = dot(nl, w);
    vec3 nt = nl - nr * w;
    float sr = sin(r);
    // Oltre pi l'oggetto girerebbe attorno a S3 (MainWindow ne limita la
    // grandezza): il fattore resta finito.
    float k = (r > 1.0e-6) ? r / max(sr, 1.0e-4) : 1.0;
    vec4 t = nr * vec4(cos(r) * w, -sr) + k * vec4(nt, 0.0);
    float len = sqrt(max(nr * nr + k * k * dot(nt, nt), 1.0e-24));
    mat4 V = sphericalView();
    return sphericalViewNormalOf(V * vec4(sr * w, cos(r)), V * (t / len));
}
// Sullo schermo, dal punto di S3 (x, y, z, w) nel riferimento di chi guarda
// allo spazio di clip. Prospettiva: x e y dalla direzione (la divisione per -z
// della proiezione); la profondita' e' la distanza lungo il raggio, da 0 a pi
// per l'immagine diretta e da pi a 2 pi per l'altra, e la scrive il fragment
// (sphericalAlong): qui lo z fa solo il taglio al piano della camera.
// Da fuori la camera euclidea ortogonale guarda il modello: la stereografica
// (la divisione la fa la proiezione ortogonale, che lascia w com'e'), o la
// palla della carta ortogonale di questa istanza, col lato per il fragment.
vec4 sphericalClip(vec4 P) {
#ifdef VOLUME_MAP
    // LA MAPPA DELL'INTERNO (glwidget_volume.cpp, kMeshMap): non la vista, il punto
    // nelle coordinate dell'oggetto, ciascuna portata in (-1, 1): x e y sullo
    // schermo, z nella lista del pixel. Si disegna la sola istanza 0.
    vec4 local = transpose(ubuf.u_mvMatrix) * P;
    float len = length(local.xyz);
    vec3 m = len > 1.0e-12 ? inverse(mat3(ubuf.u_mMatrix)) * (local.xyz * (atan(len, local.w) / len)) : vec3(0.0);
    m /= 1.0 + abs(m);
    g_spherical = vec2(m.z, 1.0);
    return vec4(m.xy, 0.5, 1.0);
#endif
    g_spherical = vec2(0.0, 1.0);
    if (sphericalChart()) {
        g_spherical.y = (sphericalImage() > 0.5) ? -P.w : P.w;
        return ubuf.u_mvpMatrix * vec4(sphericalChartPoint(P.xyz), 1.0);
    }
    if (!sphericalInside()) return ubuf.u_mvpMatrix * vec4(P.xyz, 1.0 + P.w);
    vec4 clip = ubuf.u_mvpMatrix * vec4(P.xyz, 1.0);
    float along = atan(length(P.xyz), P.w) + 3.14159265 * sphericalImage();
    g_spherical = vec2(along, 1.0 + sphericalImage());
    g_sphericalPoint = P;
    // LO Z QUI SERVE SOLO AL TAGLIO (2026-12-27): la profondita' la scrive il
    // fragment (v_sphericalPoint). Resta un piano vicino a 2e-5 raggi dalla
    // camera, affine sul triangolo. Con la distanza nello z un triangolo che
    // passa di fianco alla camera, un vertice davanti e uno piu' lontano dietro,
    // si tagliava molto prima del piano della camera: la parete accanto spariva
    // e si vedeva fuori (scena dell'utente Hyperspherical Maze).
    clip.z = 0.5 * (clip.w - 2.0e-5);
    return clip;
}
vec4 sceneClip(vec3 p) { return sphericalClip(sphericalPoint(p)); }
// TUBO IN S3 (tubi, lati e giunti del bordo): come in H3, lo spessore e' una
// distanza vera dello spazio. Il punto dell'asse va su S3 (Y); direzione e
// tangente dell'asse col differenziale della mappa esponenziale (la parte
// perpendicolare al raggio si accorcia di sin(r)/r), nella base ortonormale
// del punto, dove si raddrizzano (perpendicolare all'asse, unitaria); poi
// l'isometria. Il punto del tubo e' a distanza rho sul cerchio massimo:
// cos(rho) Y + sin(rho) D, e la normale e' la sua tangente,
// -sin(rho) Y + cos(rho) D. Verificata in double (spherical-test).
void sceneTubeVertex(vec3 axis, vec3 tangent, vec3 dir, float radius,
                     out vec3 viewPos, out vec4 viewNormal, out vec4 clip) {
    vec3 w;
    float r;
    sphericalLocal(axis, w, r);
    float cr = cos(r);
    float sr = sin(r);
    float s = (r > 1.0e-6) ? sr / r : 1.0;
    vec3 ld = mat3(ubuf.u_mMatrix) * dir;
    vec3 lt = mat3(ubuf.u_mMatrix) * tangent;
    float ad = dot(ld, w);
    vec3 ud = (ld - ad * w) * s;
    float at = dot(lt, w);
    vec3 ut = (lt - at * w) * s;
    float tt = at * at + dot(ut, ut);
    if (tt > 1.0e-24) {
        float k = (ad * at + dot(ud, ut)) / tt;
        ad -= k * at;
        ud -= k * ut;
    }
    float len = sqrt(max(ad * ad + dot(ud, ud), 1.0e-24));
    ad /= len;
    ud /= len;
    mat4 V = sphericalView();
    vec4 d = V * (ad * vec4(cr * w, -sr) + vec4(ud, 0.0));
    vec4 y = V * vec4(sr * w, cr);
    float rho = radius * length(mat3(ubuf.u_mMatrix)[0]);   // in raggi: la scala dell'oggetto
    vec4 p = cos(rho) * y + sin(rho) * d;
    vec4 n = -sin(rho) * y + cos(rho) * d;
    clip = sphericalClip(p);
    viewPos = sphericalViewPositionOf(p);
    viewNormal = sphericalViewNormalOf(p, n);
}
#else
vec3 sceneViewPosition(vec3 p) { return vec3(ubuf.u_mvMatrix * vec4(p, 1.0)); }
vec4 sceneViewNormal(vec3 p, vec3 n) { return ubuf.u_mvMatrix * vec4(n, 0.0); }
// PANORAMA 360 NELLE SCENE R3 (u_projMode 3, GLWidget::panoramaView; decisione
// dell'utente del 2026-12-09): il punto va dove lo mette la sua direzione vista
// dalla camera, longitudine sulla larghezza e latitudine in altezza, con la
// finestra e la profondita' degli altri (GLWidget::panoramaShaderCode: la
// proiezione fittizia porta i radianti per unita' NDC sulla diagonale e lo
// spostamento di una cattura nella colonna 2, come in prospettiva). w = 1: la
// mappa non e' proiettiva, e i varying si interpolano lineari sullo schermo.
// Un punto piu' vicino del near ha la profondita' sotto lo zero e la GPU lo
// taglia, come il piano vicino in prospettiva.
// LA CUCITURA DIETRO LA CAMERA. Un triangolo che la attraversa ha vertici a
// longitudine vicina a +pi e a -pi: nella vista andrebbe da un bordo all'altro.
// Ogni mesh si disegna in TRE COPIE (GLWidget::objectImageCount, istanze come
// le due immagini di S3): la 0 con la longitudine in (-pi, pi], la 1 e la 2
// con quella in [0, 2 pi) spostata di un giro, una al bordo destro e una al
// sinistro, dove quei triangoli sono interi. Quale copia tiene quale
// triangolo lo decide il fragment (panoramaWrongCopy, GLWidget::
// panoramaFragmentShaderCode).
// AI POLI (sopra e sotto la camera) un triangolo attorno al polo non e' un
// triangolo nella vista: si disegna storto, ma su pochissimo angolo.
float panoramaCopy() {
#ifdef HAS_WIRE_QUAD
    // Il wireframe delle catture usa le istanze per i segmenti: la copia la
    // porta il segmento, nella z dei suoi estremi (GLWidget::prepareWireQuads).
    return wireA.z;
#else
    return float(gl_InstanceIndex);
#endif
}
vec4 panoramaClip(vec3 p) {
    // La mappa e' quella del reticolo (GLWidget::panoramaShaderCode,
    // panoramaEyeClip), dal punto nel riferimento dell'occhio; la proiezione
    // fittizia e' u_mvpMatrix per l'inversa della ModelView.
    return panoramaEyeClip(vec3(ubuf.u_mvMatrix * vec4(p, 1.0)), ubuf.u_mvpMatrix * inverse(ubuf.u_mvMatrix),
                           panoramaCopy(), g_panorama);
}
vec4 sceneClip(vec3 p) {
    if (ubuf.u_projMode == 3) return panoramaClip(p);
    return ubuf.u_mvpMatrix * vec4(p, 1.0);
}
#endif
#ifdef CURVED
// SPAREGGIO DI PROFONDITA' 4D NELLA SCENA CURVA, H3 e S3 (main, wireframe,
// tubi, bordo: lo stesso ovunque, come in euclideo). In euclideo sposta la profondita' di una quota
// fissa, 0.0005 * w4. In H3 il far plane e' il cielo (Klein): andando lontano la
// profondita' si schiaccia verso il fondo, e quella quota fissa valeva 0.65
// raggi a 2 raggi dalla camera, 37 a 4. Le parti con w4 < 0 finivano dietro a
// cio' che stava in mezzo e, gia' prima del centro di un oggetto alla distanza
// d'avvio, oltre il far plane: le curve 4D (Brieskorn-Pham, Calabi-Yau)
// troncate in prospettiva. Qui la quota e' una frazione dello spazio che resta
// fino al fondo (w - z, uguale per le due convenzioni dello spazio di clip):
// non lo puo' superare. In distanza iperbolica valeva ~1/4000 di raggio a ogni
// distanza con la profondita' di Klein; con quella di
// hyperbolicPerspectiveClip (common.glsl) vale ~d / 2000 a distanza d (0.002
// raggi a 4). In S3 vale lo stesso (la profondita' di sphericalClip); i suoi
// oggetti non hanno P (w4 = 0), e allora non sposta niente.
vec4 curvedDepthTieBreak(vec4 clip, float w4) {
#ifdef S3_NATIVE
    w4 = 0.0;   // la w di una superficie di S3 e' una coordinata dello spazio, non la quarta di R4
#endif
    clip.z -= clamp(w4, -1.0, 1.0) * 0.0005 * (clip.w - clip.z);
    return clip;
}
#endif
// sceneTubeVertex (solo H3 e S3, CURVED): il punto del tubo (o della sfera, con la tangente
// nulla) attorno al punto `axis` dell'asse, nella direzione `dir`
// perpendicolare all'asse (tangente `tangent`), a distanza `radius` in unita'
// dell'oggetto. Lo usano i tubi (emitTubeVertex), il bordo e i suoi giunti.
// In 3D e 4D quei rami restano il codice di sempre (axis + radius * dir): anche
// un'espressione equivalente spostata in una funzione cambiava qualche pixel
// del bordo (rete del 2026-11-03: Dini's Spiral e quattro bordi), e la
// modalita' Superficie deve restare identica.

float sq(float x) { return x*x; }

// NB: safePow(base, expo) — pow() sicura per basi negative — è definita e iniettata
// da GLWidget (createVertexShaderSource) PRIMA di questo template, ed è quella che il
// traduttore usa al posto di pow(. Qui non va ridefinita.

// Bonifica NaN/Inf da una posizione calcolata: equazioni numericamente delicate
// (sqrt/acos/pow con argomenti al limite, es. il preset "Fresnel") possono uscire
// dal dominio valido su GPU con precisione diversa (tipico Android Mali/Adreno vs
// desktop/Metal) e produrre NaN/Inf -> i vertici schizzano all'infinito e la mesh
// "esplode" in triangoli. Sostituiamo i componenti non finiti con 0, così un vertice
// degenere collassa in un punto finito invece di sparare via.
// NB: usiamo il test `!(abs <= 1e6)` invece di isnan()/isinf(): è FALSO per ogni
// confronto con NaN (quindi !false=true -> scartato) e cattura anche Inf/valori
// enormi, restando affidabile anche sui driver Android con fast-math che ignorano
// isnan()/isinf().
vec4 sanitizePos(vec4 p) {
    bvec4 ok = lessThanEqual(abs(p), vec4(1.0e6));
    return mix(vec4(0.0), p, vec4(ok));
}

// --- MATRICI DI ROTAZIONE 4D ---
vec4 rotateXW(vec4 p, float t) {
    float c = cos(t); float s = sin(t);
    return vec4(p.x*c + p.w*s, p.y, p.z, -p.x*s + p.w*c);
}
vec4 rotateYW(vec4 p, float t) {
    float c = cos(t); float s = sin(t);
    return vec4(p.x, p.y*c + p.w*s, p.z, -p.y*s + p.w*c);
}
vec4 rotateZW(vec4 p, float t) {
    float c = cos(t); float s = sin(t);
    return vec4(p.x, p.y, p.z*c + p.w*s, -p.z*s + p.w*c);
}

// --- STEREOGRAFICA SU IPERSFERA (S^3) ---
// Unica implementazione: la usano sia project4D() (normali e derivate) sia il
// calcolo della posizione finale in main(). Erano due copie identiche della
// stessa formula, e una divergenza fra loro sfalserebbe le normali rispetto
// alla geometria.
//
// Il raggio proiettato e' sqrt((1+w)/(1-w)) e deve CRESCERE all'infinito verso
// l'antipode della camera. Il clamp storico agiva sul denominatore
// (denom < 0.05 -> 0.05), quindi oltre w = 0.95 (18.2 gradi dall'antipode) il
// raggio DECRESCEVA fino a 0: la calotta antipodale veniva ripiegata verso la
// camera con le facce invertite, e il punto di fuga dei tunnel restava
// scoperto (buco tondo sullo sfondo volando dentro una superficie che
// circonda l'antipode). Qui il clamp e' MONOTONO e agisce sul risultato:
// sotto w = 0.95 la formula e' algebricamente identica a quella storica,
// quindi nessuna figura cambia aspetto; cambia solo cio' che prima era
// ripiegato.
//
// Il tetto 12 non e' arbitrario: il far plane vale 25 * distanza della camera
// (glwidget.cpp), e fra i preset in stereografica la camera piu' vicina e'
// quella di Clifford Torus a 0.5, cioe' far plane 12.5. Con 12 nessun preset
// della libreria puo' vedere la calotta antipodale sparire oltre il far plane,
// che sarebbe l'unica regressione possibile rispetto al vecchio clamp (il
// quale, ripiegando, teneva tutto entro 6.24 e quindi non tagliava mai).
//
// LE CORDE OLTRE IL TETTO. Oltre il tetto ogni punto finisce sulla sfera di
// raggio 12 r nella direzione di xyz, e vicino al polo quella direzione cambia
// di molto per spostamenti minimi: due vertici vicini sulla superficie possono
// finire in direzioni lontanissime, e il triangolo fra loro diventa una corda
// piatta che attraversa la sfera (Clifford Tori Labirinth, omega 0.5: lastre
// piatte in alto a sinistra, quando un vertice del 16-cell passa sul polo).
// Il fragment le scarta (v_stereoChord): restano le calotte che stanno sulla
// sfera, come il fondo di un tunnel attorno al polo.
vec3 stereoS3(vec4 p) {
    float r = length(p);
    if (r < 0.0001) return vec3(0.0);

    vec4 pNorm = p / r;
    float sxy = length(pNorm.xyz);
    // L'arrotondamento puo' portare pNorm.w appena sotto -1 (un vertice con xyz = 0,
    // dalla parte della camera): senza il max la radice sarebbe NaN e il min lo
    // manderebbe al tetto, un ago lungo 12 r invece del centro.
    float rad = min(sqrt(max(1.0 + pNorm.w, 0.0) / max(1.0 - pNorm.w, 1.0e-6)), 12.0);
    vec3 dir = (sxy > 1.0e-6) ? pNorm.xyz / sxy : vec3(0.0, 0.0, 1.0);

    return dir * (r * rad);
}

// 1 se stereoS3 ha fermato il raggio di p al tetto (stessa soglia: raggio vero
// sopra 12, cioe' (1 + w) / (1 - w) sopra 144), 0 altrimenti.
float stereoBeyondCap(vec4 p) {
    float r = length(p);
    if (r < 0.0001) return 0.0;
    float w = p.w / r;
    return ((1.0 + w) / max(1.0 - w, 1.0e-6) > 144.0) ? 1.0 : 0.0;
}

// --- PROIEZIONE 4D -> 3D CON OSSERVATORE ---
vec3 project4D(vec4 p) {
#ifdef S3_NATIVE
    return sphericalNativeChart(p);
#endif
    if (ubuf.u_projMode == 0) {
        return p.xyz;
    }
    else if (ubuf.u_projMode == 2) {
        return stereoS3(p);
    }

    vec4 obs = ubuf.u_observerPos;
    float denom = obs.w - p.w;
    if (abs(denom) < 0.0001) {
        return p.xyz * 10.0;
    }

    float wFactor = obs.w / denom;
    float x = (p.x - obs.x) * wFactor + obs.x;
    float y = (p.y - obs.y) * wFactor + obs.y;
    float z = (p.z - obs.z) * wFactor + obs.z;
    return vec3(x, y, z);
}

// --- FUNZIONE UTENTE ---
vec4 getRawPosition(float u, float v, float w) {
#ifdef CUSTOM_MESH
    // SE SIAMO IN MODALITÀ GEODESIC FLOW, PRENDIAMO IL VERTICE DIRETTAMENTE DAL BUFFER
    return vertex;
#else
    // ALTRIMENTI FACCIAMO I CALCOLI CLASSICI
    float A = ubuf.u_mathParams.x;
    float B = ubuf.u_mathParams.y;
    float C = ubuf.u_mathParams.z;
    float D = ubuf.u_mathParams2.x;
    float E = ubuf.u_mathParams2.y;
    float F = ubuf.u_mathParams2.z;
    float s = ubuf.u_mathParams.w;
    float t = ubuf.u_time;
    // Multi-mesh dal campo Meshes: quale copia (0..meshes-1) e quante.
    float mesh = ubuf.u_meshIndex;
    float meshes = ubuf.u_meshCount;

    float x = %X_EQ%;
    float y = %Y_EQ%;
    float z = %Z_EQ%;
    float p = %W_EQ%;
    return sanitizePos(vec4(x, y, z, p));
#endif
}

// --- FUNZIONE INIETTATA DA C++ ---
float getExplicitVal(float a, float b) {
    // Qui il C++ inietterà: "float u=a; float v=b; return (sin(u)*cos(v));" o simile
    %EXPLICIT_BODY%
}

vec4 getRawPositionAuto(float r1, float r2) {
    // 0=W(u,v), 1=U(v,w), 2=V(u,w)
    int mode = %CONSTRAINT_MODE%;

    float u, v, w;

    if (mode == 1) { // Constraint U
        v = r1;
        w = r2;
        u = getExplicitVal(v, w); // Calcola U
    }
    else if (mode == 2) { // Constraint V
        u = r1;
        w = r2;
        v = getExplicitVal(u, w); // Calcola V
    }
    else { // Constraint W (Default)
            u = r1;
            v = r2;
            // Se c'è un'equazione esplicita W, la calcola, altrimenti 0
            w = (ubuf.u_hasExplicitW != 0) ? getExplicitVal(u, v) : 0.0;
        }

    return getRawPosition(u, v, w);
}

// Le rotazioni 4D dell'oggetto. Unica implementazione: la usano i punti della
// superficie e, nei tubi, la direzione che orienta la sezione. Poi la P(t)
// del path dell'oggetto (u_dummyZero.w): lo sposta lungo la quarta coordinata
// dopo le rotazioni, come la posizione 3D dopo la proiezione, cosi' non lo
// fanno orbitare. Le differenze fra punti (tangenti, direzione della sezione)
// non cambiano; cambia la loro proiezione. Solo con HAS_OBJECT_P (un oggetto
// con la P(t)): anche sommando 0, o dietro un if, il calcolo compilato
// cambiava di un soffio, e il test delle immagini trovava 87 preset diversi.
vec4 rotate4D(vec4 p) {
    if (ubuf.u_omega != 0.0) p = rotateXW(p, ubuf.u_omega);
    if (ubuf.u_phi   != 0.0) p = rotateYW(p, ubuf.u_phi);
    if (ubuf.u_psi   != 0.0) p = rotateZW(p, ubuf.u_psi);
#ifdef HAS_OBJECT_P
    p.w += ubuf.u_dummyZero.w;
#endif
    return p;
}

// Funzione completa (Solo Object Rotation)
vec4 getRotatedPoint4D(float u, float v) {
    return rotate4D(getRawPositionAuto(u, v));
}

// Estrae i due vettori ortonormali che formano il piano tangente in 4D
void getTangentPlane(float u, float v, out vec4 Tu, out vec4 Tv) {
    float eps = 0.0005;
    vec4 Tu_raw = getRotatedPoint4D(u + eps, v) - getRotatedPoint4D(u - eps, v);
    vec4 Tv_raw = getRotatedPoint4D(u, v + eps) - getRotatedPoint4D(u, v - eps);

    float lenU = length(Tu_raw);
    float lenV = length(Tv_raw);

    // FIX UNIVERSALE: Limite matematico (Soglia molto stretta, agisce solo sul vertice esatto)
    if (lenU < 1.0e-6 || lenV < 1.0e-6) {
        float tiny = 0.001;

        // Esploriamo la pendenza spostandoci microscopicamente su V (preserva la simmetria)
        Tu_raw = getRotatedPoint4D(u + eps, v + tiny) - getRotatedPoint4D(u - eps, v + tiny);
        Tv_raw = getRotatedPoint4D(u, v + tiny + eps) - getRotatedPoint4D(u, v + tiny - eps);

        lenU = length(Tu_raw);
        lenV = length(Tv_raw);

        // Fallback estremo sull'altro asse se la singolarità era invertita
        if (lenU < 1.0e-6 || lenV < 1.0e-6) {
            Tu_raw = getRotatedPoint4D(u + tiny + eps, v) - getRotatedPoint4D(u + tiny - eps, v);
            Tv_raw = getRotatedPoint4D(u + tiny, v + eps) - getRotatedPoint4D(u + tiny, v - eps);
            lenU = length(Tu_raw);
        }
    }

    Tu = (lenU > 1.0e-8) ? Tu_raw / lenU : vec4(1.0, 0.0, 0.0, 0.0);

    vec4 Tv_ortho = Tv_raw - Tu * dot(Tv_raw, Tu);
    float lenV_ortho = length(Tv_ortho);
    Tv = (lenV_ortho > 1.0e-8) ? Tv_ortho / lenV_ortho : vec4(0.0, 1.0, 0.0, 0.0);
}

vec4 calculate4DNormal_Slice(float u, float v) {
    float eps = 0.0005;
    vec4 P = getRotatedPoint4D(u, v);

    vec4 dPu = getRotatedPoint4D(u + eps, v) - getRotatedPoint4D(u - eps, v);
    vec4 dPv = getRotatedPoint4D(u, v + eps) - getRotatedPoint4D(u, v - eps);

    float lenU = length(dPu);
    float lenV = length(dPv);

    if (lenU < 1.0e-6 || lenV < 1.0e-6) {
        float tiny = 0.001;
        dPu = getRotatedPoint4D(u + eps, v + tiny) - getRotatedPoint4D(u - eps, v + tiny);
        dPv = getRotatedPoint4D(u, v + tiny + eps) - getRotatedPoint4D(u, v + tiny - eps);

        if (length(dPu) < 1.0e-6 || length(dPv) < 1.0e-6) {
            dPu = getRotatedPoint4D(u + tiny + eps, v) - getRotatedPoint4D(u + tiny - eps, v);
            dPv = getRotatedPoint4D(u + tiny, v + eps) - getRotatedPoint4D(u + tiny, v - eps);
        }
    }

    vec3 dU = length(dPu.xyz) > 1.0e-8 ? normalize(dPu.xyz) : vec3(1.0, 0.0, 0.0);
    vec3 dV = length(dPv.xyz) > 1.0e-8 ? normalize(dPv.xyz) : vec3(0.0, 1.0, 0.0);

    vec3 raw_N = cross(dU, dV);
    vec3 N_visual;
    if (dot(raw_N, raw_N) < 1.0e-8) {
        N_visual = vec3(0.0, 0.0, 1.0);
    } else {
        N_visual = normalize(raw_N);
    }

    float sliceFactor = 0.0;

    if (ubuf.u_hasExplicitW != 0) {
        // CASO 1: Volume esplicito (usa la casella w=h(u,v))
        float w_base = getExplicitVal(u, v);
        vec4 P_w = getRawPosition(u, v, w_base + eps);

        if (ubuf.u_omega != 0.0) P_w = rotateXW(P_w, ubuf.u_omega);
        if (ubuf.u_phi   != 0.0) P_w = rotateYW(P_w, ubuf.u_phi);
        if (ubuf.u_psi   != 0.0) P_w = rotateZW(P_w, ubuf.u_psi);

        vec4 dPw = P_w - P;
        vec3 dW = normalize(dPw.xyz);
        sliceFactor = dot(N_visual, dW);
    } else {
            // CASO 2: Superficie 4D pura
            float wTilt = length(vec2(dPu.w, dPv.w));
            float totalLength = length(dPu) + length(dPv) + 0.0001;

            sliceFactor = wTilt / totalLength;
            sliceFactor = smoothstep(0.0, 0.4, sliceFactor);
        }

    return vec4(N_visual, abs(sliceFactor));
}

vec3 calculateFinalNormal(float u, float v) {
    float eps = 0.001;
    vec3 pU_plus  = project4D(getRotatedPoint4D(u + eps, v));
    vec3 pU_minus = project4D(getRotatedPoint4D(u - eps, v));
    // ---> FIX: Moltiplichiamo per 500 per evitare l'underflow nel cross product!
    vec3 tangentU = (pU_plus - pU_minus) * 500.0;

    vec3 pV_plus  = project4D(getRotatedPoint4D(u, v + eps));
    vec3 pV_minus = project4D(getRotatedPoint4D(u, v - eps));
    vec3 tangentV = (pV_plus - pV_minus) * 500.0;

    vec3 N = cross(tangentU, tangentV);

    // Se la normale collassa (siamo sul polo / singolarità): la si prende da
    // un punto vicino, DENTRO il dominio. Oltre il bordo la parametrizzazione
    // puo' capovolgersi (la sfera oltre v = pi/2 e' la sfera percorsa al
    // contrario) e la normale usciva rovesciata: la luce e' a due facce e non
    // se ne accorgeva, ma interpolata con quelle giuste dei vertici accanto
    // passava per zero, e attorno al polo si vedeva un anello scuro (visibile
    // in H3 su una sfera a 100 passi, 2026-11-15). Prima si provava +u, -u,
    // +v, -v senza guardare il dominio. Stesse differenze centrali del caso
    // regolare, cosi' l'orientamento e' quello dei vicini.
    if (dot(N, N) < 1.0e-8) {
        float off = 0.05;
        float du = (u + off <= ubuf.u_max) ? off : -off;   // verso l'interno del dominio
        float dv = (v + off <= ubuf.v_max) ? off : -off;
        vec2 tries[4] = vec2[4](vec2(0.0, dv), vec2(du, 0.0), vec2(du, dv), vec2(0.0, -dv));
        for (int k = 0; k < 4 && dot(N, N) < 1.0e-8; ++k) {
            float uu = u + tries[k].x;
            float vv = v + tries[k].y;
            vec3 tU = (project4D(getRotatedPoint4D(uu + eps, vv)) - project4D(getRotatedPoint4D(uu - eps, vv))) * 500.0;
            vec3 tV = (project4D(getRotatedPoint4D(uu, vv + eps)) - project4D(getRotatedPoint4D(uu, vv - eps))) * 500.0;
            N = cross(tU, tV);
        }
        if (dot(N, N) < 1.0e-8) return vec3(0.0, 0.0, 1.0);
    }

    return -normalize(N);
}

// Posizione nella scena 3D di un punto 4D gia' ruotato. Unica implementazione
// della proiezione del vertice: la usa main() per la superficie e il bordo, che
// deve cadere esattamente sui lati della superficie disegnata (due copie
// potrebbero divergere, come gia' visto per la stereografica).
vec3 projectToScene(vec4 pRot) {
#ifdef S3_NATIVE
    return sphericalNativeChart(pRot);
#endif
    if (ubuf.u_projMode == 0) return pRot.xyz;
    // --- STEREOGRAFICA SU IPERSFERA (S^3) ---
    if (ubuf.u_projMode == 2) return stereoS3(pRot);
    // --- PROSPETTIVA CENTRALE ---
    vec4 obs = ubuf.u_observerPos;
    if (abs(obs.w - pRot.w) < 0.1) {
        obs.w += 0.1;
    }
    float denom = obs.w - pRot.w;
    if (abs(denom) < 0.15) {
        denom = (denom >= 0.0) ? 0.15 : -0.15;
    }
    float wFactor = obs.w / denom;
    return obs.xyz + (pRot.xyz - obs.xyz) * wFactor;
}

#ifdef IS_TUBE
// TUBO ATTORNO A UNA CURVA (sotto-tab Tubes). Qui getRawPosition, generata da
// GLWidget::createVertexShaderSource, restituisce il punto della CURVA C(u)
// (v non conta); il tubo si costruisce nello spazio 3D FINALE, come il bordo:
// la curva passa per le rotazioni 4D e la proiezione, e il cerchio di raggio
// u_tubeRadius si disegna attorno alla curva PROIETTATA, nel piano normale
// alla sua tangente. Cosi' la sezione resta rotonda con qualunque rotazione
// 4D: costruito in 4D prima della proiezione, il cerchio si vedeva di taglio
// ai gomiti e si schiacciava. Per una curva 3D non cambia nulla.
// La direzione che orienta la sezione (u_tubeRef, scelta al Run lontana da
// tutte le tangenti della curva) subisce la STESSA trasformazione della
// curva: la sezione gira con la figura, e texture e wireframe restano solidali
// al tubo. Se la direzione trasformata diventa parallela alla tangente, si
// ripiega su un asse.
// SEZIONE TRASPORTATA. Con la rotazione 4D e la proiezione gli angoli non si
// conservano: in qualche punto, in qualche istante, la direzione trasformata
// finiva quasi parallela alla tangente proiettata, la sezione girava di quasi
// mezzo giro in pochi anelli e il tubo si strozzava (pizzicature). Ogni
// orientamento calcolato punto per punto ha punti cosi'. Percio', quando la
// passata compute (GLWidget::buildTubeFramePipeline) e' disponibile, la
// direzione viene dal TRASPORTO PARALLELO lungo la curva proiettata, rifatto a
// ogni frame: la sezione passa da un anello al successivo senza ruotare, e
// sulle curve chiuse lo scarto si ripartisce lungo il giro. Quella locale qui
// sotto resta il riferimento della partenza (primo anello) e la riserva.
// ANELLI DOVE SERVONO. La stessa passata sceglie anche DOVE stanno gli
// anelli: uniformi in u dove la curva e' tranquilla, fitti dove la tangente
// gira in fretta (alle cuspidi la punta si chiudeva piatta, con una tacca).
// L'anello i della griglia si disegna al parametro e con la tangente che la
// passata gli ha dato; la texture segue quel parametro.
#ifndef TUBE_FRAME_COMPUTE
layout(binding = 2) uniform sampler2D u_tubeFrames;

// Anello in u: una riga per tubo (u_meshIndex), due texel per anello (sezione
// + parametro dell'anello, tangente), interpolati fra i due anelli vicini (il
// bordo cade anche fra due).
void tubeTransportedRing(float u, out float uRing, out vec3 F, out vec3 T) {
    float last = max(ubuf.u_tubeRings - 1.0, 1.0);
    float span = ubuf.u_max - ubuf.u_min;
    float f = (abs(span) > 1.0e-12) ? clamp((u - ubuf.u_min) / span * last, 0.0, last) : 0.0;
    int i0 = int(floor(f));
    int i1 = min(i0 + 1, int(last));
    int row = int(ubuf.u_meshIndex + 0.5);
    vec4 a = texelFetch(u_tubeFrames, ivec2(2 * i0, row), 0);
    vec4 b = texelFetch(u_tubeFrames, ivec2(2 * i1, row), 0);
    vec3 ta = texelFetch(u_tubeFrames, ivec2(2 * i0 + 1, row), 0).xyz;
    vec3 tb = texelFetch(u_tubeFrames, ivec2(2 * i1 + 1, row), 0).xyz;
    float k = f - float(i0);
    uRing = mix(a.w, b.w, k);
    F = mix(a.xyz, b.xyz, k);
    T = mix(ta, tb, k);
}
#endif

// Tangente della curva proiettata in u (e direzione 4D T4 della curva
// ruotata): unica sede, la usano l'orientamento locale e i campioni del
// compute che distribuiscono gli anelli.
vec3 tubeProjectedTangent(float u, out vec4 T4) {
    const float e = 0.001;
    vec4 Cp = getRotatedPoint4D(u + e, 0.0);
    vec4 Cm = getRotatedPoint4D(u - e, 0.0);
    T4 = Cp - Cm;
    T4 = (dot(T4, T4) > 1.0e-20) ? normalize(T4) : vec4(1.0, 0.0, 0.0, 0.0);
    vec3 T = projectToScene(Cp) - projectToScene(Cm);
    float lenT = length(T);
    return (lenT > 1.0e-10) ? T / lenT : vec3(1.0, 0.0, 0.0);
}

// d riportata sul piano normale a T (unitaria); se e' quasi parallela a T, un
// asse.
vec3 tubeNormalTo(vec3 d, vec3 T) {
    vec3 q = d - dot(d, T) * T;
    if (dot(q, q) < 1.0e-8) {
        vec3 alt = (abs(T.x) < 0.9) ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
        q = alt - dot(alt, T) * T;
    }
    return normalize(q);
}

// Orientamento LOCALE in u: punto, tangente proiettata Tn e direzione E1 della
// sezione dalla direzione di riferimento. `trust` dice quanto E1 e' affidabile
// (seno al quadrato dell'angolo fra riferimento e tangente): vicino a 0 la
// direzione gira in fretta, e col ripiego sull'asse vale 0. Lo usa il compute
// per non farsi trascinare dalla partenza quando non e' affidabile.
void tubeLocalFrame(float u, out vec3 C, out vec3 Tn, out vec3 E1, out vec4 C4, out vec4 T4,
                    out float trust) {
    const float e = 0.001;
    vec4 raw = getRawPositionAuto(u, 0.0);
    C4 = rotate4D(raw);
    C = projectToScene(C4);
    // T4: direzione 4D della curva ruotata, la usa la luce 4D (tubeLight4D).
    Tn = tubeProjectedTangent(u, T4);
    vec4 R4 = vec4(ubuf.u_tubeRefX, ubuf.u_tubeRefY, ubuf.u_tubeRefZ, 0.0);
    vec3 R = projectToScene(rotate4D(raw + e * R4)) - C;
    E1 = R - dot(R, Tn) * Tn;
    float rr = dot(R, R);
    trust = (rr > 1.0e-16) ? clamp(dot(E1, E1) / rr, 0.0, 1.0) : 0.0;
    if (dot(E1, E1) < 1.0e-4 * rr || rr < 1.0e-16) {
        vec3 alt = (abs(Tn.x) < 0.9) ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
        E1 = alt - dot(alt, Tn) * Tn;
        trust = 0.0;
    }
    E1 = normalize(E1);
}

// Anello del tubo per il vertice di parametro u della griglia: centro C,
// sezione E1/E2 e il parametro uAt della curva dove l'anello sta davvero
// (diverso da u solo con gli anelli distribuiti dalla passata compute).
void tubeSceneFrame(float u, out vec3 C, out vec3 E1, out vec3 E2, out vec4 C4, out vec4 T4,
                    out float uAt) {
    vec3 Tn;
    float trust;
    uAt = u;
#ifndef TUBE_FRAME_COMPUTE
    if (ubuf.u_tubeFramesOn > 0.5) {
        vec3 F, T;
        tubeTransportedRing(u, uAt, F, T);
        tubeLocalFrame(uAt, C, Tn, E1, C4, T4, trust);
        if (dot(T, T) > 1.0e-8) Tn = normalize(T);
        E1 = tubeNormalTo((dot(F, F) > 1.0e-8) ? F : E1, Tn);
        E2 = cross(Tn, E1);
        return;
    }
#endif
    tubeLocalFrame(u, C, Tn, E1, C4, T4, trust);
    E2 = cross(Tn, E1);
}

// Il punto (u, v) del tubo nella scena: lo usa il bordo, che sui tubi deve
// cadere sulla superficie del tubo, non sulla curva.
vec3 tubeScenePoint(float u, float v) {
    vec3 C, E1, E2;
    vec4 C4, T4;
    float uAt;
    tubeSceneFrame(u, C, E1, E2, C4, T4, uAt);
    return C + ubuf.u_tubeRadius * (cos(v) * E1 + sin(v) * E2);
}

// LUCE 4D DEL TUBO (dock 4D: Directional, Observer). Stesse formule delle
// superfici in main(): la luce e' la parte della direzione 4D della luce che
// esce dal piano tangente. Il piano tangente del tubo e' quello della
// direzione 4D della curva (T4) e della direzione attorno al tubo, portata in
// 4D come direzione della scena (w = 0: il cerchio vive nella scena). Cosi'
// la luminosita' segue dove la curva va in w e cambia ruotando in 4D. Slice
// si basa sulla sezione 3D di una superficie e per una curva non ha un
// equivalente: sui tubi vale come Directional.
void tubeLight4D(vec4 C4, vec4 T4, vec3 around) {
    v_light4D = 1.0;
    v_spec4D = 0.0;
    if (ubuf.u_lightingMode <= 0) return;
    vec4 S4 = vec4(around, 0.0);
    S4 -= T4 * dot(S4, T4);
    S4 = (dot(S4, S4) > 1.0e-12) ? normalize(S4) : vec4(0.0);
    vec4 lightDir4D = normalize(vec4(1.0, 1.0, 1.0, 0.5));
    float attenuation = 1.0;
    if (ubuf.u_lightingMode == 2) {   // OBSERVER
        vec4 toObserver = ubuf.u_observerPos - C4;
        float dist = length(toObserver);
        if (dist < 0.001) return;
        lightDir4D = toObserver / dist;
        attenuation = 2.0 / (1.0 + 0.2 * dist + 0.02 * dist * dist);
    }
    vec4 viewDir4D = normalize(ubuf.u_cameraPos4D - C4);
    vec4 L_norm = lightDir4D - T4 * dot(lightDir4D, T4) - S4 * dot(lightDir4D, S4);
    v_light4D = clamp(0.2 + 0.8 * length(L_norm) * attenuation, 0.1, 1.5);
    vec4 H = normalize(lightDir4D + viewDir4D);
    vec4 H_norm = H - T4 * dot(H, T4) - S4 * dot(H, S4);
    v_spec4D = pow(length(H_norm), 32.0) * 0.5 * attenuation;
}

void emitTubeVertex() {
    float u = vertex.x;
    float v = vertex.y;
    vec3 C, E1, E2;
    vec4 C4, T4;
    float uAt;
    tubeSceneFrame(u, C, E1, E2, C4, T4, uAt);
    vec3 n = cos(v) * E1 + sin(v) * E2;
    vec3 pos = C + ubuf.u_tubeRadius * n;

#ifdef CURVED
    vec4 clip;
    sceneTubeVertex(C, cross(E1, E2), n, ubuf.u_tubeRadius, v_pos, v_normal, clip);
#else
    v_pos = sceneViewPosition(pos);
    v_normal = sceneViewNormal(pos, n);
#endif
    v_objPos = pos;
    v_objNormal = n;
    // Texture (e taglio, che rilegge u da qui) sul parametro dove l'anello sta.
    float span = ubuf.u_max - ubuf.u_min;
    float s = texCoord.x + ((abs(span) > 1.0e-12) ? (uAt - u) / span : 0.0);
    v_texCoord = vec2(s, 1.0 - texCoord.y);
    tubeLight4D(C4, T4, -sin(v) * E1 + cos(v) * E2);

#ifndef CURVED
    vec4 clip = sceneClip(pos);
    v_panorama = g_panorama;
#endif
    passSpherical();
    // Stesso spareggio di profondita' 4D di main().
#ifdef CURVED
    clip = curvedDepthTieBreak(clip, C4.w);
#else
    clip.z -= clamp(C4.w, -1.0, 1.0) * 0.0005 * clip.w;
#endif
    clip += ubuf.u_dummyZero * 0.000001;
    gl_Position = clip;
}
#endif

#if defined(CUSTOM_MESH) && defined(HAS_BORDER)
// LATI DELLA MESH CUSTOM (flusso geodetico). I suoi vertici sono posizioni, e
// il punto in (u, v) qui non si sa calcolare. GLWidget::setBorderEdges carica
// i quattro lati della griglia, ciascuno con la riga accanto verso l'interno
// (righe 0-7, nell'ultima numU e numV): il punto si legge dal lato piu' vicino
// in passi di griglia, interpolato lungo il lato e verso la riga accanto. Il
// bordo chiede solo punti sui lati o a un soffio dentro (tangente, direzione
// verso l'interno, test delle cuciture sul lato opposto).
layout(binding = 3) uniform sampler2D u_borderEdges;

vec4 borderEdgeSample(int row, float s, float n) {
    float x = clamp(s, 0.0, 1.0) * n;
    int i = clamp(int(floor(x)), 0, int(n) - 1);
    return mix(texelFetch(u_borderEdges, ivec2(i, row), 0),
               texelFetch(u_borderEdges, ivec2(i + 1, row), 0), x - float(i));
}

vec4 borderRawPoint(float u, float v) {
    vec4 info = texelFetch(u_borderEdges, ivec2(0, 8), 0);
    float nU = max(info.x, 1.0);
    float nV = max(info.y, 1.0);
    float spanU = ubuf.u_max - ubuf.u_min;
    float spanV = ubuf.v_max - ubuf.v_min;
    float su = (abs(spanU) > 1.0e-12) ? (u - ubuf.u_min) / spanU : 0.0;
    float sv = (abs(spanV) > 1.0e-12) ? (v - ubuf.v_min) / spanV : 0.0;
    float dV0 = sv * nV;
    float dV1 = (1.0 - sv) * nV;
    float dU0 = su * nU;
    float dU1 = (1.0 - su) * nU;
    float d = min(min(dV0, dV1), min(dU0, dU1));
    int row = 6;
    float s = sv;
    float n = nV;
    if (d == dV0)      { row = 0; s = su; n = nU; }
    else if (d == dV1) { row = 2; s = su; n = nU; }
    else if (d == dU0) { row = 4; }
    return mix(borderEdgeSample(row, s, n), borderEdgeSample(row + 1, s, n), clamp(d, 0.0, 1.0));
}
#endif

// Punto (u, v) della figura nello spazio 4D ruotato, per il bordo.
vec4 borderRotatedPoint(float u, float v) {
#if defined(CUSTOM_MESH) && defined(HAS_BORDER)
    return rotate4D(borderRawPoint(u, v));
#else
    return getRotatedPoint4D(u, v);
#endif
}

// Punto (u, v) della figura per il bordo: nello spazio 4D ruotato per le
// superfici (le rotazioni conservano le distanze, il test delle cuciture le
// confronta), nella scena per i tubi, che esistono solo li'.
vec4 borderFigurePoint(float u, float v) {
#ifdef IS_TUBE
    return vec4(tubeScenePoint(u, v), 0.0);
#else
    return borderRotatedPoint(u, v);
#endif
}
vec3 borderScenePoint(float u, float v) {
#ifdef IS_TUBE
    return tubeScenePoint(u, v);
#else
    return projectToScene(borderRotatedPoint(u, v));
#endif
}
// La w 4D della figura in (u, v): la usa lo spareggio di profondita' 4D, che
// il bordo deve fare uguale alla figura a cui sta attaccato (main() per le
// superfici, emitTubeVertex per i tubi).
float borderFigureW(float u, float v) {
#ifdef IS_TUBE
    vec3 C, E1, E2;
    vec4 C4, T4;
    float uAt;
    tubeSceneFrame(u, C, E1, E2, C4, T4, uAt);
    return C4.w;
#else
    return borderRotatedPoint(u, v).w;
#endif
}

#ifdef HAS_BORDER
// BORDO DELLA SUPERFICIE: un tubo di raggio u_borderRadius attorno a un lato
// del dominio. I vertici li genera SurfaceEngine::generateBorder:
//   vertex   = (u, v, angolo attorno al tubo, 1)
//   normal   = (lungo u, lungo v, verso l'interno, 1)
//   texCoord = (coordinata del lato opposto, somma degli estremi del lato)
// Il tubo si costruisce nello spazio 3D FINALE, dopo rotazioni 4D e
// proiezione: lo spessore e' lo stesso ovunque, comunque la superficie sia
// deformata dalla proiezione.
// Non ogni lato del dominio e' un bordo, e quelli che non lo sono non si
// disegnano affatto:
//  - le CUCITURE, dove il lato coincide col lato opposto: diritte (toro,
//    cilindro) o ritorte, col verso invertito (nastro di Moebius);
//  - i lati che collassano in un punto (i poli di una sfera).
// Il test e' qui e non sulla CPU: per gli script la CPU non sa valutare la
// superficie, e una cucitura puo' aprirsi e chiudersi col tempo.
// E' una decisione PER LATO (borderEdgeHidden), non per punto: vedi sotto.

// Il lato e' una cucitura o un polo PER INTERO? Si prova in tre punti fissi
// del lato, gli stessi per tutti i suoi vertici: la decisione e' identica per
// ognuno, quindi un lato o si disegna tutto o non si disegna. Punto per punto
// si sbagliava dove due lati DIVERSI si toccano in un punto solo -- sul nastro
// di Moebius la fine di v = -1 coincide, attraverso la cucitura, con l'inizio
// di v = +1 -- e il tubo si strozzava proprio li'.
// Le rotazioni 4D conservano le distanze: il confronto vale fra punti ruotati.
bool borderEdgeHidden(vec2 along, float fixedCoord, float opposite, float alongSum,
                      float a0, float a1) {
    const float tol = 1.0e-3;
    bool straight = true;
    bool twisted = true;
    float len = 0.0;
    vec4 prev = vec4(0.0);
    for (int i = 0; i < 3; ++i) {
        float a = mix(a0, a1, (float(i) + 0.5) / 3.0);
        vec2 p  = (along.x > 0.5) ? vec2(a, fixedCoord) : vec2(fixedCoord, a);
        vec2 q  = (along.x > 0.5) ? vec2(a, opposite)   : vec2(opposite, a);
        vec2 qt = (along.x > 0.5) ? vec2(alongSum - a, opposite) : vec2(opposite, alongSum - a);
        vec4 P = borderFigurePoint(p.x, p.y);
        if (length(borderFigurePoint(q.x, q.y) - P) > tol)   straight = false;
        if (length(borderFigurePoint(qt.x, qt.y) - P) > tol) twisted = false;
        if (i > 0) len += length(P - prev);
        prev = P;
    }
    return straight || twisted || len < tol;
}

// LATI COPERTI. Un tratto di lato su cui passa un'altra parte della
// superficie, che prosegue in un'altra direzione, non e' un bordo: le
// cuciture, le giunture fra le mesh (le patch del Calabi-Yau), i lati che si
// ripiegano su se' stessi (Oloid) o avvolgono piu' volte la stessa curva
// (Wound Sphere), i poli, gli orli che passano dentro un'altra mesh (le fasce
// dell'Octahedron Bands). Lo decide la passata compute dei lati coperti
// (GLWidget::buildSharedEdgePipeline), un texel per campione del lato
// (SHARED_EDGE_SAMPLES intervalli): qui si nasconde il lato coperto per
// intero (colonna del lato), i tratti li scarta il fragment. Un campione scoperto
// fra due coperti conta come coperto: un punto singolare isolato (il centro
// del Calabi-Yau) non lascia un pezzetto di tubo. Sulla mesh custom il test,
// per lato intero, lo fa la CPU sulla mesh disegnata (GLWidget::setBorderEdges),
// riga 8 texel 1 dei lati.
// Lati: 0 v = v_min, 1 v = v_max (lungo u), 2 u = u_min, 3 u = u_max (lungo v).
const int SHARED_EDGE_SAMPLES = 256;   // = GLWidget::kSharedEdgeSamples
#if defined(TUBE_FRAME_COMPUTE) || defined(SHARED_EDGE_COMPUTE)
bool borderEdgeShared(int side) { return false; }
bool borderCoveredAt(int side, int m) { return false; }
#elif defined(CUSTOM_MESH)
bool borderEdgeShared(int side) {
    return texelFetch(u_borderEdges, ivec2(1, 8), 0)[side] > 0.5;
}
bool borderCoveredAt(int side, int m) { return borderEdgeShared(side); }
#else
layout(binding = 4) uniform sampler2D u_sharedEdges;

bool borderCoveredAt(int side, int m) {
    if (ubuf.u_sharedEdgesOn < 0.5) return false;
    int row = int(ubuf.u_meshIndex + 0.5) * 4 + side;
    if (texelFetch(u_sharedEdges, ivec2(m, row), 0).x > 0.5) return true;
    return texelFetch(u_sharedEdges, ivec2(max(m - 1, 0), row), 0).x > 0.5
        && texelFetch(u_sharedEdges, ivec2(min(m + 1, SHARED_EDGE_SAMPLES), row), 0).x > 0.5;
}

// Il lato coperto per intero: l'ultima colonna della texture, che la quinta
// passata scrive guardando tutti i campioni fuori dai capi. Tre campioni fissi
// non bastavano: un lato scoperto per un tratto spariva intero.
bool borderEdgeShared(int side) {
    if (ubuf.u_sharedEdgesOn < 0.5) return false;
    int row = int(ubuf.u_meshIndex + 0.5) * 4 + side;
    return texelFetch(u_sharedEdges, ivec2(SHARED_EDGE_SAMPLES + 1, row), 0).x > 0.5;
}
#endif

// Il lato non si disegna. Con la passata dei lati coperti attiva decide solo
// lei, che vede anche le cuciture: il test del vertex (nove punti della
// superficie per vertice) resta per quando manca, e sulla mesh custom.
bool borderSideHidden(int side, vec2 along, float fixedCoord, float opposite, float alongSum,
                      float a0, float a1) {
#if !defined(CUSTOM_MESH)
    if (ubuf.u_sharedEdgesOn > 0.5) return borderEdgeShared(side);
#endif
    return borderEdgeShared(side) || borderEdgeHidden(along, fixedCoord, opposite, alongSum, a0, a1);
}

// Campioni fissi lungo un lato per il trasporto della sezione (emitBorderVertex).
const int BORDER_FRAME_SAMPLES = 32;

// Punto del lato: a e' la coordinata lungo il lato, fixedCoord l'altra.
vec3 borderEdgePoint(vec2 along, float fixedCoord, float a) {
    vec2 p = (along.x > 0.5) ? vec2(a, fixedCoord) : vec2(fixedCoord, a);
    return borderScenePoint(p.x, p.y);
}

// Una direzione qualunque perpendicolare a t (unitario).
vec3 borderAnyNormal(vec3 t) {
    vec3 alt = (abs(t.x) < 0.9) ? vec3(1.0, 0.0, 0.0) : vec3(0.0, 1.0, 0.0);
    return normalize(alt - t * dot(alt, t));
}

// f, perpendicolare a t0, ruotato della rotazione minima che porta t0 su t1.
// Con t0 e t1 quasi opposti (cuspide) la rotazione non e' definita: si
// proietta sul piano normale a t1.
vec3 borderCarry(vec3 f, vec3 t0, vec3 t1) {
    float c = dot(t0, t1);
    vec3 r = (c > -0.99) ? f - dot(f, t1) / (1.0 + c) * (t0 + t1)
                         : f - t1 * dot(f, t1);
    return (dot(r, r) > 1.0e-12) ? normalize(r) : borderAnyNormal(t1);
}

// Vertice fuori dal volume di clip: triangoli e linee si scartano interi.
void emitBorderHidden() {
    v_pos = vec3(0.0);
    v_normal = vec4(0.0, 0.0, 1.0, 0.0);
    v_texCoord = vec2(0.0);
    v_light4D = 1.0;
    v_spec4D = 0.0;
    gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
}

// Posizione finale di un vertice del bordo, col tie-break di profondita' 4D
// della figura in (u, v). Senza, su una figura con w diverso da zero (l'Enneper
// in H3 ha w = 0.5) la superficie veniva spostata in profondita' e il bordo no:
// il foglio, che dentro il tubo arriva fino all'asse, ne usciva attraverso la
// parete e lo tagliava a tratti.
#ifdef CURVED
vec4 borderClip(vec4 clip, vec2 uv) {
    clip = curvedDepthTieBreak(clip, borderFigureW(uv.x, uv.y));
#else
vec4 borderClip(vec3 pos, vec2 uv) {
    vec4 clip = sceneClip(pos);
    v_panorama = g_panorama;
    clip.z -= clamp(borderFigureW(uv.x, uv.y), -1.0, 1.0) * 0.0005 * clip.w;
#endif
    clip += ubuf.u_dummyZero * 0.000001;
    return clip;
}

// GIUNTO D'ANGOLO (vedi SurfaceEngine::generateBorder): una sfera
// nell'angolo (u, v) del dominio, vertex.z = longitudine, normal.x =
// latitudine. Si vede se almeno uno dei due lati che vi si incontrano si vede.
// Il raggio e' un po' minore di quello del tubo: il tubo e' un poligono di 24
// lati (SurfaceEngine::kBorderRing) e le sue facce stanno a r cos(7.5 gradi) =
// 0.991 r dall'asse. A raggio pieno i vertici della sfera bucavano le facce
// dove il tubo PROSEGUE attraverso l'angolo -- ogni lato che si richiude su se'
// stesso, come l'orlo dei mezzi tori di Hopf o di un cilindro -- e a ogni
// giunzione la sfera affiorava dal tubo. A 0.98 r resta dentro; dove i lati
// fanno un angolo riempie ancora il cuneo. Con meno lati va ridotto.
const float BORDER_JOINT_SCALE = 0.98;

void emitBorderCorner() {
    vec2 uv = vertex.xy;
    bool atUMin = abs(uv.x - ubuf.u_min) <= abs(uv.x - ubuf.u_max);
    bool atVMin = abs(uv.y - ubuf.v_min) <= abs(uv.y - ubuf.v_max);
    // Un lato coperto anche solo vicino all'angolo (orlo che entra in
    // un'altra mesh) non chiede il giunto.
    bool hideAlongU = borderSideHidden(atVMin ? 0 : 1, vec2(1.0, 0.0), uv.y, atVMin ? ubuf.v_max : ubuf.v_min,
                                       ubuf.u_min + ubuf.u_max, ubuf.u_min, ubuf.u_max)
                      || borderCoveredAt(atVMin ? 0 : 1, atUMin ? 0 : SHARED_EDGE_SAMPLES);
    bool hideAlongV = borderSideHidden(atUMin ? 2 : 3, vec2(0.0, 1.0), uv.x, atUMin ? ubuf.u_max : ubuf.u_min,
                                       ubuf.v_min + ubuf.v_max, ubuf.v_min, ubuf.v_max)
                      || borderCoveredAt(atUMin ? 2 : 3, atVMin ? 0 : SHARED_EDGE_SAMPLES);
    if (hideAlongU && hideAlongV) {
        emitBorderHidden();
        return;
    }
    // Se si vede un lato solo e PROSEGUE liscio attraverso l'angolo -- nel suo
    // altro capo (un lato che si richiude: l'orlo dei mezzi tori di Hopf) o,
    // ritorto, nel capo del lato opposto (l'orlo del nastro di Moebius) -- il
    // tubo e' continuo e la sfera non serve. Anzi: dentro il tubo, a 0.98 r
    // contro facce a 0.991 r, da lontano la profondita' non la separava piu'
    // dalle facce e affiorava come una mezzaluna scura. Punti: 0 l'angolo,
    // 2 l'altro capo, 4 l'altro capo del lato opposto, ciascuno col vicino
    // verso l'interno del lato (1, 3, 5). Una sola chiamata alla superficie
    // nel ciclo (Mali la ricopia per ogni punto di chiamata).
    bool oneSide = hideAlongU != hideAlongV;
    bool alongU = !hideAlongU;
    float aHere = alongU ? uv.x : uv.y;
    float aThere = alongU ? (atUMin ? ubuf.u_max : ubuf.u_min) : (atVMin ? ubuf.v_max : ubuf.v_min);
    float fixedHere = alongU ? uv.y : uv.x;
    float fixedOpp = alongU ? (atVMin ? ubuf.v_max : ubuf.v_min) : (atUMin ? ubuf.u_max : ubuf.u_min);
    float stepIn = 0.001 * (aThere - aHere);   // da qui verso l'altro capo
    vec3 pts[6];
    int count = oneSide ? 6 : 1;
    for (int i = 0; i < count; ++i) {
        float a = (i < 2) ? aHere + float(i) * stepIn : aThere - float(i % 2) * stepIn;
        float c = (i < 4) ? fixedHere : fixedOpp;
        vec2 q = alongU ? vec2(a, c) : vec2(c, a);
        pts[i] = borderScenePoint(q.x, q.y);
    }
    if (oneSide) {
        // Direzioni nel verso del lato da qui all'altro capo: arrivando
        // all'altro capo il tubo prosegue da qui nella stessa direzione.
        float tol = 1.0e-3 * max(1.0, length(pts[0]));
        vec3 tHere = pts[1] - pts[0];
        vec3 tThere = pts[2] - pts[3];
        vec3 tOpp = pts[4] - pts[5];
        bool straight = length(pts[2] - pts[0]) < tol && dot(tHere, tThere) > 0.99 * length(tHere) * length(tThere);
        bool twisted = length(pts[4] - pts[0]) < tol && dot(tHere, tOpp) > 0.99 * length(tHere) * length(tOpp);
        if (straight || twisted) {
            emitBorderHidden();
            return;
        }
    }
    float lon = vertex.z;
    float lat = normal.x;
    vec3 n = vec3(cos(lat) * cos(lon), cos(lat) * sin(lon), sin(lat));
#ifdef CURVED
    vec4 clip;
    sceneTubeVertex(pts[0], vec3(0.0), n, BORDER_JOINT_SCALE * ubuf.u_borderRadius, v_pos, v_normal, clip);
#else
    vec3 pos = pts[0] + BORDER_JOINT_SCALE * ubuf.u_borderRadius * n;
    v_pos = sceneViewPosition(pos);
    v_normal = sceneViewNormal(pos, n);
#endif
    v_texCoord = vec2(lon / 6.28318531, 0.5 - lat / 3.14159265);
    v_light4D = 1.0;
    v_spec4D = 0.0;
#ifdef CURVED
    passSpherical();
    gl_Position = borderClip(clip, uv);
#else
    gl_Position = borderClip(pos, uv);
#endif
}

void emitBorderVertex() {
    if (normal.w > 1.5) {
        emitBorderCorner();
        return;
    }
    vec2 uv = vertex.xy;
    float ang = vertex.z;
    vec2 along = normal.xy;
    float e = 0.0005;
    float a0 = (along.x > 0.5) ? ubuf.u_min : ubuf.v_min;
    float a1 = (along.x > 0.5) ? ubuf.u_max : ubuf.v_max;

    // LATO NASCOSTO: tutti i suoi vertici fuori dal volume di clip, cosi'
    // triangoli e linee si scartano interi. Un raggio zero non bastava: i
    // triangoli spariscono, ma in wireframe le linee lungo il tubo collassano
    // sulla cucitura e si vedono (un tratteggio sul toro). Vale per ogni lato
    // coperto (borderSideHidden); normal.z e' il verso dell'interno, +1 sui
    // lati al minimo del dominio.
    int side = (along.x > 0.5) ? ((normal.z > 0.0) ? 0 : 1) : ((normal.z > 0.0) ? 2 : 3);
    if (borderSideHidden(side, along, (along.x > 0.5) ? uv.y : uv.x, texCoord.x, texCoord.y, a0, a1)) {
        emitBorderHidden();
        return;
    }

    vec3 P = borderScenePoint(uv.x, uv.y);
    vec3 T = borderScenePoint(uv.x + along.x * e, uv.y + along.y * e)
           - borderScenePoint(uv.x - along.x * e, uv.y - along.y * e);
    float lenT = length(T);
    float r = ubuf.u_borderRadius;
    vec3 Tn = (lenT > 1.0e-9) ? T / lenT : vec3(1.0, 0.0, 0.0);

    // Cerchio nel piano normale al lato. Il suo primo asse NON segue la
    // superficie punto per punto: la direzione verso l'interno puo' girare di
    // 180 gradi in un tratto piu' corto di un passo della griglia (Hyperbolic
    // Saddle a u = 8: tanh satura e la direzione e' quasi nulla dove
    // cos(2v) = 0), e due anelli consecutivi ruotati di tanto strozzavano il
    // tubo. Si TRASPORTA invece lungo il lato con la rotazione minima, come la
    // sezione dei tubi: dal campione di mezzo del lato, dove vale la direzione
    // verso l'interno, fino ai due campioni fissi attorno al vertice, poi
    // interpolato e portato sulla sua tangente. I campioni sono gli stessi per
    // tutti i vertici del lato, quindi anelli vicini combaciano.
    float fixedCoord = (along.x > 0.5) ? uv.y : uv.x;
    float a = (along.x > 0.5) ? uv.x : uv.y;
    float H = (a1 - a0) / float(BORDER_FRAME_SAMPLES);
    float x = (abs(H) > 1.0e-12) ? (a - a0) / H : float(BORDER_FRAME_SAMPLES / 2);
    int k = clamp(int(floor(x)), 0, BORDER_FRAME_SAMPLES - 1);
    float f = clamp(x - float(k), 0.0, 1.0);
    int m = BORDER_FRAME_SAMPLES / 2;
    int s = (k >= m) ? 1 : -1;
    int walk = abs(((s > 0) ? k + 1 : k) - m);
    vec3 inwardPoint = borderEdgePoint(along, fixedCoord + normal.z * e, a0 + float(m) * H);
    vec3 Pa = vec3(0.0), Pb = vec3(0.0), Pc = vec3(0.0);
    vec3 Tprev = vec3(1.0, 0.0, 0.0);
    vec3 F = vec3(0.0, 1.0, 0.0);
    vec3 Tk = Tn, Tk1 = Tn, Fk = F, Fk1 = F;
    for (int i = 0; i <= walk + 2; ++i) {
        // Finestra di tre campioni (dietro, centro, avanti nel verso del
        // cammino), un solo punto nuovo per passo.
        int j = clamp(m - s + i * s, 0, BORDER_FRAME_SAMPLES);
        Pa = Pb;
        Pb = Pc;
        Pc = borderEdgePoint(along, fixedCoord, a0 + float(j) * H);
        if (i < 2) continue;
        int jc = m + (i - 2) * s;
        vec3 Tj = (Pc - Pa) * float(s);
        Tj = (dot(Tj, Tj) > 1.0e-24) ? normalize(Tj) : Tprev;
        if (i == 2) {
            vec3 Q = inwardPoint - Pb;
            F = Q - Tj * dot(Q, Tj);
            if (dot(F, F) < 1.0e-12 * max(1.0, dot(Pb, Pb))) F = borderAnyNormal(Tj);
            F = normalize(F);
        } else {
            F = borderCarry(F, Tprev, Tj);
        }
        Tprev = Tj;
        if (jc == k)     { Tk = Tj;  Fk = F; }
        if (jc == k + 1) { Tk1 = Tj; Fk1 = F; }
    }
    vec3 tRef = mix(Tk, Tk1, f);
    tRef = (dot(tRef, tRef) > 1.0e-12) ? normalize(tRef) : ((f < 0.5) ? Tk : Tk1);
    vec3 fRef = mix(Fk, Fk1, f);
    fRef -= tRef * dot(fRef, tRef);
    fRef = (dot(fRef, fRef) > 1.0e-12) ? normalize(fRef) : borderAnyNormal(tRef);
    vec3 E1 = borderCarry(fRef, tRef, Tn);
    vec3 E2 = cross(Tn, E1);
    vec3 n = cos(ang) * E1 + sin(ang) * E2;
#ifdef CURVED
    vec4 clip;
    sceneTubeVertex(P, Tn, n, r, v_pos, v_normal, clip);
#else
    vec3 pos = P + r * n;

    v_pos = sceneViewPosition(pos);
    v_normal = sceneViewNormal(pos, n);
#endif
    // Coordinate della texture del bordo: lungo il lato (0..1 su ciascun
    // lato della parte) e attorno al tubo (0..1), nella stessa forma della
    // superficie (seconda coordinata rovesciata, come v_texCoord di main).
    float sAlong = (abs(a1 - a0) > 1.0e-9) ? (a - a0) / (a1 - a0) : 0.0;
    v_texCoord = vec2(sAlong, 1.0 - ang / 6.28318531);
    v_borderSide = float(side);
    v_borderReach = (lenT > 1.0e-12 && abs(a1 - a0) > 1.0e-12)
                  ? clamp(0.75 * r * 2.0 * e / (lenT * abs(a1 - a0)), 0.0, 0.25) : 0.0;
    v_light4D = 1.0;
    v_spec4D = 0.0;
#ifdef CURVED
    passSpherical();
    gl_Position = borderClip(clip, uv);
#else
    gl_Position = borderClip(pos, uv);
#endif
}
#endif

#ifdef HAS_WIRE_QUAD
// La posizione sullo schermo (clip) di un vertice: la stessa formula di main(),
// per l'altro estremo del segmento.
vec4 wireClipPosition() {
    float u = vertex.x;
    float v = vertex.y;
    vec4 pRot = getRotatedPoint4D(u, v);
    vec3 finalPos3D = projectToScene(pRot);
    vec4 pos = sceneClip(finalPos3D);
#ifdef CURVED
    pos = curvedDepthTieBreak(pos, pRot.w);
#else
    pos.z -= clamp(pRot.w, -1.0, 1.0) * 0.0005 * pos.w;
#endif
    pos += ubuf.u_dummyZero * 0.000001;
    return pos;
}
#endif

void main() {
#ifdef HAS_WIRE_QUAD
    // Due triangoli per segmento: (A-, A+, B-) e (B-, A+, B+).
    const int cid = gl_VertexIndex % 6;
    const int along = (cid == 2 || cid == 3 || cid == 5) ? 1 : 0;
    const float side = (cid == 0 || cid == 2 || cid == 3) ? -1.0 : 1.0;
    vertex = (along == 0) ? wireA : wireB;
    const vec4 otherVertex = (along == 0) ? wireB : wireA;
    normal = vec4(0.0, 0.0, 1.0, 0.0);
    // (u,v) del vertice sul dominio: il taglio CUTOUT del fragment li rilegge da qui.
    const vec2 wireSpan = vec2(ubuf.u_max - ubuf.u_min, ubuf.v_max - ubuf.v_min);
    texCoord = vec2((abs(wireSpan.x) > 1.0e-12) ? (vertex.x - ubuf.u_min) / wireSpan.x : 0.0,
                    (abs(wireSpan.y) > 1.0e-12) ? (vertex.y - ubuf.v_min) / wireSpan.y : 0.0);
    v_wireDist = vec4(0.0);
    v_wireW = 1.0;
#endif
    v_borderSide = -1.0;
    v_borderReach = 0.0;
    v_objPos = vec3(0.0);
    v_objNormal = vec3(0.0, 0.0, 1.0);
    v_stereoChord = vec2(0.0);
    passSpherical();   // i valori fuori da S3; ogni ramo ci mette i suoi
    v_panorama = vec4(0.0);
    // --- BYPASS PER FLAT VIEW (TEXTURE PREVIEW) ---
    if (ubuf.u_isFlat != 0) {
        gl_Position = ubuf.u_mvpMatrix * vec4(vertex.xyz, 1.0);
        v_pos = vertex.xyz;
        v_normal = vec4(0.0, 0.0, 1.0, 0.0);
        v_texCoord = vec2(texCoord.x, 1.0 - texCoord.y);
        v_light4D = 1.0;
        return;
    }

#ifdef HAS_BORDER
    // Vertice del bordo (normal.w = 1; la superficie ha normal.w = 0).
    if (normal.w > 0.5) {
        emitBorderVertex();
        return;
    }
#endif
#ifdef IS_TUBE
    // Vertice del tubo: costruito nella scena (emitTubeVertex).
    emitTubeVertex();
    return;
#endif

    float u = vertex.x;
    float v = vertex.y;

    // 1. Calcolo Posizione 4D Reale
    vec4 pRot = getRotatedPoint4D(u, v);

    // 2. Proiezione 4D -> 3D
    vec3 finalPos3D = projectToScene(pRot);

#ifdef CUSTOM_MESH
    // SE SIAMO NEL GEODESIC FLOW, PRENDIAMO LA NORMALE DAL BUFFER
    vec3 finalNormal3D = normal.xyz;
#else
    // ALTRIMENTI LA CALCOLIAMO CON LA MATEMATICA
    vec3 finalNormal3D = calculateFinalNormal(u, v);
#endif

    // 3. CALCOLO ILLUMINAZIONE 4D E SPECULARE
    v_spec4D = 0.0; // Valore di default

    if (ubuf.u_lightingMode == 1) { // DIRECTIONAL LIGHT (Sostituisce la vecchia Radial)
        vec4 P = pRot;
        vec4 Tu, Tv;
        getTangentPlane(u, v, Tu, Tv);

        // Direzione fissa della luce all'infinito (Il nostro "Sole 4D")
        vec4 lightDir4D = normalize(vec4(1.0, 1.0, 1.0, 0.5));
        vec4 viewDir4D = normalize(ubuf.u_cameraPos4D - P);

        // Diffuse 4D
        vec4 L_norm = lightDir4D - Tu * dot(lightDir4D, Tu) - Tv * dot(lightDir4D, Tv);
        float intensity = length(L_norm);

        // Illuminazione omogenea, niente attenuazione
        v_light4D = clamp(0.2 + 0.8 * intensity, 0.1, 1.5);

        // Specular 4D
        vec4 H = normalize(lightDir4D + viewDir4D);
        vec4 H_norm = H - Tu * dot(H, Tu) - Tv * dot(H, Tv);
        float specAngle = length(H_norm);

        // Riflesso
        v_spec4D = pow(specAngle, 32.0) * 0.5;

    } else if (ubuf.u_lightingMode == 2) { // OBSERVER
        vec4 P = pRot;
        vec4 Tu, Tv;
        getTangentPlane(u, v, Tu, Tv);

        vec4 toObserver = ubuf.u_observerPos - P;
        float dist = length(toObserver); // ECCO LA VARIABILE CHE MANCAVA!

        if (dist < 0.001) {
            v_light4D = 1.0;
            v_spec4D = 0.0;
        } else {
            vec4 lightDir4D = toObserver / dist;
            vec4 viewDir4D = normalize(ubuf.u_cameraPos4D - P);

            // Diffuse 4D
            vec4 L_norm = lightDir4D - Tu * dot(lightDir4D, Tu) - Tv * dot(lightDir4D, Tv);
            float intensity = length(L_norm);

            // 1. Attenuazione più morbida (Evita di sparare la luce al 300% quando vicino)
            float attenuation = 2.0 / (1.0 + 0.2 * dist + 0.02 * dist * dist);

            // 2. Clamp di sicurezza sulla luce diffusa
            v_light4D = clamp(0.2 + 0.8 * intensity * attenuation, 0.1, 1.5);

            // Specular 4D
            vec4 H = normalize(lightDir4D + viewDir4D);
            vec4 H_norm = H - Tu * dot(H, Tu) - Tv * dot(H, Tv);
            float specAngle = length(H_norm);

            // 3. Riduciamo l'esponente da 64 a 32
            v_spec4D = pow(specAngle, 32.0) * attenuation * 0.5;
        }

    } else if (ubuf.u_lightingMode == 3) { // SLICE
            vec4 P = pRot;
            vec4 sliceData = calculate4DNormal_Slice(u, v);
            vec3 N_local = sliceData.xyz;
            float sliceIntensity = sliceData.w;

            vec3 lightPos = ubuf.u_observerPos.xyz;
            vec3 L = normalize(lightPos - pRot.xyz);

            float halfLambert = dot(N_local, L) * 0.5 + 0.5;
            float diff = halfLambert * halfLambert;

            // Sfumiamo dolcemente anche l'alone luminoso 4D
            float rim = smoothstep(0.0, 1.0, 1.0 - sliceIntensity);
            rim = pow(rim, 2.0);

            // Mix finale molto più bilanciato e morbido
            v_light4D = 0.2 + 0.7 * diff + rim * 0.7;

            // Specular locale più elegante
            vec3 viewDir3D = normalize(ubuf.u_cameraPos4D.xyz - pRot.xyz);
            vec3 H = normalize(L + viewDir3D);
            float specAngle = max(dot(N_local, H), 0.0);
            v_spec4D = pow(specAngle, 48.0) * 0.4;
    } else {
        v_light4D = 1.0;
        v_spec4D = 0.0;
    }

    v_pos = sceneViewPosition(finalPos3D);
    v_normal = sceneViewNormal(finalPos3D, finalNormal3D);
    v_texCoord = vec2(texCoord.x, 1.0 - texCoord.y);
    v_objPos = finalPos3D;
#ifndef S3_NATIVE
    // (Una superficie di S3 nella scena S3 non passa dalla stereografica del
    // preset: la sua w e' una coordinata dello spazio, e il tetto non c'e'.)
    if (ubuf.u_projMode == 2) v_stereoChord = vec2(stereoBeyondCap(pRot), length(finalPos3D));
#endif
    v_objNormal = finalNormal3D;

    vec4 pos = sceneClip(finalPos3D);
    passSpherical();
    v_panorama = g_panorama;

    // >>> FIX SFARFALLIO (Z-Fighting 4D Tie-Breaker) <<<
#ifdef CURVED
    pos = curvedDepthTieBreak(pos, pRot.w);
#else
    pos.z -= clamp(pRot.w, -1.0, 1.0) * 0.0005 * pos.w;
#endif

    pos += ubuf.u_dummyZero * 0.000001;
#ifdef HAS_WIRE_QUAD
    {
        const vec4 here = vertex;
        vertex = otherVertex;
        vec4 posOther = wireClipPosition();
        vertex = here;
        // UN ESTREMO DIETRO LA CAMERA (w <= 0): il segmento si taglia dove
        // attraversa il piano della camera, come fa la GPU con le linee native
        // (poi il piano vicino toglie il resto). Prima si buttava intero, e
        // nelle immagini scattate da dentro la superficie mancavano proprio le
        // linee piu' vicine. Tutti e due dietro: sparisce. Il taglio e'
        // lineare nel clip space, cioe' lungo il segmento vero.
        const float kCameraW = 0.0001;
        if (pos.w <= kCameraW && posOther.w <= kCameraW) {
            gl_Position = vec4(2.0, 2.0, 2.0, 1.0);
            return;
        }
        if (pos.w < kCameraW) {
            const float cutAt = (kCameraW - pos.w) / (posOther.w - pos.w);
            pos = mix(pos, posOther, cutAt);
#ifdef SPHERICAL
            // Anche il punto: g_sphericalPoint e' ora quello dell'altro estremo.
            v_sphericalPoint = mix(v_sphericalPoint, g_sphericalPoint, cutAt);
#endif
        }
        else if (posOther.w < kCameraW) posOther = mix(posOther, pos, (kCameraW - posOther.w) / (pos.w - posOther.w));
        const vec2 view = vec2(ubuf.u_wireViewW, ubuf.u_wireViewH);
        const vec2 here2 = pos.xy / pos.w * view * 0.5;
        const vec2 other2 = posOther.xy / posOther.w * view * 0.5;
        // Riferimento fisso A -> B, uguale per i due estremi del segmento.
        const vec2 sa = (along == 0) ? here2 : other2;
        const vec2 sb = (along == 0) ? other2 : here2;
        vec2 dir = sb - sa;
        const float len = length(dir);
        dir = (len > 0.0001) ? dir / len : vec2(1.0, 0.0);
        const vec2 nrm = vec2(-dir.y, dir.x);
        const float hw = ubuf.u_wireHalfWidth;
        const float e = hw + 1.0;   // un pixel in piu' per il bordo sfumato
        const float endSign = (along == 0) ? -1.0 : 1.0;
        const vec2 offsetPx = nrm * side * e + dir * endSign * e;
        gl_Position = vec4(pos.xy + offsetPx * 2.0 / view * pos.w, pos.z, pos.w);
        // Moltiplicati per w: il fragment divide per v_wireW (interpolazione
        // lineare sullo schermo, vedi la dichiarazione di v_wireDist).
        v_wireDist = vec4(side * e, (along == 0) ? -e : len + e, len, hw) * pos.w;
        v_wireW = pos.w;
        return;
    }
#endif
    gl_Position = pos;
}
