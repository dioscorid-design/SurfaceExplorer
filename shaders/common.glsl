// =========================================================
// LIBRERIA FUNZIONI GLOBALI (Disponibili in tutti gli script)
// =========================================================

const float PI  = 3.14159265359;
const float pi  = 3.14159265359;
const float TAU = 6.28318530718;
const float tau = 6.28318530718;
const float e   = 2.71828182846;

// --- DERIVATE IN PIXEL DELLO SCHERMO ---
// dFdx/dFdy/fwidth misurano in pixel del color buffer. Nelle catture a
// risoluzione fissa (immagine, video FBO) il buffer e' piu' grande della vista,
// e cio' che una texture misura in pixel -- le linee "larghe un pixel" della
// texture Wireframe, i bordi sfumati di un pixel -- restava di UN pixel
// dell'immagine: rispetto allo schermo piu' sottile, e l'immagine, vista alla
// stessa misura, molto piu' scura. Qui le derivate tornano in pixel dello
// SCHERMO: ubuf.u_mathParams2.w e' quanti pixel dell'immagine vale un pixel
// della vista, meno 1 (0 a schermo; vedi GLWidget::render). Nel corpo il nome e'
// quello della funzione vera: una macro non si espande dentro se stessa.
// Il codice dell'app non usa derivate: le macro valgono per le texture.
// Nel vertex non servono (le derivate esistono solo nel fragment) ma non
// disturbano: una macro mai usata non produce codice.
#define dFdx(x)   (dFdx(x) * (1.0 + ubuf.u_mathParams2.w))
#define dFdy(x)   (dFdy(x) * (1.0 + ubuf.u_mathParams2.w))
#define fwidth(x) (fwidth(x) * (1.0 + ubuf.u_mathParams2.w))

// --- SAFE POW ---
// pow() sicura per basi negative. In GLSL pow(x, y) è UNDEFINED per x < 0: su
// desktop/Metal spesso restituisce il valore corretto per esponenti interi, ma su
// Android (Mali/Adreno) restituisce NaN, facendo "esplodere" le mesh (es. il preset
// "Fresnel" usa pow(cos(u), 4) con cos(u) negativo su metà dominio). Calcoliamo su
// |base| e ripristiniamo il segno SOLO per esponenti dispari (per i pari il risultato
// è positivo). Il traduttore (GlslTranslator) riscrive ogni pow( utente in safePow(.
float safePow(float base, float expo) {
    if (base >= 0.0) return pow(base, expo);
    float r = pow(abs(base), expo);
    return (abs(mod(expo, 2.0) - 1.0) < 1.0e-4) ? -r : r;
}

// --- HASH FUNCTIONS ---
float sys_hash(float n) {
    return fract(sin(n) * 1e4);
}

float sys_hash(vec2 p) {
    return fract(1e4 * sin(17.0 * p.x + p.y * 0.1) * (0.1 + abs(sin(p.y * 13.0 + p.x))));
}

float sys_hash(vec3 p) {
    return fract(1e4 * sin(17.0 * p.x + p.y * 0.1 + p.z * 0.01) * (0.1 + abs(sin(p.y * 13.0 + p.x))));
}

// --- NOISE FUNCTIONS ---
float sys_noise(float x) {
    float i = floor(x);
    float f = fract(x);
    float u = f * f * (3.0 - 2.0 * f);
    return mix(sys_hash(i), sys_hash(i + 1.0), u);
}

float sys_noise(vec2 x) {
    vec2 i = floor(x);
    vec2 f = fract(x);
    float a = sys_hash(i);
    float b = sys_hash(i + vec2(1.0, 0.0));
    float c = sys_hash(i + vec2(0.0, 1.0));
    float d = sys_hash(i + vec2(1.0, 1.0));
    vec2 u = f * f * (3.0 - 2.0 * f);
    return mix(a, b, u.x) + (c - a) * u.y * (1.0 - u.x) + (d - b) * u.x * u.y;
}

float sys_noise(vec3 x) {
    const vec3 step = vec3(110, 241, 171);
    vec3 i = floor(x);
    vec3 f = fract(x);
    float n = dot(i, step);
    vec3 u = f * f * (3.0 - 2.0 * f);
    return mix(mix(mix( sys_hash(n + dot(step, vec3(0, 0, 0))), sys_hash(n + dot(step, vec3(1, 0, 0))), u.x),
                   mix( sys_hash(n + dot(step, vec3(0, 1, 0))), sys_hash(n + dot(step, vec3(1, 1, 0))), u.x), u.y),
               mix(mix( sys_hash(n + dot(step, vec3(0, 0, 1))), sys_hash(n + dot(step, vec3(1, 0, 1))), u.x),
                   mix( sys_hash(n + dot(step, vec3(0, 1, 1))), sys_hash(n + dot(step, vec3(1, 1, 1))), u.x), u.y), u.z);
}

