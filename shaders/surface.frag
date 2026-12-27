#version 440

// --- INPUT DAL VERTEX SHADER ---
layout(location = 0) in vec3 v_pos;
layout(location = 1) in vec4 v_normal;
layout(location = 2) in vec2 v_texCoord;
layout(location = 3) in float v_light4D;
layout(location = 4) in float v_spec4D;
// Lato del bordo (0-3), -1 per tutto il resto (vedi surface.vert).
layout(location = 5) in float v_borderSide;
layout(location = 6) in float v_borderReach;
// Punto e normale nella scena prima della rotazione col mouse (texture
// globale, surfaceTextureColor).
layout(location = 7) in vec3 v_objPos;
layout(location = 8) in vec3 v_objNormal;
// Stereografica: flag "oltre il tetto" e distanza dall'origine del vertice
// (surface.vert, stereoS3), per scartare le corde.
layout(location = 10) in vec2 v_stereoChord;
// Scena S3 (surface.vert, sphericalClip): x la distanza lungo il raggio di
// luce, in raggi di curvatura, per la nebbia (sphericalFog); y, nella carta
// ortogonale, il lato della palla (< 0: l'altra semisfera, si scarta).
layout(location = 12) in vec2 v_spherical;
#ifdef SPHERICAL
// Da dentro, il punto di S3 nel riferimento della camera (sphericalAlong); con
// lui v_spherical.y e' l'immagine, 1 la diretta e 2 l'altra.
layout(location = 14) in vec4 v_sphericalPoint;
#endif
// PANORAMA 360 (surface.vert, panoramaClip): la longitudine nei tre tagli e la
// copia; vedi panoramaWrongCopy (GLWidget::panoramaFragmentShaderCode).
layout(location = 13) in vec4 v_panorama;
#ifdef HAS_WIRE_QUAD
// Posizione del pixel nel riferimento del segmento e meta' spessore, moltiplicati
// per il w del vertice; v_wireW e' quel w. Il quoziente e' l'interpolazione
// lineare sullo schermo (vedi surface.vert).
layout(location = 9) in vec4 v_wireDist;
layout(location = 11) in float v_wireW;
#endif

// --- OUTPUT ---
layout(location = 0) out vec4 FragColor;
#ifdef PEEL
// Depth peeling (GLWidget::renderPeelLayers): profondita' del frammento nello
// strato, e quella dello strato precedente da cui ripartire. Si tiene 1 - z: uno
// strato parte azzerato, cioe' piu' lontano di tutto, e un pixel dove uno strato non
// ha trovato niente resta finito (con z, 0 faceva ripartire da capo e ridisegnava le
// stesse facce). Vive solo in questa variante: il blocco SceneUBO non cambia.
layout(location = 1) out float PeelDepth;
layout(binding = 5) uniform sampler2D u_peelPrev;
#endif

