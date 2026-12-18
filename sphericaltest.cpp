// sphericaltest.cpp - Test del nucleo matematico di S3 (sphericalspace.h).
// Programma a se' (niente finestra ne' GPU): lo compila la build dei test
// (build/Tests/spherical-test) e lo lancia ExC/Mac/Test/spherical-test.sh.
// Ogni verifica confronta il nucleo con una formula chiusa della geometria
// sferica; poi la doppia immagine (cio' che lo schermo disegnera'), la
// grandezza apparente oltre l'equatore, il reticolo {4,3,3} e la deriva della
// matrice della camera. Il gemello di hyperbolictest.cpp.
// Esce con 0 se tutte le verifiche passano, 1 altrimenti.

#include "sphericalspace.h"

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <map>
#include <random>
#include <string>
#include <vector>

using namespace S3;

namespace {

int g_failures = 0;

std::string format(const char *f, ...)
{
    char buf[512];
    va_list args;
    va_start(args, f);
    std::vsnprintf(buf, sizeof buf, f, args);
    va_end(args);
    return buf;
}

void check(bool ok, const std::string &what)
{
    std::printf("%s%s\n", ok ? "OK      " : "FALLITO ", what.c_str());
    if (!ok) ++g_failures;
}

void info(const std::string &what) { std::printf("        %s\n", what.c_str()); }

const double kPi = 3.14159265358979323846;
double degrees(double r) { return r * 180.0 / kPi; }

std::mt19937 g_rng(20261130);
double uniform(double a, double b) { return std::uniform_real_distribution<double>(a, b)(g_rng); }

Vec3 mul(const Vec3 &v, double s) { return {v.x * s, v.y * s, v.z * s}; }
Vec4 scale4(const Vec4 &a, double s) { return {a.x * s, a.y * s, a.z * s, a.w * s}; }
Vec4 add4(const Vec4 &a, const Vec4 &b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
Matrix scale4Matrix(const Matrix &m, double s)
{
    Matrix r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r.m[i][j] = m.m[i][j] * s;
    return r;
}
Vec3 sub(const Vec3 &a, const Vec3 &b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
Vec3 add3(const Vec3 &a, const Vec3 &b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
double dot3(const Vec3 &a, const Vec3 &b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
double len3(const Vec3 &v) { return std::sqrt(dot3(v, v)); }
Vec3 normalized(const Vec3 &v) { return mul(v, 1.0 / len3(v)); }
Vec3 spatial(const Vec4 &p) { return {p.x, p.y, p.z}; }
Vec3 cross(const Vec3 &a, const Vec3 &b)
{
    return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x};
}

Vec3 randomDir()
{
    std::normal_distribution<double> n(0.0, 1.0);
    return normalized({n(g_rng), n(g_rng), n(g_rng)});
}
Vec3 randomVec(double maxLen) { return mul(randomDir(), uniform(0.0, maxLen)); }
// Un punto qualunque di S3, uniforme.
Vec4 randomPoint()
{
    std::normal_distribution<double> n(0.0, 1.0);
    const Vec4 p = {n(g_rng), n(g_rng), n(g_rng), n(g_rng)};
    return scale4(p, 1.0 / std::sqrt(dot(p, p)));
}

Matrix randomIsometry(double maxDist)
{
    return rotation(randomDir(), uniform(-kPi, kPi)) * translation(randomVec(maxDist))
         * rotation(randomDir(), uniform(-kPi, kPi));
}

double diff(const Matrix &a, const Matrix &b)
{
    double worst = 0.0;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) worst = std::max(worst, std::abs(a.m[i][j] - b.m[i][j]));
    return worst;
}

// Le coordinate non superano 1: niente errore relativo come in H3.
double diff4(const Vec4 &a, const Vec4 &b)
{
    return std::max({std::abs(a.x - b.x), std::abs(a.y - b.y), std::abs(a.z - b.z), std::abs(a.w - b.w)});
}

double diff3(const Vec3 &a, const Vec3 &b) { return len3(sub(a, b)); }

// Gli angoli di un triangolo nei suoi vertici.
double angleSum(const Vec4 &a, const Vec4 &b, const Vec4 &c)
{
    return angleAt(a, b, c) + angleAt(b, c, a) + angleAt(c, a, b);
}

// La traslazione lungo la geodetica da x a y che porta x in y.
Matrix transvection(const Vec4 &x, const Vec4 &y)
{
    const Matrix tx = translationTo(x);
    return tx * translation(logAtOrigin(inverse(tx) * y)) * inverse(tx);
}

// Angolo di una rotazione attorno all'origine (blocco spaziale di r), da
// atan2(seno, coseno): preciso anche per angoli piccoli.
double rotationAngle(const Matrix &r)
{
    const double c = 0.5 * (r.m[0][0] + r.m[1][1] + r.m[2][2] - 1.0);
    const Vec3 axis = {r.m[2][1] - r.m[1][2], r.m[0][2] - r.m[2][0], r.m[1][0] - r.m[0][1]};
    return std::atan2(0.5 * len3(axis), c);
}

Matrix roundedToFloat(const Matrix &m)
{
    Matrix r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r.m[i][j] = double(float(m.m[i][j]));
    return r;
}

void testExpLog()
{
    double surface = 0.0, dist = 0.0, back = 0.0, period = 0.0;
    for (double r : {1e-7, 0.3, 1.5, 2.5, 3.1})
        for (int i = 0; i < 20; ++i) {
            const Vec3 u = randomDir();
            const Vec3 v = mul(u, r);
            const Vec4 p = expAtOrigin(v);
            surface = std::max(surface, std::abs(dot(p, p) - 1.0));
            dist = std::max(dist, std::abs(distance(origin(), p) - r) / r);
            back = std::max(back, diff3(logAtOrigin(p), v) / r);
            period = std::max(period, diff4(expAtOrigin(mul(u, r + 2.0 * kPi)), p));
        }
    check(surface < 1e-15, format("exp: il punto sta sulla sfera (100 punti fino a distanza 3.1, errore %.1e)", surface));
    check(dist < 1e-12, format("exp: il punto dista |v| dall'origine (errore relativo %.1e)", dist));
    check(back < 1e-12, format("log(exp(v)) = v fino a pi (errore relativo %.1e)", back));
    check(period < 1e-14, format("exp e' periodica: |v| e |v| + 2 pi danno lo stesso punto (errore %.1e)", period));
    // Oltre pi si arriva dall'altro lato: il log da' la direzione opposta.
    const Vec3 u = randomDir();
    const Vec3 beyond = logAtOrigin(expAtOrigin(mul(u, 4.0)));
    check(diff3(beyond, mul(u, 4.0 - 2.0 * kPi)) < 1e-12,
          "exp a distanza 4 (oltre pi): il log da' la direzione opposta, a 2 pi - 4");
}

void testIsometries()
{
    double rot = 0.0, tra = 0.0, fixes = 0.0, image = 0.0, undo = 0.0, inv = 0.0, add = 0.0, full = 0.0;
    for (int i = 0; i < 50; ++i) {
        const Matrix r = rotation(randomDir(), uniform(-kPi, kPi));
        rot = std::max(rot, isometryError(r));
        fixes = std::max(fixes, diff4(r * origin(), origin()));

        const Vec3 v = randomVec(3.0);
        const Matrix t = translation(v);
        tra = std::max(tra, isometryError(t));
        image = std::max(image, diff4(t * origin(), expAtOrigin(v)));
        undo = std::max(undo, diff(t * translation(mul(v, -1.0)), Matrix::identity()));

        const Matrix m = randomIsometry(3.0) * randomIsometry(3.0);
        inv = std::max(inv, diff(inverse(m) * m, Matrix::identity()));

        const Vec3 u = randomDir();
        const double a = uniform(-3.0, 3.0), b = uniform(-3.0, 3.0);
        add = std::max(add, diff(translation(mul(u, a)) * translation(mul(u, b)), translation(mul(u, a + b))));
        full = std::max(full, diff(translation(mul(u, 2.0 * kPi)), Matrix::identity()));
    }
    check(rot < 1e-15 && fixes < 1e-15, format("rotazioni: isometrie che fissano l'origine (errore %.1e)", rot));
    check(tra < 1e-15, format("traslazioni fino a distanza 3: isometrie (errore %.1e)", tra));
    check(image < 1e-15, format("la traslazione di v porta l'origine in exp(v) (errore %.1e)", image));
    check(undo < 1e-15, format("la traslazione di -v annulla quella di v (errore %.1e)", undo));
    check(inv < 1e-14, format("inversa: M^T * M = I (errore %.1e)", inv));
    check(add < 1e-14, format("traslazioni lungo la stessa geodetica si sommano (errore %.1e)", add));
    check(full < 1e-14, format("la traslazione di 2 pi e' l'identita': il giro dello spazio (errore %.1e)", full));

    // translationTo anche vicino all'antipodo dell'origine, e nell'antipodo.
    double to = 0.0;
    for (int i = 0; i < 50; ++i) {
        const Vec4 p = i < 25 ? randomPoint() : expAtOrigin(mul(randomDir(), kPi - std::pow(10.0, -i / 3.0)));
        const Matrix t = translationTo(p);
        to = std::max({to, diff4(t * origin(), p), isometryError(t)});
    }
    const Matrix anti = translationTo(scale4(origin(), -1.0));
    to = std::max({to, diff4(anti * origin(), scale4(origin(), -1.0)), isometryError(anti)});
    check(to < 1e-15, format("translationTo porta l'origine nel punto, anche vicino all'antipodo e nell'antipodo (errore %.1e)",
                             to));
}

void testDistanceInvariance()
{
    double worst = 0.0;
    for (int i = 0; i < 200; ++i) {
        const Vec4 p = randomPoint(), q = randomPoint();
        const Matrix m = randomIsometry(3.0);
        worst = std::max(worst, std::abs(distance(m * p, m * q) - distance(p, q)));
    }
    check(worst < 1e-14, format("le isometrie conservano le distanze (200 coppie, errore %.1e)", worst));
}

void testCharts()
{
    double gnomonic = 0.0, stereo = 0.0, relation = 0.0;
    for (int i = 0; i < 100; ++i) {
        const Vec4 p = expAtOrigin(randomVec(1.5));   // w > 0, nella carta gnomonica
        gnomonic = std::max(gnomonic, diff4(fromGnomonic(toGnomonic(p)), p));
        const Vec4 q = randomPoint();
        stereo = std::max(stereo, diff4(fromStereographic(toStereographic(q)), q));
        const Vec3 b = toStereographic(p);
        const Vec3 k = toGnomonic(p);
        relation = std::max(relation, diff3(k, mul(b, 2.0 / (1.0 - dot3(b, b)))) / std::max(1.0, len3(k)));
    }
    check(gnomonic < 1e-14 && stereo < 1e-12,
          format("carte gnomonica e stereografica: andata e ritorno (errore %.1e, %.1e)", gnomonic, stereo));
    check(relation < 1e-13, format("gnomonica = 2 S / (1 - |S|^2) (errore relativo %.1e)", relation));

    // Una geodetica che non passa per l'origine: dritta nella gnomonica, curva
    // nella stereografica.
    double gnomonicBend = 0.0, stereoBend = 0.0;
    for (int i = 0; i < 20; ++i) {
        const Matrix m = translation(mul(randomDir(), uniform(0.3, 0.8))) * rotation(randomDir(), 1.0);
        Vec3 k[4], b[4];
        const double s[4] = {-0.6, -0.2, 0.3, 0.7};
        for (int j = 0; j < 4; ++j) {
            const Vec4 g = m * expAtOrigin({s[j], 0.0, 0.0});
            k[j] = toGnomonic(g);
            b[j] = toStereographic(g);
        }
        for (int j = 2; j < 4; ++j) {
            const Vec3 ka = sub(k[1], k[0]), kb = sub(k[j], k[0]);
            const Vec3 ba = sub(b[1], b[0]), bb = sub(b[j], b[0]);
            gnomonicBend = std::max(gnomonicBend, len3(cross(ka, kb)) / (len3(ka) * len3(kb)));
            stereoBend = std::max(stereoBend, len3(cross(ba, bb)) / (len3(ba) * len3(bb)));
        }
    }
    check(gnomonicBend < 1e-12, format("gnomonica: i punti di una geodetica sono allineati (seno %.1e)", gnomonicBend));
    info(format("nella stereografica la stessa geodetica e' un arco (seno fino a %.2f)", stereoBend));
}

void testEquilateralTriangles()
{
    // Lato a, angolo alpha con cos(alpha) = cos a / (1 + cos a). Si costruisce
    // con due lati e l'angolo in A; il terzo lato e gli altri due angoli devono
    // tornare da soli.
    double side = 0.0, angles = 0.0;
    for (double a : {0.5, 1.0, 1.5, 2.0}) {
        const double alpha = std::acos(std::cos(a) / (1.0 + std::cos(a)));
        const Vec4 A = origin();
        const Vec4 B = expAtOrigin({a, 0.0, 0.0});
        const Vec4 C = expAtOrigin({a * std::cos(alpha), a * std::sin(alpha), 0.0});
        side = std::max(side, std::abs(distance(B, C) - a) / a);
        angles = std::max({angles, std::abs(angleAt(B, C, A) - alpha), std::abs(angleAt(C, A, B) - alpha)});
        info(format("triangolo equilatero di lato %.1f: angoli di %.2f gradi, somma %.2f (180 nel piano)",
                    a, degrees(alpha), degrees(angleSum(A, B, C))));
    }
    check(side < 1e-12 && angles < 1e-12,
          format("triangoli equilateri: terzo lato e angoli dalla formula chiusa (errore %.1e, %.1e)", side, angles));
}

void testHolonomy()
{
    // Gauss-Bonnet: chi gira un triangolo geodetico trasportando una direzione
    // torna ruotato di un angolo pari all'area = somma degli angoli - pi (in
    // H3 e' il contrario). Le traslazioni lungo i lati SONO il trasporto parallelo.
    double fixes = 0.0, angle = 0.0;
    for (int i = 0; i < 20; ++i) {
        const Vec4 A = expAtOrigin(randomVec(0.8)), B = expAtOrigin(randomVec(0.8)), C = expAtOrigin(randomVec(0.8));
        const Matrix loop = transvection(C, A) * transvection(B, C) * transvection(A, B);
        const Matrix atOrigin = inverse(translationTo(A)) * loop * translationTo(A);
        fixes = std::max(fixes, diff4(loop * A, A));
        const double turned = rotationAngle(atOrigin);
        const double excess = angleSum(A, B, C) - kPi;
        angle = std::max(angle, std::abs(turned - excess));
        if (i == 0)
            info(format("giro di un triangolo con angoli %.1f + %.1f + %.1f gradi: si torna ruotati di %.2f gradi",
                        degrees(angleAt(A, B, C)), degrees(angleAt(B, C, A)), degrees(angleAt(C, A, B)),
                        degrees(turned)));
    }
    check(fixes < 1e-14, format("il giro A -> B -> C -> A riporta in A (errore %.1e)", fixes));
    check(angle < 1e-12, format("rotazione del giro = somma degli angoli - 180 gradi (20 triangoli, errore %.1e)", angle));
}

void testDoubleImage()
{
    // Il raggio dalla camera nell'origine in direzione u arriva in exp(t u) a
    // distanza t, da 0 a 2 pi. Quel punto, disegnato con le due immagini: una
    // sta nella direzione u alla distanza t, l'altra nella direzione opposta a
    // 2 pi - t (la luce che fa l'altro arco).
    double direction = 0.0, depth = 0.0, other = 0.0;
    int oneEach = 0;
    for (int i = 0; i < 400; ++i) {
        const Vec3 u = randomDir();
        const double t = uniform(1e-3, 2.0 * kPi - 1e-3);
        const Vec4 p = expAtOrigin(mul(u, t));
        int along = -1;
        for (int image = 0; image < 2; ++image)
            if (dot3(spatial(drawnPoint(p, image)), u) > 0.0) along = image;
        const bool exactlyOne = dot3(spatial(drawnPoint(p, 0)), u) * dot3(spatial(drawnPoint(p, 1)), u) < 0.0;
        if (exactlyOne && along == (t < kPi ? 0 : 1)) ++oneEach;
        direction = std::max(direction, diff3(normalized(spatial(drawnPoint(p, along))), u));
        depth = std::max(depth, std::abs(imageDistance(p, along) - t));
        other = std::max(other, std::abs(imageDistance(p, 1 - along) - (2.0 * kPi - t)));
    }
    check(oneEach == 400, format("ogni punto di un raggio: una sola immagine nella sua direzione, la 0 entro pi, "
                                 "la 1 oltre (%d/400)", oneEach));
    check(direction < 1e-12 && depth < 1e-12 && other < 1e-12,
          format("l'immagine nella direzione del raggio ha la profondita' del raggio, l'altra 2 pi meno "
                 "(errore %.1e, %.1e, %.1e)", direction, depth, other));

    // Al contrario: da ogni immagine (direzione e distanza) si torna al punto.
    double back = 0.0;
    for (int i = 0; i < 200; ++i) {
        const Vec4 p = randomPoint();
        for (int image = 0; image < 2; ++image) {
            const Vec3 dir = normalized(spatial(drawnPoint(p, image)));
            back = std::max(back, diff4(expAtOrigin(mul(dir, imageDistance(p, image))), p));
        }
    }
    check(back < 1e-14, format("exp(profondita' * direzione) di ciascuna immagine torna al punto (errore %.1e)", back));
    check(isometryError(Matrix{{{-1, 0, 0, 0}, {0, -1, 0, 0}, {0, 0, -1, 0}, {0, 0, 0, -1}}}) == 0.0,
          "-I e' un'isometria: l'immagine 1 si disegna con la matrice cambiata di segno");
}

void testApparentSize()
{
    // Una sfera di raggio rho col centro a distanza s si vede sotto un angolo
    // alpha con sin(alpha) = sin(rho) / sin(s): oltre l'equatore (s > pi / 2)
    // smette di rimpicciolire e ricresce, e quando contiene l'antipodo della
    // camera (s > pi - rho) riempie il cielo. Qui il bordo vero: i punti della
    // sfera nel piano xy, il piu' lontano dal centro visto dall'origine.
    const double rho = 0.3;
    double worst = 0.0;
    for (double s : {0.5, 1.0, kPi / 2.0, 2.0, 2.6, 2.8}) {
        const Matrix t = translation({s, 0.0, 0.0});
        const Vec4 center = t * origin();
        double widest = 0.0;
        const int n = 200000;
        for (int k = 0; k < n; ++k) {
            const double phi = 2.0 * kPi * k / n;
            const Vec4 q = t * expAtOrigin({rho * std::cos(phi), rho * std::sin(phi), 0.0});
            widest = std::max(widest, angleAt(origin(), center, q));
        }
        const double alpha = std::asin(std::sin(rho) / std::sin(s));
        worst = std::max(worst, std::abs(widest - alpha));
        info(format("sfera di raggio %.1f a distanza %.2f: larga %.1f gradi (in R3 %.1f)",
                    rho, s, degrees(2.0 * alpha), degrees(2.0 * std::asin(rho / s))));
    }
    info(format("oltre distanza %.2f (pi - raggio) contiene l'antipodo e riempie il cielo", kPi - rho));
    check(worst < 1e-8, format("grandezza apparente: sin(alpha) = sin(raggio) / sin(distanza) (errore %.1e)", worst));
}

void testHoneycomb()
{
    // L'angolo diedro del cubo centrale, dalle normali delle facce x = a e y = a.
    const double a = honeycomb433HalfSide();
    const double dihedral = std::acos(-a * a / (1.0 + a * a));
    check(std::abs(dihedral - 2.0 * kPi / 3.0) < 1e-15,
          format("{4,3,3}: cubo centrale [-%.0f, %.0f]^3 nella carta gnomonica, angolo diedro di %.10f gradi",
                 a, a, degrees(dihedral)));
    check(std::abs(honeycomb433EdgeLength() - kPi / 3.0) < 1e-15,
          format("{4,3,3}: lato di 60 gradi (%.15f raggi)", honeycomb433EdgeLength()));

    double reflections = 0.0;
    for (int f = 0; f < 6; ++f) {
        const Matrix r = honeycomb433Reflection(f);
        reflections = std::max({reflections, isometryError(r), diff(r * r, Matrix::identity())});
    }
    check(reflections < 1e-15, format("riflessioni nelle facce: isometrie, e due volte la stessa e' l'identita' (errore %.1e)",
                                      reflections));

    const Honeycomb h = honeycomb433();
    check(h.cells.size() == 8 && h.vertices.size() == 16 && h.edges.size() == 32,
          format("{4,3,3}: %zu celle, %zu vertici, %zu spigoli (l'ipercubo: 8, 16, 32)", h.cells.size(),
                 h.vertices.size(), h.edges.size()));

    // I centri sono +-e_i, i vertici (+-1, +-1, +-1, +-1) / 2: l'ipercubo di R^4.
    double centers = 0.0, vertices = 0.0;
    for (const Matrix &g : h.cells) {
        const Vec4 c = g * origin();
        const double m = std::max({std::abs(c.x), std::abs(c.y), std::abs(c.z), std::abs(c.w)});
        centers = std::max(centers, std::abs(m - 1.0));
    }
    for (const Vec4 &v : h.vertices)
        vertices = std::max({vertices, std::abs(std::abs(v.x) - 0.5), std::abs(std::abs(v.y) - 0.5),
                             std::abs(std::abs(v.z) - 0.5), std::abs(std::abs(v.w) - 0.5)});
    check(centers < 1e-14 && vertices < 1e-14,
          format("centri delle celle in +-e_i, vertici in (+-1, +-1, +-1, +-1) / 2 (errore %.1e, %.1e)", centers, vertices));

    double side = 0.0;
    for (const auto &e : h.edges) side = std::max(side, std::abs(distance(h.vertices[e.first], h.vertices[e.second]) - kPi / 3.0));

    // Quante celle attorno a ogni spigolo (3, angolo diedro di 120 gradi) e a
    // ogni vertice (4): ogni cella coi suoi otto vertici e dodici spigoli.
    Vec4 cubeVertices[8];
    for (int v = 0; v < 8; ++v)
        cubeVertices[v] = fromGnomonic({(v & 1) ? a : -a, (v & 2) ? a : -a, (v & 4) ? a : -a});
    auto indexOf = [&](const Vec4 &p) {
        for (size_t k = 0; k < h.vertices.size(); ++k)
            if (distance(h.vertices[k], p) < 1e-9) return int(k);
        return -1;
    };
    std::map<std::pair<int, int>, int> cellsAroundEdge;
    std::vector<int> cellsAroundVertex(h.vertices.size(), 0);
    bool allFound = true;
    for (const Matrix &g : h.cells) {
        int idx[8];
        for (int v = 0; v < 8; ++v) {
            idx[v] = indexOf(g * cubeVertices[v]);
            if (idx[v] < 0) { allFound = false; idx[v] = 0; }
            ++cellsAroundVertex[idx[v]];
        }
        for (int v = 0; v < 8; ++v)
            for (int bit = 1; bit < 8; bit <<= 1)
                if (!(v & bit)) ++cellsAroundEdge[{std::min(idx[v], idx[v | bit]), std::max(idx[v], idx[v | bit])}];
    }
    int edgesOk = 0, verticesOk = 0;
    for (const auto &e : h.edges) edgesOk += cellsAroundEdge[e] == 3;
    for (int c : cellsAroundVertex) verticesOk += c == 4;
    check(allFound && edgesOk == 32 && verticesOk == 16 && side < 1e-14,
          format("{4,3,3}: 3 cubi attorno a ogni spigolo (%d/32), 4 attorno a ogni vertice (%d/16), "
                 "spigoli tutti uguali (scarto %.1e)", edgesOk, verticesOk, side));

    // Le otto celle riempiono S3 senza sovrapporsi: ogni punto in una sola
    // (coordinate gnomoniche nel riferimento della cella entro a, con w > 0).
    int tiled = 0;
    for (int i = 0; i < 2000; ++i) {
        const Vec4 p = randomPoint();
        int inside = 0;
        for (const Matrix &g : h.cells) {
            const Vec4 q = inverse(g) * p;
            if (q.w <= 0.0) continue;
            const Vec3 k = toGnomonic(q);
            inside += std::max({std::abs(k.x), std::abs(k.y), std::abs(k.z)}) <= a;
        }
        tiled += inside == 1;
    }
    check(tiled == 2000, format("le otto celle riempiono S3: ogni punto in una sola (%d/2000)", tiled));

    // Il riferimento di uno spigolo (il disegno a istanze): l'origine in un
    // estremo, l'asse z sull'altro, alla distanza del lato; un'isometria.
    double frameError = 0.0;
    for (const auto &e : h.edges) {
        const Matrix f = frameTowards(h.vertices[e.first], h.vertices[e.second]);
        frameError = std::max({frameError, diff4(f * origin(), h.vertices[e.first]),
                               diff4(f * expAtOrigin({0.0, 0.0, honeycomb433EdgeLength()}), h.vertices[e.second]),
                               isometryError(f)});
    }
    check(frameError < 1e-14, format("riferimento degli spigoli: un estremo nell'origine, l'altro sull'asse z (errore %.1e)",
                                     frameError));
}

// I QUATTRO RETICOLI REGOLARI (regularLattice): conteggi, spigoli uguali,
// gradi dei vertici, la cella centrale nell'origine; le suddivisioni coi
// conteggi delle formule (punti e spigoli sulle facce in comune contati una
// volta: un errore li' li conterebbe due volte).
void testRegularLattices()
{
    struct Expect { Tiling t; const char *name; int vertices, edges, cells, degree, perCell; };
    const Expect all[] = {{Tiling::Cubes8, "{4,3,3}", 16, 32, 8, 4, 8},
                          {Tiling::Octahedra24, "{3,4,3}", 24, 96, 24, 8, 6},
                          {Tiling::Dodecahedra120, "{5,3,3}", 600, 1200, 120, 4, 20},
                          {Tiling::Tetrahedra600, "{3,3,5}", 120, 720, 600, 12, 4}};
    for (const Expect &e : all) {
        const Lattice l = regularLattice(e.t);
        double shortest = 10.0, longest = 0.0, onSphere = 0.0;
        std::vector<int> degree(l.vertices.size(), 0);
        for (const auto &[a, b] : l.edges) {
            const double d = distance(l.vertices[size_t(a)], l.vertices[size_t(b)]);
            shortest = std::min(shortest, d);
            longest = std::max(longest, d);
            ++degree[size_t(a)];
            ++degree[size_t(b)];
        }
        for (const Vec4 &v : l.vertices) onSphere = std::max(onSphere, std::abs(dot(v, v) - 1.0));
        const bool regular = std::all_of(degree.begin(), degree.end(), [&](int d) { return d == e.degree; });
        // La cella centrale: i vertici piu' vicini all'origine, tutti alla
        // stessa distanza, sono quelli di una cella.
        double nearest = 10.0;
        for (const Vec4 &v : l.vertices) nearest = std::min(nearest, distance(origin(), v));
        int around = 0;
        for (const Vec4 &v : l.vertices)
            if (distance(origin(), v) < nearest + 1e-9) ++around;
        check(int(l.vertices.size()) == e.vertices && int(l.edges.size()) == e.edges && l.cells == e.cells && regular
                  && longest - shortest < 1e-12 && onSphere < 1e-15 && around == e.perCell,
              format("%s: %d vertici, %d spigoli lunghi %.6f, %d celle, %d spigoli per vertice, la cella centrale "
                     "attorno all'origine (%d vertici a %.6f)",
                     e.name, int(l.vertices.size()), int(l.edges.size()), shortest, l.cells, e.degree, around, nearest));
    }
    check(std::abs(distance(regularLattice(Tiling::Cubes8).vertices[0], regularLattice(Tiling::Cubes8).vertices[1])
                   - honeycomb433EdgeLength()) < 1e-15
              && regularLattice(Tiling::Cubes8).vertices.size() == honeycomb433().vertices.size(),
          "il {4,3,3} di regularLattice e' quello di honeycomb433");

    // Le suddivisioni: n parti per spigolo.
    const auto choose = [](int n, int k) {
        double r = 1.0;
        for (int i = 0; i < k; ++i) r = r * double(n - i) / double(i + 1);
        return n < k ? 0 : int(std::lround(r));
    };
    const auto ratio = [](const Lattice &l) {
        double shortest = 10.0, longest = 0.0;
        for (const auto &[a, b] : l.edges) {
            const double d = distance(l.vertices[size_t(a)], l.vertices[size_t(b)]);
            shortest = std::min(shortest, d);
            longest = std::max(longest, d);
        }
        return shortest > 1e-6 ? longest / shortest : 1e9;
    };
    bool cubes = true, tetrahedra = true, octahedra = true;
    double cubeRatio = 0.0, tetraRatio = 0.0, octaRatio = 0.0;
    for (int n = 2; n <= 6; ++n) {
        // Cubi: i punti sui vertici, dentro gli spigoli, le facce, le celle; gli
        // spigoli sui 32 spigoli, nelle 24 facce (2n(n-1)), negli 8 cubi (3n(n-1)^2).
        const Lattice c = regularLattice(Tiling::Cubes8, n);
        const int cv = 16 + 32 * (n - 1) + 24 * (n - 1) * (n - 1) + 8 * (n - 1) * (n - 1) * (n - 1);
        const int ce = 32 * n + 24 * 2 * n * (n - 1) + 8 * 3 * n * (n - 1) * (n - 1);
        cubes = cubes && int(c.vertices.size()) == cv && int(c.edges.size()) == ce;
        cubeRatio = std::max(cubeRatio, ratio(c));
        if (n > 4) continue;
        // Tetraedri (600-cell): 720 spigoli, 1200 triangoli, 600 tetraedri.
        // Spigoli: n per spigolo, 3 n (n-1) / 2 dentro ogni triangolo, e dentro
        // ogni tetraedro i 6 C(n+2, 3) del tetraedro diviso meno quelli sul bordo.
        const Lattice t = regularLattice(Tiling::Tetrahedra600, n);
        const int tv = 120 + 720 * (n - 1) + 1200 * choose(n - 1, 2) + 600 * choose(n - 1, 3);
        const int faceEdges = 3 * n * (n - 1) / 2;
        const int te = 720 * n + 1200 * faceEdges + 600 * (6 * choose(n + 2, 3) - 6 * n - 4 * faceEdges);
        tetrahedra = tetrahedra && int(t.vertices.size()) == tv && int(t.edges.size()) == te;
        tetraRatio = std::max(tetraRatio, ratio(t));
        // Ottaedri (24-cell): 96 spigoli, 96 triangoli, 24 ottaedri; dentro
        // l'ottaedro i punti con |x|+|y|+|z| = k < n della parita' di n (4 k^2 + 2
        // per k > 0, 1 per k = 0).
        const Lattice o = regularLattice(Tiling::Octahedra24, n);
        int inside = 0;
        for (int k = n - 2; k >= 0; k -= 2) inside += k == 0 ? 1 : 4 * k * k + 2;
        const int ov = 24 + 96 * (n - 1) + 96 * choose(n - 1, 2) + 24 * inside;
        octahedra = octahedra && int(o.vertices.size()) == ov;
        octaRatio = std::max(octaRatio, ratio(o));
        info(format("n = %d: cubi %d spigoli, ottaedri %d, tetraedri %d", n, int(c.edges.size()), int(o.edges.size()),
                    int(t.edges.size())));
    }
    check(cubes && cubeRatio < 2.5,
          format("cubi divisi (n = 2..6): punti e spigoli delle formule, spigoli fra 1 e %.2f volte il piu' corto",
                 cubeRatio));
    check(tetrahedra && tetraRatio < 2.5,
          format("tetraedri divisi (n = 2..4): punti e spigoli delle formule, spigoli fra 1 e %.2f volte il piu' corto",
                 tetraRatio));
    check(octahedra && octaRatio < 2.5,
          format("ottaedri divisi (n = 2..4): punti della formula, spigoli fra 1 e %.2f volte il piu' corto", octaRatio));
    const Lattice d = regularLattice(Tiling::Dodecahedra120, 4);
    check(!tilingSubdivides(Tiling::Dodecahedra120) && d.edges.size() == 1200,
          "i dodecaedri non si dividono: con n = 4 restano i 1200 spigoli del {5,3,3}");
}

// LE FORMULE DEGLI SHADER (surface.vert e surface.frag, ramo SPHERICAL),
// rifatte qui in double con gli stessi passi: chi cambia lo shader cambia
// anche questa copia. Il punto: mappa esponenziale
// nel centro dell'oggetto, poi l'isometria V verso chi guarda.
struct ShaderPose {
    double local[3][3];   // u_mMatrix: rotazione e scala, in raggi
    Matrix view;          // u_mvMatrix (l'immagine 1 la cambia di segno)
};
Vec3 apply3(const double m[3][3], const Vec3 &v)
{
    return {m[0][0] * v.x + m[0][1] * v.y + m[0][2] * v.z, m[1][0] * v.x + m[1][1] * v.y + m[1][2] * v.z,
            m[2][0] * v.x + m[2][1] * v.y + m[2][2] * v.z};
}
void shaderLocal(const ShaderPose &pose, const Vec3 &p, Vec3 &w, double &r)
{
    const Vec3 v = apply3(pose.local, p);
    r = len3(v);
    w = r > 1e-6 ? mul(v, 1.0 / r) : Vec3{0.0, 0.0, 1.0};
}
Vec4 shaderPoint(const ShaderPose &pose, const Vec3 &p)
{
    Vec3 w;
    double r;
    shaderLocal(pose, p, w, r);
    return pose.view * Vec4{std::sin(r) * w.x, std::sin(r) * w.y, std::sin(r) * w.z, std::cos(r)};
}
Vec4 shaderNormal(const ShaderPose &pose, const Vec3 &p, const Vec3 &n)
{
    Vec3 w;
    double r;
    shaderLocal(pose, p, w, r);
    const Vec3 nl = apply3(pose.local, n);
    const double nr = dot3(nl, w);
    const Vec3 nt = sub(nl, mul(w, nr));
    const double sr = std::sin(r);
    const double k = r > 1e-6 ? r / std::max(sr, 1e-4) : 1.0;
    const Vec4 t = {nr * std::cos(r) * w.x + k * nt.x, nr * std::cos(r) * w.y + k * nt.y,
                    nr * std::cos(r) * w.z + k * nt.z, -nr * sr};
    const double len = std::sqrt(std::max(nr * nr + k * k * dot3(nt, nt), 1e-24));
    return pose.view * scale4(t, 1.0 / len);
}
void shaderTube(const ShaderPose &pose, const Vec3 &axis, const Vec3 &tangent, const Vec3 &dir, double radius,
                Vec4 &point, Vec4 &normal)
{
    Vec3 w;
    double r;
    shaderLocal(pose, axis, w, r);
    const double cr = std::cos(r), sr = std::sin(r);
    const double s = r > 1e-6 ? sr / r : 1.0;
    const Vec3 ld = apply3(pose.local, dir), lt = apply3(pose.local, tangent);
    double ad = dot3(ld, w);
    Vec3 ud = mul(sub(ld, mul(w, ad)), s);
    const double at = dot3(lt, w);
    const Vec3 ut = mul(sub(lt, mul(w, at)), s);
    const double tt = at * at + dot3(ut, ut);
    if (tt > 1e-24) {
        const double k = (ad * at + dot3(ud, ut)) / tt;
        ad -= k * at;
        ud = sub(ud, mul(ut, k));
    }
    const double len = std::sqrt(std::max(ad * ad + dot3(ud, ud), 1e-24));
    ad /= len;
    ud = mul(ud, 1.0 / len);
    const Vec4 d = pose.view * Vec4{ad * cr * w.x + ud.x, ad * cr * w.y + ud.y, ad * cr * w.z + ud.z, -ad * sr};
    const Vec4 y = pose.view * Vec4{sr * w.x, sr * w.y, sr * w.z, cr};
    const double rho = radius * std::sqrt(pose.local[0][0] * pose.local[0][0] + pose.local[1][0] * pose.local[1][0]
                                          + pose.local[2][0] * pose.local[2][0]);
    point = {std::cos(rho) * y.x + std::sin(rho) * d.x, std::cos(rho) * y.y + std::sin(rho) * d.y,
             std::cos(rho) * y.z + std::sin(rho) * d.z, std::cos(rho) * y.w + std::sin(rho) * d.w};
    normal = {-std::sin(rho) * y.x + std::cos(rho) * d.x, -std::sin(rho) * y.y + std::cos(rho) * d.y,
              -std::sin(rho) * y.z + std::cos(rho) * d.z, -std::sin(rho) * y.w + std::cos(rho) * d.w};
}

void testShaderFormulas()
{
    // Un toro nelle coordinate dell'oggetto (raggi 1 e 0.4), scala 0.5 raggi
    // per unita', ruotato e portato a 1.2 raggi dalla camera: le pose a caso.
    double normalOff = 0.0, normalLen = 0.0, tubeDistance = 0.0, tubeNormal = 0.0, light = 0.0;
    double stereoNormal = 0.0, chartNormal = 0.0;
    for (int trial = 0; trial < 20; ++trial) {
        ShaderPose pose;
        const Matrix rot = rotation(randomDir(), uniform(-kPi, kPi));
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) pose.local[i][j] = 0.5 * rot.m[i][j];
        pose.view = randomIsometry(1.2);
        if (trial % 2) pose.view = scale4Matrix(pose.view, -1.0);   // l'immagine 1
        const auto torus = [](double u, double v) {
            return Vec3{(1.0 + 0.4 * std::cos(v)) * std::cos(u), (1.0 + 0.4 * std::cos(v)) * std::sin(u), 0.4 * std::sin(v)};
        };
        const auto torusNormal = [](double u, double v) {
            return Vec3{std::cos(v) * std::cos(u), std::cos(v) * std::sin(u), std::sin(v)};
        };
        for (int k = 0; k < 20; ++k) {
            const double u = uniform(0.0, 2.0 * kPi), v = uniform(0.0, 2.0 * kPi);
            const Vec4 P = shaderPoint(pose, torus(u, v));
            const Vec4 N = shaderNormal(pose, torus(u, v), torusNormal(u, v));
            // Tangenti per differenze finite del punto su S3.
            constexpr double h = 1e-6;
            const Vec4 Pu = scale4(add4(shaderPoint(pose, torus(u + h, v)), scale4(shaderPoint(pose, torus(u - h, v)), -1.0)), 0.5 / h);
            const Vec4 Pv = scale4(add4(shaderPoint(pose, torus(u, v + h)), scale4(shaderPoint(pose, torus(u, v - h)), -1.0)), 0.5 / h);
            const auto unitDot = [](const Vec4 &a, const Vec4 &b) { return dot(a, b) / std::sqrt(dot(a, a) * dot(b, b)); };
            normalOff = std::max({normalOff, std::abs(unitDot(N, Pu)), std::abs(unitDot(N, Pv)), std::abs(dot(N, P))});
            normalLen = std::max(normalLen, std::abs(std::sqrt(dot(N, N)) - 1.0));
            // La luce del fragment: N.w / |P.xyz| e' il coseno fra N e la
            // tangente in P della geodetica verso la camera (l'origine).
            const Vec4 toEye = add4(origin(), scale4(P, -P.w));
            const double cosEye = dot(N, toEye) / std::sqrt(dot(toEye, toEye));
            light = std::max(light, std::abs(N.w / len3(spatial(P)) - cosEye));
            // LE VISTE DA FUORI: la normale del modello in R3, che il vertex
            // passa al fragment (sceneViewNormal), perpendicolare alle
            // tangenti della superficie portate nella carta.
            // Stereografica (Projection Stereographic): x / (1 + w), conforme,
            // N.xyz - P.xyz N.w / (1 + P.w).
            // Carta ortogonale (Projection Orthogonal, le due palle): x.xyz,
            // non conforme; N.w P.xyz - P.w N.xyz (da <P,T> = <N,T> = 0 per
            // ogni tangente T: le parti xyz delle tangenti sono perpendicolari).
            {
                const auto stereo = [](const Vec4 &q) { return mul(spatial(q), 1.0 / (1.0 + q.w)); };
                const auto chartOf = [&](double uu, double vv) { return spatial(shaderPoint(pose, torus(uu, vv))); };
                const auto stereoOf = [&](double uu, double vv) { return stereo(shaderPoint(pose, torus(uu, vv))); };
                const Vec3 ns = sub(spatial(N), mul(spatial(P), N.w / (1.0 + P.w)));
                const Vec3 nc = sub(mul(spatial(P), N.w), mul(spatial(N), P.w));
                const auto off = [](const Vec3 &n, const Vec3 &a, const Vec3 &b) {
                    return std::max(std::abs(dot3(n, a)) / (len3(n) * len3(a)), std::abs(dot3(n, b)) / (len3(n) * len3(b)));
                };
                const Vec3 su = mul(sub(stereoOf(u + h, v), stereoOf(u - h, v)), 0.5 / h);
                const Vec3 sv = mul(sub(stereoOf(u, v + h), stereoOf(u, v - h)), 0.5 / h);
                const Vec3 cu = mul(sub(chartOf(u + h, v), chartOf(u - h, v)), 0.5 / h);
                const Vec3 cv = mul(sub(chartOf(u, v + h), chartOf(u, v - h)), 0.5 / h);
                stereoNormal = std::max(stereoNormal, off(ns, su, sv));
                // Sul bordo della palla (w = 0) la carta ortogonale si piega:
                // le tangenti si schiacciano, e il confronto perde senso.
                if (std::abs(P.w) > 0.05) chartNormal = std::max(chartNormal, off(nc, cu, cv));
            }
            // Il tubo attorno al cerchio dell'asse del toro (raggio 1 nel
            // piano xy), di raggio 0.4 unita': il punto sta a 0.4 * 0.5 raggi
            // dall'asse (una distanza vera: non e' il toro della mesh, che e'
            // il disegno portato dalla mappa esponenziale), e la direzione da
            // li' (la normale col raggio zero) e' unitaria, tangente a S3 e
            // perpendicolare all'asse sulla sfera.
            const auto axisAt = [](double a) { return Vec3{std::cos(a), std::sin(a), 0.0}; };
            const Vec3 tangent = {-std::sin(u), std::cos(u), 0.0};
            Vec4 tp, tn, y0, d0;
            shaderTube(pose, axisAt(u), tangent, torusNormal(u, v), 0.4, tp, tn);
            shaderTube(pose, axisAt(u), tangent, torusNormal(u, v), 0.0, y0, d0);
            const Vec4 Y = shaderPoint(pose, axisAt(u));
            const Vec4 Ta = scale4(add4(shaderPoint(pose, axisAt(u + h)), scale4(shaderPoint(pose, axisAt(u - h)), -1.0)), 0.5 / h);
            tubeDistance = std::max(tubeDistance, std::abs(distance(tp, Y) - 0.2));
            tubeNormal = std::max({tubeNormal, std::abs(unitDot(d0, Ta)), std::abs(dot(d0, Y)),
                                   std::abs(std::sqrt(dot(d0, d0)) - 1.0), std::abs(dot(tn, tp)),
                                   std::abs(std::sqrt(dot(tn, tn)) - 1.0)});
        }
    }
    check(normalOff < 1e-8 && normalLen < 1e-12,
          format("normale dello shader: perpendicolare alla superficie su S3 (differenze finite, coseno %.1e), "
                 "tangente e unitaria (scarto %.1e)", normalOff, normalLen));
    check(light < 1e-12, format("luce del fragment: N.w / |P.xyz| e' il coseno col raggio verso la camera, anche "
                                "nell'immagine 1 (errore %.1e)", light));
    check(stereoNormal < 1e-7 && chartNormal < 1e-7,
          format("viste da fuori: la normale del modello e' perpendicolare alla superficie nella stereografica "
                 "(coseno %.1e) e nella carta ortogonale (coseno %.1e)", stereoNormal, chartNormal));
    check(tubeDistance < 1e-12 && tubeNormal < 1e-8,
          format("tubo dello shader: a distanza vera dall'asse (errore %.1e), direzione unitaria e perpendicolare "
                 "all'asse su S3, normale tangente (scarto %.1e)", tubeDistance, tubeNormal));
}

// IL RAY MARCHING IN S3 (raymarch_template.txt, ramo SPHERICAL), rifatto qui
// in double con gli stessi passi: chi cambia lo shader cambia anche questa
// copia. La posa e' quella delle mesh (ShaderPose): M = u_mMatrix, V =
// u_mvMatrix; sigma = |colonna 0 di M|, raggi per unita' del modello. Il
// pixel e' un cerchio di S3, X(theta) = E0 + E1 cos theta + E2 sin theta,
// theta = theta0 + omega t (omega = sigma / raggio del cerchio).
constexpr double kChartBallCentre = 1.1;   // GLWidget::kS3ChartBallCentre
struct RmRay {
    const ShaderPose *pose;
    int view;          // 1 da dentro, 2 stereografica, 0 carta ortogonale
    double sigma;
    double minv[3][3];
    Vec3 d;            // da dentro: g_s3Dir
    Vec4 A0, A1, A2;   // V^T E0, V^T E1, V^T E2
    double theta0, omega;
};
Vec4 transposedApply(const Matrix &m, const Vec4 &v)
{
    return {m.m[0][0] * v.x + m.m[1][0] * v.y + m.m[2][0] * v.z + m.m[3][0] * v.w,
            m.m[0][1] * v.x + m.m[1][1] * v.y + m.m[2][1] * v.z + m.m[3][1] * v.w,
            m.m[0][2] * v.x + m.m[1][2] * v.y + m.m[2][2] * v.z + m.m[3][2] * v.w,
            m.m[0][3] * v.x + m.m[1][3] * v.y + m.m[2][3] * v.z + m.m[3][3] * v.w};
}
void rmPose(RmRay &ray, const ShaderPose &pose)
{
    ray.pose = &pose;
    const double (&m)[3][3] = pose.local;
    ray.sigma = std::sqrt(m[0][0] * m[0][0] + m[1][0] * m[1][0] + m[2][0] * m[2][0]);
    // L'inversa di rotazione per scala: la trasposta divisa per sigma^2.
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) ray.minv[i][j] = m[j][i] / (ray.sigma * ray.sigma);
}
void rmCircle(RmRay &ray, const Vec4 &E0, const Vec4 &E1, const Vec4 &E2, double radius, double theta0)
{
    ray.A0 = transposedApply(ray.pose->view, E0);
    ray.A1 = transposedApply(ray.pose->view, E1);
    ray.A2 = transposedApply(ray.pose->view, E2);
    ray.omega = ray.sigma / radius;
    ray.theta0 = theta0;
}
// Da dentro, la direzione d del pixel; t = 0 alla camera (theta0 = near = 0).
RmRay rmRay(const ShaderPose &pose, const Vec3 &d)
{
    RmRay ray;
    rmPose(ray, pose);
    ray.view = 1;
    ray.d = d;
    rmCircle(ray, {0.0, 0.0, 0.0, 0.0}, origin(), {d.x, d.y, d.z, 0.0}, 1.0, 0.0);
    return ray;
}
// La stereografica: il pixel b della carta (theta0 = -pi: t = 0 all'infinito).
RmRay rmRayStereo(const ShaderPose &pose, double bx, double by)
{
    RmRay ray;
    rmPose(ray, pose);
    ray.view = 2;
    const double rho2 = bx * bx + by * by, c2 = 1.0 + rho2;
    rmCircle(ray, {bx / c2, by / c2, 0.0, -rho2 / c2}, {bx / c2, by / c2, 0.0, 1.0 / c2},
             {0.0, 0.0, -1.0 / std::sqrt(c2), 0.0}, 1.0 / std::sqrt(c2), -kPi);
    return ray;
}
// La carta ortogonale: il pixel (sx, sy) della vista; false fuori dalle palle.
bool rmRayChart(const ShaderPose &pose, double sx, double sy, RmRay &ray)
{
    rmPose(ray, pose);
    ray.view = 0;
    const bool right = sx > 0.0;
    const double x = right ? kChartBallCentre - sx : sx + kChartBallCentre, y = sy;
    const double h2 = 1.0 - x * x - y * y;
    if (h2 <= 0.0) return false;
    const double h = std::sqrt(h2);
    rmCircle(ray, {x, y, 0.0, 0.0}, {0.0, 0.0, h, 0.0}, {0.0, 0.0, 0.0, right ? -h : h}, h, 0.0);
    return true;
}
// s3RayAt: il punto del modello al parametro t; stepScale = sin r / r.
Vec3 rmRayAt(const RmRay &ray, double t, double *stepScale = nullptr)
{
    const double theta = ray.theta0 + ray.omega * t;
    const Vec4 q = add4(ray.A0, add4(scale4(ray.A1, std::cos(theta)), scale4(ray.A2, std::sin(theta))));
    const double lq = len3(spatial(q));
    const double r = std::atan2(lq, q.w);
    const Vec3 dir = lq > 1e-12 ? mul(spatial(q), 1.0 / lq) : Vec3{0.0, 0.0, 1.0};
    if (stepScale) *stepScale = r > 1e-4 ? std::sin(r) / r : 1.0;
    return apply3(ray.minv, mul(dir, r));
}
// s3RayDistance (da dentro): la distanza lungo il raggio (0..2 pi) del punto p.
double rmRayDistance(const RmRay &ray, const Vec3 &p)
{
    const Vec4 P = shaderPoint(*ray.pose, p);
    double s = std::atan2(dot3(spatial(P), ray.d), P.w);
    return s < 0.0 ? s + 2.0 * kPi : s;
}
Vec3 rmRotateTo(const Vec3 &x, const Vec3 &from, const Vec3 &to)
{
    const double c = dot3(from, to);
    if (c > -0.9999) {
        const Vec3 axis = cross(from, to);
        const Vec3 cx = cross(axis, x);
        const double k = dot3(axis, x) / (1.0 + c);
        return {x.x * c + cx.x + axis.x * k, x.y * c + cx.y + axis.y * k, x.z * c + cx.z + axis.z * k};
    }
    const Vec3 u = normalized(std::abs(from.x) < 0.9 ? cross(from, {1.0, 0.0, 0.0}) : cross(from, {0.0, 1.0, 0.0}));
    return sub(mul(u, 2.0 * dot3(u, x)), x);
}
// s3CameraToModel: la normale nel riferimento della vista (nc), e una direzione
// della camera (camDir; senza, la vista, che in S3 e' anche la luce Front)
// negli assi del modello. Le luci Side sono direzioni della camera.
Vec3 rmShadingNormal(const RmRay &ray, const Vec3 &p, const Vec3 &n)
{
    const Vec4 N = shaderNormal(*ray.pose, p, normalized(n));
    const Vec4 P = shaderPoint(*ray.pose, p);
    if (ray.view == 1) {
        const double ss = dot3(spatial(P), ray.d), cs = P.w;
        const double nd = dot3(spatial(N), ray.d);
        const double a = nd * cs - N.w * ss;
        return normalized(add3(sub(spatial(N), mul(ray.d, nd)), mul(ray.d, a)));
    }
    if (ray.view == 2) return normalized(sub(spatial(N), mul(spatial(P), N.w / (1.0 + P.w))));
    const Vec3 raw = sub(mul(spatial(N), P.w), mul(spatial(P), N.w));
    return normalized(P.w < 0.0 ? Vec3{raw.x, -raw.y, -raw.z} : raw);
}
Vec3 rmViewDirection(const RmRay &ray, const Vec3 &p, const Vec3 &n, const Vec3 *camDir = nullptr)
{
    const Vec3 nc = rmShadingNormal(ray, p, n);
    const Vec3 viewV = ray.view == 1 ? mul(ray.d, -1.0) : Vec3{0.0, 0.0, 1.0};
    return rmRotateTo(camDir ? *camDir : viewV, nc, n);
}

void testRayMarching()
{
    // Pose a caso come in testShaderFormulas: rotazione, sigma fra 0.2 e 0.8,
    // l'oggetto entro 2.5 raggi da chi guarda; meta' delle volte il centro
    // oltre l'antipodo della camera.
    const auto randomPose = []() {
        ShaderPose pose;
        const Matrix rot = rotation(randomDir(), uniform(-kPi, kPi));
        const double sigma = uniform(0.2, 0.8);
        for (int i = 0; i < 3; ++i)
            for (int j = 0; j < 3; ++j) pose.local[i][j] = sigma * rot.m[i][j];
        pose.view = randomIsometry(2.5);
        return pose;
    };
    // 1. IL RAGGIO RIPORTA IL PUNTO: un punto del modello mandato nella camera,
    // poi riportato nel modello da s3RayAt lungo il raggio del suo pixel (la
    // sua direzione d, alla distanza s) e lungo quello opposto (-d, 2 pi - s:
    // l'altra immagine). s3RayDistance ridà s e 2 pi - s.
    double back = 0.0, other = 0.0, distErr = 0.0;
    for (int i = 0; i < 400; ++i) {
        const ShaderPose pose = randomPose();
        const Vec3 p = randomVec(2.0);
        const Vec4 P = shaderPoint(pose, p);
        const double lp = len3(spatial(P));
        if (lp < 1e-3) continue;   // sulla camera o sul suo antipodo la direzione non c'e'
        const Vec3 d = mul(spatial(P), 1.0 / lp);
        const double s = std::atan2(lp, P.w);
        const RmRay ray = rmRay(pose, d), rayOther = rmRay(pose, mul(d, -1.0));
        back = std::max(back, diff3(rmRayAt(ray, s / ray.sigma), p));
        other = std::max(other, diff3(rmRayAt(rayOther, (2.0 * kPi - s) / ray.sigma), p));
        distErr = std::max({distErr, std::abs(rmRayDistance(ray, p) - s),
                            std::abs(rmRayDistance(rayOther, p) - (2.0 * kPi - s))});
    }
    check(back < 1e-9 && other < 1e-9 && distErr < 1e-9,
          format("ray marching in S3: il raggio riporta il punto nel modello (immagine diretta %.1e, l'altra %.1e "
                 "unita' del modello), e la distanza lungo il raggio e' quella (%.1e)", back, other, distErr));

    // 1b. DA FUORI. La stereografica: la retta del pixel b = (bx, by, -u)
    // della carta x / (1 + w) e' il cerchio di S3 di rmRayStereo, con
    // u = c tan(psi / 2), percorso a lunghezza d'arco psi / c; un punto del
    // modello si ritrova al suo psi. La carta ortogonale: il pixel (x, y) della
    // palla di sinistra (w >= 0) o di destra (specchiata, w < 0) e la mezza
    // circonferenza di raggio h, phi = atan2(|w|, z); il punto si ritrova.
    double onLine = 0.0, arcErr = 0.0, stereoBack = 0.0, chartBack = 0.0;
    for (int i = 0; i < 400; ++i) {
        const ShaderPose pose = randomPose();
        const double bx = uniform(-1.5, 1.5), by = uniform(-1.5, 1.5);
        const RmRay ray = rmRayStereo(pose, bx, by);
        const double c = std::sqrt(1.0 + bx * bx + by * by);
        const double psi = uniform(-3.0, 3.0), dpsi = 1e-6;
        const auto X = [&](double ps) {
            const Vec4 E0 = {bx / (c * c), by / (c * c), 0.0, -(c * c - 1.0) / (c * c)};
            const Vec4 E1 = {bx / (c * c), by / (c * c), 0.0, 1.0 / (c * c)};
            const Vec4 E2 = {0.0, 0.0, -1.0 / c, 0.0};
            return add4(E0, add4(scale4(E1, std::cos(ps)), scale4(E2, std::sin(ps))));
        };
        const Vec4 x = X(psi);
        const Vec3 chartPoint = mul(spatial(x), 1.0 / (1.0 + x.w));
        onLine = std::max({onLine, std::abs(dot(x, x) - 1.0), std::abs(chartPoint.x - bx), std::abs(chartPoint.y - by),
                           std::abs(-chartPoint.z - c * std::tan(0.5 * psi))});
        arcErr = std::max(arcErr, std::abs(distance(X(psi), X(psi + dpsi)) - dpsi / c) / (dpsi / c));
        // Il punto del modello: la sua carta, il suo psi, e indietro.
        const Vec3 p = randomVec(2.0);
        const Vec4 P = shaderPoint(pose, p);
        if (P.w < -0.999) continue;   // vicino all'antipodo del centro la carta scappa all'infinito
        const Vec3 b = mul(spatial(P), 1.0 / (1.0 + P.w));
        const RmRay rp = rmRayStereo(pose, b.x, b.y);
        const double cp = std::sqrt(1.0 + b.x * b.x + b.y * b.y);
        const double psiP = 2.0 * std::atan(-b.z / cp);
        stereoBack = std::max(stereoBack, diff3(rmRayAt(rp, (psiP + kPi) / rp.omega), p));
        // La carta ortogonale: la palla del punto, il pixel e phi.
        const bool right = P.w < 0.0;
        const double sx = right ? kChartBallCentre - P.x : P.x - kChartBallCentre;
        RmRay rc;
        if (rmRayChart(pose, sx, P.y, rc)) {
            const double phi = std::atan2(std::abs(P.w), P.z);
            chartBack = std::max(chartBack, diff3(rmRayAt(rc, phi / rc.omega), p));
        }
    }
    // u = c tan(psi / 2) arriva a ~20 con psi fino a 3: l'errore di onLine e' relativo a lui.
    check(onLine < 1e-9 && arcErr < 1e-5 && stereoBack < 1e-8 && chartBack < 1e-8,
          format("da fuori: la retta della stereografica e' il cerchio del raggio, a lunghezza d'arco (errori %.1e, "
                 "%.1e); il raggio riporta il punto nel modello (stereografica %.1e, carta ortogonale %.1e)",
                 onLine, arcErr, stereoBack, chartBack));

    // 2. I PASSI: lungo il raggio il punto del modello si sposta al piu' di
    // t r / sin r, il fattore di passo (RAY_STEP_SCALE) lo compensa.
    double worstRatio = 0.0;
    for (int i = 0; i < 400; ++i) {
        const ShaderPose pose = randomPose();
        const RmRay ray = rmRay(pose, randomDir());
        const double t = uniform(0.0, 2.0 * kPi) / ray.sigma, dt = uniform(0.001, 0.05);
        double k0 = 1.0, k1 = 1.0;
        const Vec3 a = rmRayAt(ray, t, &k0), b = rmRayAt(ray, t + dt, &k1);
        // Lontano dall'antipodo del centro dell'oggetto, dove il passo si annulla.
        if (std::min(k0, k1) < 0.05) continue;
        worstRatio = std::max(worstRatio, diff3(a, b) * std::min(k0, k1) / dt);
    }
    check(worstRatio <= 1.0 + 1e-3,
          format("i passi del marcher: col fattore sin r / r il punto del modello si sposta al piu' del passo "
                 "(rapporto massimo %.6f)", worstRatio));

    // 3. LA PALLA DELL'OGGETTO (s3SetupRay): agli estremi della finestra
    // s0 -/+ h la distanza dal centro dell'oggetto e' il raggio della palla.
    double bound = 0.0;
    int hits = 0;
    for (int i = 0; i < 400; ++i) {
        const ShaderPose pose = randomPose();
        const Vec4 centre = pose.view * origin();
        const double rho = uniform(0.1, 1.5);
        // Un raggio verso un punto vicino al centro, cosi' che spesso la incontri.
        const Vec4 near = translationTo(centre) * expAtOrigin(randomVec(1.5 * rho));
        if (len3(spatial(near)) < 1e-6) continue;
        const RmRay ray = rmRay(pose, normalized(spatial(near)));
        // cos(distanza dal centro) = K0 + K1 cos s + K2 sin s (da dentro K0 = 0).
        const double amp = std::hypot(ray.A1.w, ray.A2.w);
        const double q = (std::cos(rho) - ray.A0.w) / amp;
        if (!(q < 1.0 && q > -1.0)) continue;
        double s0 = std::atan2(ray.A2.w, ray.A1.w);
        if (s0 < 0.0) s0 += 2.0 * kPi;
        const double h = std::acos(q);
        for (double s : {s0 - h, s0 + h}) {
            const Vec4 at = {std::sin(s) * ray.d.x, std::sin(s) * ray.d.y, std::sin(s) * ray.d.z, std::cos(s)};
            bound = std::max(bound, std::abs(distance(at, centre) - rho));
        }
        ++hits;
    }
    check(bound < 1e-9 && hits > 100,
          format("la palla dell'oggetto lungo il raggio: agli estremi della finestra la distanza dal centro e' il "
                 "raggio della palla (errore %.1e su %d raggi)", bound, hits));

    // 4. LA LUCE: il prodotto con n_model (il gradiente nel modello) del
    // vettore di s3CameraToModel e' il coseno vero di S3 fra la normale della
    // superficie e la tangente del raggio verso la camera, il coseno con cui
    // surface.frag illumina le mesh; e quello con la luce Side principale della
    // camera trasportata lungo il raggio. La normale vera: perpendicolare alle
    // immagini delle tangenti, con le differenze finite. Nell'immagine diretta
    // e nell'altra.
    double lightErr = 0.0;
    const Vec3 lightCam = normalized({1.0, 1.5, 1.0});
    for (int i = 0; i < 300; ++i) {
        const ShaderPose pose = randomPose();
        const Vec3 p = randomVec(2.0);
        const Vec3 n = randomDir();
        const Vec3 t1 = normalized(cross(n, randomDir()));
        const Vec3 t2 = cross(n, t1);
        const Vec4 P = shaderPoint(pose, p);
        const double lp = len3(spatial(P));
        if (lp < 1e-3) continue;
        constexpr double eps = 1e-6;
        const auto image = [&](const Vec3 &t) {
            return scale4(add4(shaderPoint(pose, add3(p, mul(t, eps))), scale4(shaderPoint(pose, sub(p, mul(t, eps))), -1.0)),
                          0.5 / eps);
        };
        const Vec4 a1 = image(t1), a2 = image(t2), an = image(n);
        // La normale vera: an reso tangente in P e perpendicolare a a1, a2 (Gram-Schmidt in R4).
        Vec4 N = add4(an, scale4(P, -dot(an, P)));
        const Vec4 b1 = scale4(a1, 1.0 / std::sqrt(dot(a1, a1)));
        Vec4 b2 = add4(a2, scale4(b1, -dot(a2, b1)));
        b2 = scale4(b2, 1.0 / std::sqrt(dot(b2, b2)));
        N = add4(N, scale4(b1, -dot(N, b1)));
        N = add4(N, scale4(b2, -dot(N, b2)));
        N = scale4(N, 1.0 / std::sqrt(dot(N, N)));
        for (int img = 0; img < 2; ++img) {
            const Vec3 d = mul(spatial(P), (img == 0 ? 1.0 : -1.0) / lp);
            double s = std::atan2(dot3(spatial(P), d), P.w);
            if (s < 0.0) s += 2.0 * kPi;
            // La tangente del raggio in P, e la luce trasportata: la sua
            // componente lungo d va sulla tangente, il resto resta.
            const Vec4 T = {std::cos(s) * d.x, std::cos(s) * d.y, std::cos(s) * d.z, -std::sin(s)};
            const double ld = dot3(lightCam, d);
            const Vec3 lperp = sub(lightCam, mul(d, ld));
            const Vec4 L = add4(scale4(T, ld), {lperp.x, lperp.y, lperp.z, 0.0});
            const double cosView = -dot(N, T), cosLight = dot(N, L);
            const Vec3 viewM = rmViewDirection(rmRay(pose, d), p, n);
            const Vec3 lightM = rmViewDirection(rmRay(pose, d), p, n, &lightCam);
            lightErr = std::max({lightErr, std::abs(dot3(n, viewM) - cosView), std::abs(dot3(n, lightM) - cosLight)});
        }
    }
    check(lightErr < 1e-6,
          format("luce del ray marching in S3: i coseni con n_model, della vista e della luce Side trasportata, "
                 "sono quelli veri, nelle due immagini (errore %.1e)", lightErr));

    // 5. DA FUORI la luce e' euclidea sulla carta: nc e' perpendicolare alle
    // immagini delle tangenti nella carta (stereografica x / (1 + w); carta
    // ortogonale xyz, specchiata nella palla destra) e dalla parte
    // dell'immagine di n; i coseni con n_model sono quelli con nc.
    double chartOff = 0.0, chartLight = 0.0;
    int wrongSide = 0;
    for (int i = 0; i < 300; ++i) {
        const ShaderPose pose = randomPose();
        const Vec3 p = randomVec(2.0);
        const Vec3 n = randomDir();
        const Vec3 t1 = normalized(cross(n, randomDir()));
        const Vec3 t2 = cross(n, t1);
        const Vec4 P = shaderPoint(pose, p);
        for (int view : {2, 0}) {
            if (view == 2 && P.w < -0.99) continue;
            if (view == 0 && std::abs(P.w) < 0.05) continue;   // sul bordo della palla la carta si piega
            const auto chart = [&](const Vec3 &q) {
                const Vec4 Q = shaderPoint(pose, q);
                if (view == 2) return mul(spatial(Q), 1.0 / (1.0 + Q.w));
                // La palla di P (vicino a P il segno di w non cambia).
                return P.w < 0.0 ? Vec3{kChartBallCentre - Q.x, Q.y, Q.z} : Vec3{Q.x - kChartBallCentre, Q.y, Q.z};
            };
            constexpr double eps = 1e-6;
            const auto image = [&](const Vec3 &t) {
                return mul(sub(chart(add3(p, mul(t, eps))), chart(sub(p, mul(t, eps)))), 0.5 / eps);
            };
            RmRay ray;
            rmPose(ray, pose);
            ray.view = view;
            const Vec3 nc = rmShadingNormal(ray, p, n);
            const Vec3 a1 = image(t1), a2 = image(t2), an = image(n);
            chartOff = std::max({chartOff, std::abs(dot3(nc, a1)) / len3(a1), std::abs(dot3(nc, a2)) / len3(a2)});
            if (dot3(nc, an) <= 0.0) ++wrongSide;
            const Vec3 viewM = rmViewDirection(ray, p, n);
            const Vec3 lightM = rmViewDirection(ray, p, n, &lightCam);
            chartLight = std::max({chartLight, std::abs(dot3(n, viewM) - nc.z), std::abs(dot3(n, lightM) - dot3(nc, lightCam))});
        }
    }
    check(chartOff < 1e-6 && chartLight < 1e-9 && wrongSide == 0,
          format("luce da fuori: la normale della carta e' perpendicolare alla superficie (coseno %.1e), dalla parte "
                 "di n (%d al contrario, palla destra compresa), e i coseni con n_model sono i suoi (%.1e)",
                 chartOff, wrongSide, chartLight));
}

void testRenormalization()
{
    double before = 0.0, after = 0.0, moved = 0.0;
    std::normal_distribution<double> n(0.0, 1.0);
    for (int i = 0; i < 50; ++i) {
        const Matrix m = randomIsometry(3.0);
        Matrix noisy = m;
        for (auto &row : noisy.m)
            for (double &v : row) v *= 1.0 + 1e-7 * n(g_rng);
        const Matrix fixed = renormalized(noisy);
        before = std::max(before, isometryError(noisy));
        after = std::max(after, isometryError(fixed));
        moved = std::max(moved, distance(fixed * origin(), m * origin()));
    }
    // La posizione si sposta meno di quanto la matrice era uscita dal gruppo.
    check(after < 1e-15 && moved < before,
          format("raddrizzamento: errore da %.1e a %.1e, posizione spostata di %.1e", before, after, moved));

    // La deriva della camera: avanti di 0.01 e giro di 0.02 radianti per frame,
    // un cerchio di raggio atan(1/2) (in R3 sarebbe 1/2: in S3 lo stesso volante
    // fa un cerchio piu' piccolo).
    const Matrix step = translation({0.0, 0.0, -0.01}) * rotation({0.0, 1.0, 0.0}, 0.02);
    const Matrix stepF = roundedToFloat(step);
    Matrix camD = Matrix::identity(), camF = Matrix::identity();
    double farthest = 0.0;
    for (int frame = 1; frame <= 216000; ++frame) {
        camD = camD * step;
        camF = roundedToFloat(camF * stepF);
        farthest = std::max(farthest, distance(origin(), camD * origin()));
        if (frame == 3600)
            info(format("dopo un minuto a 60 fps: deriva %.1e in float, %.1e in double", isometryError(camF),
                        isometryError(camD)));
    }
    info(format("dopo un'ora: deriva %.1e in float, %.1e in double; la camera resta entro %.3f dall'origine",
                isometryError(camF), isometryError(camD), farthest));
    check(isometryError(camD) < 1e-9 && isometryError(renormalized(camF)) < 1e-15
              && std::abs(farthest - 2.0 * std::atan(0.5)) < 1e-3,
          "camera in double per un'ora senza raddrizzare; quella in float si raddrizza; il cerchio ha il raggio giusto");
}

} // namespace

int main()
{
    std::printf("TEST DEL NUCLEO DI S3 (sphericalspace.h)\n\n");
    testExpLog();
    testIsometries();
    testDistanceInvariance();
    testCharts();
    testEquilateralTriangles();
    testHolonomy();
    testDoubleImage();
    testApparentSize();
    testHoneycomb();
    testRegularLattices();
    testShaderFormulas();
    testRayMarching();
    testRenormalization();
    std::printf("\nesito: %s\n", g_failures == 0 ? "tutte le verifiche passate"
                                                 : format("%d verifiche FALLITE", g_failures).c_str());
    return g_failures == 0 ? 0 : 1;
}