// --- FRACTAL NOISE (1D/2D/3D to 1D) ---
float NoiseW(float x, float y, float z, float octaves_in, float lacunarity, float gain) {
    int octaves = int(octaves_in);
    float total = 0.0;
    float frequency = 1.0;
    float amplitude = 1.0;
    float maxAmplitude = 0.0;
    vec3 p = vec3(x, y, z);

    for (int i = 0; i < octaves; i++) {
        total += sys_noise(p * frequency) * amplitude;
        maxAmplitude += amplitude;
        amplitude *= gain;
        frequency *= lacunarity;
    }
    if (maxAmplitude > 0.0) return total / maxAmplitude;
    return total;
}

// --- PROFONDITA' IN H3, IN PROSPETTIVA (codice dell'app, non per gli script) ---
// Una sede sola per tutto cio' che in una scena H3 scrive profondita': mesh,
// tubi e bordo (surface.vert, hyperbolicClip), ray marching (hitDepth) e
// reticolo (GLWidget::createLatticePipeline). Devono combaciare, o salta
// l'occlusione fra loro.
// P e' il punto dell'iperboloide nel riferimento della camera. Sullo schermo
// va la carta di Klein, proj * P: x, y e w restano quelli, e le varying si
// interpolano ancora lineari nella carta, dove i triangoli sono geodetici.
// La PROFONDITA' no. In Klein vale tanh(d), d = distanza dalla camera, che
// tende a 1 come 1 - 2e^-2d: oltre ~7 raggi un passo del depth buffer a 24
// bit superava i due raggi, e la parte lontana di un toro grande era tutta
// z-fighting (scena 1 dell'utente, 2026-11-25; scenario scene-h3-depth).
// Qui la profondita' e' quella del punto dello STESSO raggio visivo a raggio di
// Klein d / (1 + d): vicino alla camera ~d come prima (stesso near), lontano
// tende a 1 solo come 1/d (a 10 raggi un passo vale ~1e-3 raggi), e il far
// (1.001) non lo raggiunge mai. Quel punto e' (P.xyz, W') con
// W' = sinh(d) (1 + d) / d; la riga w di una prospettiva non legge la quarta
// coordinata, quindi il suo clip.w e' lo stesso e basta prenderne la z.
// sinh(d) = |P.xyz| senza traboccare come in h3LogLength (ray marching): un
// punto lontano supera 1e19.
// Il prezzo: la profondita' non e' piu' lineare sul triangolo, lo e' a meno
// del secondo ordine nel lato, trascurabile alle maglie delle mesh.
vec4 hyperbolicPerspectiveClip(mat4 proj, vec4 P) {
    vec4 clip = proj * P;
    float m = max(abs(P.x), max(abs(P.y), abs(P.z)));
    if (m < 1.0e-20) return clip;
    float ln = length(P.xyz / m);
    float s = m * ln;
    float d = (s < 1.0e-3) ? s : ((s < 1.0e4) ? log(s + sqrt(s * s + 1.0)) : log(2.0) + log(s));
    clip.z = (proj * vec4(P.xyz, s / d * (1.0 + d))).z;
    return clip;
}

// --- PANORAMA 360 (codice dell'app, non per gli script) ---
// La terza proiezione delle superfici implicite (Projection, Panorama;
// GLWidget::panoramaView, decisione dell'utente del 2026-12-09): tutta la sfera
// delle direzioni attorno alla camera, equirettangolare come i panorami 360. Il
// centro della vista e' la direzione in cui la camera guarda; la longitudine va
// sulla larghezza, sempre 360 gradi, la latitudine in altezza con la stessa
// scala angolare: una finestra piu' larga di 2:1 taglia un poco i poli, una
// piu' stretta lascia il fondo sopra e sotto. Una sede sola per chi la disegna:
// i raggi del ray marching (raymarch_template.txt) e il cielo dello sfondo
// (GLWidget::createBackgroundFragmentShader).
// IL PIXEL DIVENTA DUE ANGOLI linearmente: lon = ndc.x * kx, lat = ndc.y * ky,
// ndc gia' riportato al centro della vista (meno lo spostamento di una
// cattura). kx e ky, i radianti per unita' NDC, li porta la proiezione, una
// prospettiva fittizia (GLWidget::panoramaFov): 1 / |P[0][0]| e 1 / |P[1][1]|.
// Oltre il giro (|lon| > pi) o oltre i poli (|lat| > pi/2) non c'e' direzione:
// li' il fondo.
bool panoramaOutside(vec2 lonLat) {
    return abs(lonLat.x) > PI || abs(lonLat.y) > 0.5 * PI;
}
// La direzione del pixel nel riferimento della camera (che guarda verso -Z,
// con Y in alto).
vec3 panoramaEyeDir(vec2 lonLat) {
    float c = cos(lonLat.y);
    return vec3(c * sin(lonLat.x), sin(lonLat.y), -c * cos(lonLat.x));
}
// La PROFONDITA' di un punto a distanza d dalla camera: quella che la
// prospettiva proj da' al punto alla stessa distanza sull'asse, come la vista
// da dentro di S3. Cresce con d in ogni direzione, anche dietro la camera, dove
// la prospettiva vera non vale; se ne usa solo la z (con la w).
vec4 panoramaDepthClip(mat4 proj, float d) {
    return proj * vec4(0.0, 0.0, -max(d, 1.0e-6), 1.0);
}