#ifdef VOLUME_CROSSINGS
// IL VOLUME DENTRO UNA SUPERFICIE PARAMETRICA (glwidget_volume.cpp, kMeshLists):
// invece del colore, la distanza di OGNI frammento va nella lista del suo pixel
// (data: prima una testa per pixel, poi i nodi, distanza e successivo). Vive solo in
// questa variante: il blocco SceneUBO non cambia.
layout(std430, binding = 6) buffer VolCrossings { uint width; uint height; uint capacity; uint count; uint peak; uint data[]; } crossings;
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
    // Coda del blocco allineata a UboData (glwidget.h): std140 consente di
    // dichiarare un prefisso, non di saltare campi intermedi.
    int u_raySteps;
    float x_min;
    float x_max;
    float y_min;
    float y_max;
    float z_min;
    float z_max;
    // MULTI-MESH: indice della parte in corso di disegno (0 se mesh singola).
    float u_meshIndex;
    // 1 = nessuna immagine caricata: vedi _st_sampleChannel0 piu' sotto.
    int u_noImage;
    // Luce di riempimento dall'osservatore, 0 = spenta. Dichiarata qui per far
    // combaciare il blocco col vertex (regola Adreno): il ramo PARAMETRICO usa
    // gia' abs(dot(N,L)), quindi non ha il problema delle facce non illuminate
    // che questa luce risolve nel ray marching, e non la somma.
    float u_fillLight;
    // Spessore del guscio: usato solo dal ray marching, dichiarato qui per
    // tenere i due blocchi identici campo per campo.
    float u_shellThickness;
    // Scelta del marcher (0 = sphere tracing storico, 1 = ibrido): usata solo
    // dal ray marching, dichiarata qui per tenere i due blocchi identici campo
    // per campo (regola Adreno, vedi CLAUDE.md).
    float u_marcherMode;
    // Raggio del tubo: NON USATO QUI (lo usa il vertex), dichiarato per tenere
    // i due blocchi identici campo per campo (regola Adreno, vedi CLAUDE.md).
    float u_tubeRadius;
    // Raggio del bordo: NON USATO QUI (il tubo lo costruisce il vertex),
    // dichiarato per tenere i due blocchi identici (regola Adreno, CLAUDE.md).
    float u_borderRadius;
    // 1 nei blocchi del bordo: texture del bordo (getSceneColor) e niente
    // cutout.
    int u_isBorder;
    // Direzione della sezione del tubo: NON USATA QUI (la usa il vertex),
    // dichiarata per tenere i due blocchi identici campo per campo (regola
    // Adreno, vedi CLAUDE.md).
    float u_tubeRefX;
    float u_tubeRefY;
    float u_tubeRefZ;
    // Numero di copie (campo Meshes): NON USATO QUI, dichiarato per tenere i
    // due blocchi identici (regola Adreno).
    float u_meshCount;
    // Sezione trasportata dei tubi: NON USATI QUI (li leggono vertex e
    // compute), dichiarati per la regola Adreno. Ultimi campi di UboData.
    float u_tubeRings;
    float u_tubeFramesOn;
    float u_tubeFrameBlend;
    // Lati del bordo in comune con un'altra mesh: NON USATO QUI (lo legge il
    // vertex), dichiarato per la regola Adreno.
    float u_sharedEdgesOn;
    // 1 nei blocchi delle parti di una multimesh in ambito All: la texture e'
    // una sola su tutta la figura (surfaceTextureColor). Ultimo campo di
    // UboData.
    float u_globalTexture;
    // NON USATI QUI (il vertex li usa per le strisce del wireframe), ma il blocco
    // deve combaciare col vertex campo per campo (regola Adreno). Ultimi campi di
    // UboData.
    float u_wireHalfWidth;
    float u_wireViewW;
    float u_wireViewH;
    // La fascia di una cattura piu' larga della vista: NON USATO QUI (lo legge
    // il ray marching in stereografica), dichiarato per la regola Adreno.
    float u_captureVerticalScale;
    // Dove comincia la marcia del ray marching: NON USATO QUI (lo legge
    // raymarch_template.txt), dichiarato per la regola Adreno.
    float u_rayNear;
    // LA LUCE DELL'OGGETTO (selettore Lighting): 0 = Front, 1 = Side (le due
    // luci laterali del ray marching). In H3 e in S3 sempre 0.
    float u_lightStyle;
    // LA NEBBIA DELLA SCENA S3 (sphericalFog): rgb il colore, quello di fondo
    // della scena; a la densita' per raggio di curvatura (0 = niente). Ultimo
    // campo di UboData.
    vec4 u_fog;
} ubuf;

// --- PLACEHOLDER PER CODICE TEXTURE CUSTOM ---
%CUSTOM_CODE%

// --- PLACEHOLDER PER TAGLIO PARETI INTERNE (script dock, sezione CUTOUT) ---
// Fallback: nessun taglio (retrocompatibile con ogni preset che non la definisce).
%CUTOUT_CODE%

