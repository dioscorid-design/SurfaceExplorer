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
    testRenormalization();
    std::printf("\nesito: %s\n", g_failures == 0 ? "tutte le verifiche passate"
                                                 : format("%d verifiche FALLITE", g_failures).c_str());
    return g_failures == 0 ? 0 : 1;
}