// COLORE DELLA TEXTURE nel punto. Di solito la texture sulle coordinate (u, v)
// della parte, 0..1 su ciascuna. TEXTURE GLOBALE (u_globalTexture: multimesh in
// ambito All): una sola su tutta la figura, proiettata dalla scena sui tre
// piani coordinati e mescolata secondo la normale (triplanare), alla scala del
// triplanare delle immagini in Ray Marching (0.5: si ripete ogni 2 unita'; lo
// zoom della vista 2D la regola). Il bordo resta sulle sue coordinate. Una sola
// chiamata alla texture, dentro il ciclo: tre chiamate scritte triplicherebbero
// il codice delle texture pesanti (Mali lo ricopia per ogni punto di chiamata).
// Il peso alla quarta potenza stringe le transizioni: dove una proiezione pesa
// quasi zero non si calcola.
vec3 surfaceTextureColor() {
    bool tri = ubuf.u_globalTexture > 0.5 && ubuf.u_isBorder == 0;
    vec3 w = vec3(1.0, 0.0, 0.0);
    if (tri) {
        vec3 a = abs(v_objNormal);
        a = a * a;
        a = a * a;
        float s = a.x + a.y + a.z;
        w = (s > 1.0e-12) ? a / s : vec3(0.0, 0.0, 1.0);
    }
    vec3 c = vec3(0.0);
    float sum = 0.0;
    for (int k = 0; k < 3; ++k) {
        float wk = (k == 0) ? w.x : ((k == 1) ? w.y : w.z);
        if (wk < 0.02) continue;
        vec2 uv = !tri ? v_texCoord
                : 0.5 * ((k == 0) ? v_objPos.yz : ((k == 1) ? v_objPos.xz : v_objPos.xy));
        c += wk * getCustomColor(uv);
        sum += wk;
    }
    return c / max(sum, 1.0e-12);
}

#ifdef HAS_BORDER
// TRATTI COPERTI DEL BORDO: dove l'orlo passa dentro un'altra mesh (le fasce
// dell'Octahedron Bands) il tubo non si disegna. Un texel per campione del lato
// (passata compute dei lati coperti, GLWidget::buildSharedEdgePipeline), letto
// alla posizione del frammento lungo il lato (v_texCoord.x). Un campione
// scoperto fra due coperti conta come coperto, come nel vertex.
// Il tubo prosegue per tre quarti del raggio dentro il tratto coperto
// (v_borderReach): dove due orli formano un angolo del contorno, un tubo
// tagliato proprio sull'asse dell'altro lasciava vuoto il cuneo esterno.
layout(binding = 4) uniform sampler2D u_sharedEdges;
const int SHARED_EDGE_SAMPLES = 256;   // = GLWidget::kSharedEdgeSamples

bool borderCoveredSample(int row, float s) {
    int m = clamp(int(floor(s * float(SHARED_EDGE_SAMPLES) + 0.5)), 0, SHARED_EDGE_SAMPLES);
    if (texelFetch(u_sharedEdges, ivec2(m, row), 0).x > 0.5) return true;
    return texelFetch(u_sharedEdges, ivec2(max(m - 1, 0), row), 0).x > 0.5
        && texelFetch(u_sharedEdges, ivec2(min(m + 1, SHARED_EDGE_SAMPLES), row), 0).x > 0.5;
}

bool borderFragmentCovered() {
    int side = int(floor(v_borderSide + 0.5));
    if (side < 0 || ubuf.u_sharedEdgesOn < 0.5) return false;
    int row = int(ubuf.u_meshIndex + 0.5) * 4 + side;
    float s = v_texCoord.x;
    return borderCoveredSample(row, s) && borderCoveredSample(row, s - v_borderReach)
        && borderCoveredSample(row, s + v_borderReach);
}
#endif

// LA NEBBIA DI S3 (richiesta dell'utente, 2026-12-01: lo sfondo dipinto in
// fondo al raggio non andava). In S3 non c'e' un infinito: ogni raggio di luce
// torna alla camera dopo 2 pi, e lo spazio e' pieno di una nebbia uniforme
// del colore di fondo della scena. La luce che arriva da un punto a distanza
// d lungo il raggio (sphericalAlong, da 0 a 2 pi in raggi: l'altra immagine sta
// oltre pi) ne passa la frazione exp(-densita' d), il resto e' nebbia: dice
// quanto e' lontano un oggetto, e vela l'altra immagine piu' della diretta.
// Un raggio che non incontra niente non finisce mai: e' tutto nebbia, cioe'
// il colore di fondo (GLWidget::render non dipinge lo sfondo in S3).
// Fuori da S3 e nelle viste da fuori (sphericalAlong = 0) niente.
#ifdef SPHERICAL
%S3_DEPTH_CODE%
// LA DISTANZA LUNGO IL RAGGIO, ESATTA NEL PIXEL (2026-12-27). Sul triangolo e'
// affine il punto di S3, non la sua distanza: interpolata fra i vertici
// (v_spherical.x) su un triangolo lungo che passa accanto alla camera era quella
// dei vertici lontani, e la parete finiva dietro a cio' che le sta oltre. Zero
// nelle viste da fuori.
float sphericalAlong() {
    if (ubuf.u_projMode != 1) return 0.0;
    return atan(length(v_sphericalPoint.xyz), v_sphericalPoint.w) + 3.14159265 * floor(v_spherical.y - 0.5);
}
#endif
vec3 sphericalFog(vec3 c) {
#ifdef SPHERICAL
    return mix(ubuf.u_fog.rgb, c, exp(-ubuf.u_fog.a * sphericalAlong()));
#else
    return c;
#endif
}

#ifdef VOLUME_CROSSINGS
// La distanza di un attraversamento, come la rilegge vol_crossingDepth
// (glwidget_volume.cpp). Nel Panorama la profondita' dello schermo (e' gia' la
// distanza), in R3 quella dell'occhio, esatta anche lontano. Nella scena curva, dal
// punto del modello in R^4 (v_pos ne e' la parte spaziale): da dentro la distanza
// lungo il raggio, in raggi; da fuori la profondita' del modello, e nel semispazio
// l'altezza sul pavimento.
float crossingDepth() {
#ifdef VOLUME_MAP
    return v_spherical.x;   // la mappa dell'interno (surface.vert, sphericalClip)
#endif
    if (ubuf.u_projMode == 3) return gl_FragCoord.z;
#if defined(HYPERBOLIC)
    float m = max(abs(v_pos.x), max(abs(v_pos.y), abs(v_pos.z)));
    if (ubuf.u_projMode == 1) {
        if (m < 1.0e-20) return 0.0;
        float ln = length(v_pos / m);
        return m * ln < 1.0e4 ? log(m * ln + sqrt(m * ln * m * ln + 1.0)) : log(2.0 * ln) + log(m);
    }
    float w = sqrt(1.0 + dot(v_pos, v_pos));
    if (ubuf.u_projMode == 2)
        return 1.0 / (v_pos.y > 0.0 ? (1.0 + v_pos.x * v_pos.x + v_pos.z * v_pos.z) / (w + v_pos.y) : w - v_pos.y);
    return -v_pos.z / (1.0 + w);
#elif defined(SPHERICAL)
    // Dai vertici, non sphericalAlong: due copie della stessa parete (Spheroid) viste
    // di striscio ne danno due valori quasi uguali, e il gas le riconosce; con quella
    // esatta si scostano di piu'. Davanti a una parete opaca il gas si ferma comunque
    // alla sua profondita' (gl_FragDepth).
    if (ubuf.u_projMode == 1) return v_spherical.x;
    return -v_pos.z;
#else
    return -v_pos.z;
#endif
}
#endif

// --- MAIN (LOGICA DI ILLUMINAZIONE CALIBRATA) ---
void main() {
    // PANORAMA 360: le copie per la cucitura dietro la camera (surface.vert,
    // panoramaClip; il test e' GLWidget::panoramaFragmentShaderCode).
    if (ubuf.u_projMode == 3 && panoramaWrongCopy(v_panorama)) discard;
    // STEREOGRAFICA, LE CORDE OLTRE IL TETTO (surface.vert, stereoS3). In un
    // triangolo che tocca la zona oltre il tetto, un frammento che sta sulla
    // sfera del tetto ha la distanza dall'origine dei suoi vertici; quello di
    // una corda (vertici in direzioni lontane) sta molto piu' dentro: si scarta.
    // 0.92 = i vertici distano piu' di ~46 gradi visti dall'origine. Vicino
    // all'origine il flag e' zero e non si scarta niente (li' un triangolo puo'
    // avere i vertici da parti opposte senza essere una corda).
    if (ubuf.u_projMode == 2 && v_stereoChord.x > 0.0 && length(v_objPos) < 0.92 * v_stereoChord.y) discard;
#ifdef SPHERICAL
    // S3, la carta ortogonale (surface.vert, sphericalClip): la parte di un
    // triangolo che sta nell'altra semisfera la disegna l'altra palla.
    if (v_spherical.y < 0.0) discard;
#endif
    // La profondita' del frammento: quella della rasterizzazione, e in S3 da
    // dentro quella esatta (sphericalAlong; lo spareggio 4D li' e' sempre zero).
    float windowDepth = gl_FragCoord.z;
#if defined(SPHERICAL) && !defined(VOLUME_CROSSINGS)
    if (ubuf.u_projMode == 1 && ubuf.u_isFlat == 0) windowDepth = sphericalWindowDepth(sphericalAlong());
    gl_FragDepth = windowDepth;
#endif
#ifdef PEEL
    {
        const float stored = 1.0 - windowDepth;
        if (stored >= texelFetch(u_peelPrev, ivec2(gl_FragCoord.xy), 0).r) discard;
        PeelDepth = stored;
    }
#endif
#ifdef HAS_BORDER
    if (ubuf.u_isBorder != 0 && borderFragmentCovered()) discard;
#endif

    if (ubuf.u_isFlat != 0) {
        vec3 texColor = getCustomColor(v_texCoord);
        FragColor = vec4(texColor, 1.0);
        return;
    }

#ifdef HAS_CUTOUT
    // Taglio pareti interne: stesso (u,v) usato da getRawPosition nel vertex,
    // ricostruito qui dal texCoord normalizzato (v_texCoord.y è invertito nel
    // vertex shader, vedi surface.vert). Iniettato SOLO se il preset definisce
    // una sezione //CUTOUT_BEGIN (vedi createFragmentShaderSource): costo zero
    // per ogni altra superficie, che non passa mai da questo branch.
    // Il bordo no: il suo v_texCoord sono le coordinate della sua texture
    // (lungo il lato, attorno al tubo), non i parametri della superficie.
    float _cutU = mix(ubuf.u_min, ubuf.u_max, v_texCoord.x);
    float _cutV = mix(ubuf.v_min, ubuf.v_max, 1.0 - v_texCoord.y);
    if (ubuf.u_isBorder == 0 && cutHere(_cutU, _cutV)) {
        discard;
    }
#endif

#ifdef VOLUME_CROSSINGS
    {
        const ivec2 px = ivec2(gl_FragCoord.xy);
        const uint at = atomicAdd(crossings.count, 1u);
        if (at < crossings.capacity) {
            const uint node = crossings.width * crossings.height + 2u * at;
            crossings.data[node] = floatBitsToUint(crossingDepth());
            crossings.data[node + 1u] = atomicExchange(crossings.data[uint(px.y) * crossings.width + uint(px.x)], at + 1u);
        }
        FragColor = vec4(0.0);
        return;
    }
#endif

    // Scompattiamo i parametri matematici
    // Scompattiamo i parametri matematici
    float A = ubuf.u_mathParams.x;
    float B = ubuf.u_mathParams.y;
    float C = ubuf.u_mathParams.z;
    float D = ubuf.u_mathParams2.x;
    float E = ubuf.u_mathParams2.y;
    float F = ubuf.u_mathParams2.z;
    float s = ubuf.u_mathParams.w;

    // Se siamo in modalità Wireframe (2) o Bordi (5), usa colore piatto senza luci
    if (ubuf.u_renderMode == 2 || ubuf.u_renderMode == 5) {
#ifdef HAS_WIRE_QUAD
        // Striscia del wireframe: copertura del pixel dalla distanza dal SEGMENTO
        // (estremi arrotondati, bordo sfumato).
        const vec4 wd = v_wireDist / v_wireW;
        const float beyond = max(max(-wd.y, wd.y - wd.z), 0.0);
        const float coverage = clamp(wd.w - length(vec2(wd.x, beyond)) + 0.5, 0.0, 1.0);
#ifdef WIRE_QUAD_DEPTH
        // Passata di sola profondita' (GLWidget::drawObject): il corpo della linea, non
        // il bordo sfumato, che coprirebbe le linee vicine.
        if (coverage < 0.5) discard;
#endif
        FragColor = vec4(sphericalFog(ubuf.color), ubuf.alpha * coverage);
#else
        FragColor = vec4(sphericalFog(ubuf.color), ubuf.alpha);
#endif
        return;
    }

    // --- 1. SETUP VETTORI CON SAFETY CHECKS ---
    vec3 N;

    // Usiamo sempre le normali interpolate dal Vertex Shader (Smooth Shading nativo)
    float lenN = length(v_normal.xyz);
    if (lenN > 0.0001) {
        N = normalize(v_normal.xyz);
    } else {
        N = vec3(0.0, 0.0, 1.0);
    }

#ifdef CUSTOM_MESH
    // Manteniamo il fix di orientamento visivo per le mesh custom
    if (dot(N, vec3(0.0, 0.0, 1.0)) < 0.0) {
        N = -N;
    }
#endif

    vec3 V;
    float lenPos = length(v_pos);
    if (lenPos > 0.0001) {
        V = normalize(-v_pos);     // Vista
    } else {
        V = vec3(0.0, 0.0, 1.0);
    }

    vec3 L = vec3(0.0, 0.0, 1.0);   // Luce frontale
    vec3 H = normalize(L + V);      // Vettore mediano
    float nDotL = dot(N, L);
    float nDotH = dot(N, H);
    // Normale e vista per le luci Side, nel riferimento della camera dove le
    // luci sono fisse. In R3 sono N e V; in H3 e in S3 la normale riportata
    // alla camera lungo il raggio (sotto).
    vec3 sideN = N;
    vec3 sideV = V;
#ifdef HYPERBOLIC
    // In H3 non ci sono direzioni parallele. La luce arriva lungo il
    // raggio che forma l'immagine, come la vista, quindi luce e vista sono la
    // stessa direzione e conta solo il coseno fra quel raggio e la normale.
    // v_pos e v_normal sono punto e normale (unitaria) sull'iperboloide, nel
    // riferimento della camera (surface.vert): il coseno si calcola li', senza
    // carte, preciso anche lontano dal centro degli oggetti.
    // Prospettiva: il raggio e' la geodetica verso la camera, coseno
    // -N.w / |P.xyz|. Verificato contro la geodetica (hyperbolic-test).
    // Ortogonale, la vista da fuori (surface.vert, hyperbolicClip): si guarda
    // il modello, la palla di Poincare' in R3, e la luce e' euclidea, frontale,
    // sulla sua superficie. Il riferimento e' quello della palla (guarda lungo
    // -z). La normale del modello e' l'immagine di N col differenziale della
    // carta x / (1 + w), conforme, quindi ancora perpendicolare alla
    // superficie: a meno di un fattore N.xyz - P.xyz N.w / (1 + P.w), con
    // P.w = sqrt(1 + |P.xyz|^2). Verificata con le differenze finite
    // (hyperbolic-test).
    // Il semispazio (u_projMode 2): lo stesso, con la carta (x, 1, z) / (w - y)
    // e l'asse di vista della camera inclinata (GLWidget::halfSpaceShaderCode).
    // LE LUCI SIDE (u_lightStyle 1) sono fisse nel riferimento della camera,
    // come in R3, e arrivano nel punto trasportate lungo il raggio. Il
    // trasporto e' un'isometria: invece delle luci si riporta alla camera la
    // normale. Lungo una geodetica la componente sulla tangente resta sulla
    // tangente e il resto non cambia: nel punto P la tangente del raggio,
    // lontano dalla camera, e' T = (P.w d, |P.xyz|), e N = a T + N_perp con
    // a = <N, T> (Minkowski); alla camera a d + N_perp. Nelle viste da fuori
    // la normale del modello nel riferimento di quella camera.
    if (ubuf.u_projMode == 2) {
        nDotL = halfSpaceViewCosine(ubuf.u_mvpMatrix, v_pos, v_normal);
        vec3 nh = halfSpaceVector(vec4(v_pos, sqrt(1.0 + dot(v_pos, v_pos))), v_normal);
        sideN = vec3(dot(nh, halfSpaceRight(ubuf.u_mvpMatrix)), dot(nh, halfSpaceUp(ubuf.u_mvpMatrix)),
                     dot(nh, halfSpaceBack(ubuf.u_mvpMatrix)));
        sideV = vec3(0.0, 0.0, 1.0);
    } else if (ubuf.u_projMode == 0) {
        vec3 nm = v_normal.xyz - v_pos * (v_normal.w / (1.0 + sqrt(1.0 + dot(v_pos, v_pos))));
        nDotL = nm.z / max(length(nm), 1.0e-12);
        sideN = nm;
        sideV = vec3(0.0, 0.0, 1.0);
    } else {
        float lp = max(length(v_pos), 1.0e-6);
        nDotL = -v_normal.w / lp;
        vec3 d = v_pos / lp;
        float nd = dot(v_normal.xyz, d);
        float a = sqrt(1.0 + dot(v_pos, v_pos)) * nd - v_normal.w * lp;
        sideN = v_normal.xyz + (a - nd) * d;
        sideV = -d;
    }
    sideN /= max(length(sideN), 1.0e-12);
    nDotH = nDotL;
#elif defined(SPHERICAL)
    // In S3 come in H3: la luce arriva lungo il raggio che forma l'immagine,
    // e conta solo il coseno fra quel raggio e la normale. Prospettiva: nel
    // punto P il raggio verso la camera e' (O - P.w P) / |P.xyz|, e il coseno
    // con N (tangente, <N,P> = 0) e' N.w / |P.xyz| (in H3 -N.w, Minkowski).
    // Nell'immagine 1 (l'altro arco del cerchio massimo) P e N sono cambiati
    // di segno, e il coseno con loro: si vede l'altro lato dell'oggetto.
    // Viste da fuori (Stereographic e Orthogonal): v_pos e v_normal sono gia'
    // il modello nella carta (surface.vert, sphericalViewNormalOf), luce
    // frontale.
    // Le luci Side come in H3: la normale riportata alla camera lungo il
    // raggio. Nel punto a distanza s la tangente del raggio e'
    // T = (cos s d, -sin s), con s quella vera (sphericalAlong, oltre pi
    // nell'immagine 1, dove P e N arrivano cambiati di segno: il trasporto
    // resta lo stesso, e la normale si gira tutta, cosa che a due facce non
    // conta).
    if (ubuf.u_projMode != 1) {
        nDotL = v_normal.z / max(length(v_normal.xyz), 1.0e-12);
        sideN = v_normal.xyz;
        sideV = vec3(0.0, 0.0, 1.0);
    } else {
        float lp = max(length(v_pos), 1.0e-6);
        nDotL = v_normal.w / lp;
        vec3 d = v_pos / lp;
        float nd = dot(v_normal.xyz, d);
        float along = sphericalAlong();
        float a = nd * cos(along) - v_normal.w * sin(along);
        sideN = v_normal.xyz + (a - nd) * d;
        sideV = -d;
    }
    sideN /= max(length(sideN), 1.0e-12);
    nDotH = nDotL;
#endif

    // --- 2. ILLUMINAZIONE DIFFUSA ---
    // Front (u_lightStyle 0): la luce frontale, 0.3 + 0.7 |coseno|.
    float diff = abs(nDotL);
    diff = 0.3 + 0.7 * diff;

    // --- 3. ILLUMINAZIONE SPECULARE (PHONG) CALIBRATA ---
    float spec = 0.0;
    if (ubuf.useSpecular != 0) {
        float specAngle = abs(nDotH);
        specAngle = clamp(specAngle, 0.0, 1.0);
        spec = pow(specAngle, 64.0);
        spec *= 0.3;
    }

    // LUCE DI RIEMPIMENTO dall'osservatore (slider Headlight, u_fillLight; 0 =
    // spenta): la stessa del ray marching (shadeSurface), a due facce. In H3 e
    // in S3 il coseno con la vista e' quello della luce lungo il raggio.
#if defined(HYPERBOLIC) || defined(SPHERICAL)
    float cosFill = abs(nDotL);
#else
    float cosFill = abs(dot(N, V));
#endif
    float diffFill = (0.65 * (cosFill * 0.5 + 0.5) + 0.35) * ubuf.u_fillLight;

    // Side (u_lightStyle 1): le due luci laterali del ray marching, fisse nel
    // riferimento della camera (raymarch_template.txt, shadeSurface), con lo
    // stesso ambiente 0.15 ma senza occlusione (una mesh non la calcola). A due
    // facce come la Front: la normale si gira verso chi guarda. Il riflesso del
    // Phong e' quello della luce principale. In H3 e in S3 sideN e sideV sono
    // normale e vista riportate alla camera (sopra).
    if (ubuf.u_lightStyle > 0.5) {
        vec3 Nf = dot(sideN, sideV) < 0.0 ? -sideN : sideN;
        vec3 mainL = normalize(vec3(1.0, 1.5, 1.0));
        vec3 backL = normalize(vec3(-1.0, -0.5, -2.0));
        float diffMain = max(dot(Nf, mainL), 0.0);
        diff = diffMain + max(dot(Nf, backL), 0.0) * 0.4 + 0.15;
        spec = 0.0;
        if (ubuf.useSpecular != 0 && diffMain > 0.0)
            spec = pow(max(dot(sideV, reflect(-mainL, Nf)), 0.0), 64.0) * 0.4;
    }
    diff += diffFill;

    // --- 4. MIX ILLUMINAZIONE 4D E SPECULARE ----
    // Applica l'intensità globale alla luce diffusa base
    float lightingMix = diff * ubuf.u_lightIntensity;

    if (ubuf.useSpecular != 0) {
        // Applica l'intensità globale anche alla componente speculare
        spec *= ubuf.u_lightIntensity;
    }

    if (ubuf.u_lightingMode > 0) {
        lightingMix *= v_light4D;

        spec *= 0.2;
        // Mantiene un lieve riflesso 3D per percepire il volume globale

        // Aggiunge la luce speculare nativa del 4D se il tasto Phong è premuto
        if (ubuf.useSpecular != 0) {
            // Anche la speculare 4D è soggetta allo slider della luce!
            spec += v_spec4D * 0.8 * ubuf.u_lightIntensity;
        }
    }

    // --- 5. COMPOSIZIONE COLORE ---
    vec3 finalRGB = ubuf.color;
    if (ubuf.useTexture != 0) {
        vec4 tex = vec4(surfaceTextureColor(), 1.0);
        finalRGB *= tex.rgb;
    }

    finalRGB *= lightingMix;
    finalRGB += vec3(spec);

    // ---> FIX: TONE MAPPING SOLO PER LUCI 4D <---
    // Applichiamo la protezione anti-bruciatura solo se siamo in Radial, Observer o Slice (u_lightingMode > 0)
    // così la modalità 3D base torna alla sua luminosità originale brillante!
    if (ubuf.u_lightingMode > 0) {
        finalRGB = vec3(1.0) - exp(-finalRGB * 1.5); // Portato a 1.5 per mantenere un po' più di luminosità
    }

    FragColor = vec4(sphericalFog(finalRGB), ubuf.alpha);
}
