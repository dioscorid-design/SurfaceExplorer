// sphericalspace.cpp - Lo spazio sferico S3: vedi sphericalspace.h.

#include "sphericalspace.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <set>

namespace S3 {

namespace {

const double kPi = 3.14159265358979323846;

double len3(const Vec3 &v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }
double len4(const Vec4 &v) { return std::sqrt(dot(v, v)); }
Vec3 spatial(const Vec4 &p) { return {p.x, p.y, p.z}; }

Vec4 add(const Vec4 &a, const Vec4 &b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
Vec4 scaled(const Vec4 &a, double s) { return {a.x * s, a.y * s, a.z * s, a.w * s}; }

Vec4 column(const Matrix &a, int c) { return {a.m[0][c], a.m[1][c], a.m[2][c], a.m[3][c]}; }
void setColumn(Matrix &a, int c, const Vec4 &v)
{
    a.m[0][c] = v.x; a.m[1][c] = v.y; a.m[2][c] = v.z; a.m[3][c] = v.w;
}

// Componente di b tangente in a, cioe' ortogonale ad a: <a,a> = 1.
Vec4 tangentAt(const Vec4 &a, const Vec4 &b) { return add(b, scaled(a, -dot(a, b))); }

// La rotazione minima che porta +z sulla direzione u (unitaria): mezzo giro
// attorno a x se u e' -z.
Matrix rotationFromZ(const Vec3 &u)
{
    const Vec3 axis = {-u.y, u.x, 0.0};   // z x u
    const double sa = len3(axis);
    if (sa > 1e-12) return rotation(axis, std::atan2(sa, u.z));
    if (u.z < 0.0) return rotation({1.0, 0.0, 0.0}, kPi);
    return Matrix::identity();
}

} // namespace

double dot(const Vec4 &a, const Vec4 &b)
{
    return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
}

Vec4 origin() { return {0.0, 0.0, 0.0, 1.0}; }

Vec4 expAtOrigin(const Vec3 &v)
{
    const double r = len3(v);
    const double s = r > 0.0 ? std::sin(r) / r : 1.0;
    return {v.x * s, v.y * s, v.z * s, std::cos(r)};
}

Vec3 logAtOrigin(const Vec4 &p)
{
    // La distanza da atan2(|xyz|, w): precisa su tutto [0, pi], dove acos(w)
    // perde meta' delle cifre vicino a 0 e a pi. Non chiede |p| = 1.
    const Vec3 xyz = spatial(p);
    const double s = len3(xyz);
    if (s == 0.0) return p.w >= 0.0 ? Vec3{} : Vec3{0.0, 0.0, kPi};
    const double k = std::atan2(s, p.w) / s;
    return {xyz.x * k, xyz.y * k, xyz.z * k};
}

double distance(const Vec4 &p, const Vec4 &q)
{
    // |p - q| = 2 sin(d/2), |p + q| = 2 cos(d/2): preciso a ogni distanza,
    // dove acos(<p,q>) darebbe zero o rumore per punti vicini (o antipodali).
    return 2.0 * std::atan2(len4(add(p, scaled(q, -1.0))), len4(add(p, q)));
}

double angleAt(const Vec4 &a, const Vec4 &b, const Vec4 &c)
{
    Vec4 u = tangentAt(a, b);
    Vec4 v = tangentAt(a, c);
    u = scaled(u, 1.0 / len4(u));
    v = scaled(v, 1.0 / len4(v));
    // 2 atan2(|u-v|, |u+v|): preciso anche vicino a 0 e a pi, dove acos non lo e'.
    return 2.0 * std::atan2(len4(add(u, scaled(v, -1.0))), len4(add(u, v)));
}

Matrix rotation(const Vec3 &axis, double angle)
{
    const double n = len3(axis);
    const double x = axis.x / n, y = axis.y / n, z = axis.z / n;
    const double c = std::cos(angle), s = std::sin(angle), t = 1.0 - c;
    Matrix r = Matrix::identity();
    r.m[0][0] = t * x * x + c;     r.m[0][1] = t * x * y - s * z; r.m[0][2] = t * x * z + s * y;
    r.m[1][0] = t * x * y + s * z; r.m[1][1] = t * y * y + c;     r.m[1][2] = t * y * z - s * x;
    r.m[2][0] = t * x * z - s * y; r.m[2][1] = t * y * z + s * x; r.m[2][2] = t * z * z + c;
    return r;
}

Matrix translation(const Vec3 &v)
{
    // Rotazione di |v| nel piano (u, w), u = v / |v|: u -> cos u - sin w,
    // w -> sin u + cos w; il resto fermo. cos - 1 scritto come -2 sin^2(|v|/2),
    // senza la cancellazione per passi piccoli.
    const double t = len3(v);
    Matrix r = Matrix::identity();
    if (t == 0.0) return r;
    const double u[3] = {v.x / t, v.y / t, v.z / t};
    const double s = std::sin(t), h = std::sin(0.5 * t);
    const double cm1 = -2.0 * h * h;
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) r.m[i][j] += cm1 * u[i] * u[j];
        r.m[i][3] = s * u[i];
        r.m[3][i] = -s * u[i];
    }
    r.m[3][3] = std::cos(t);
    return r;
}

Matrix translationTo(const Vec4 &p)
{
    return translation(logAtOrigin(p));
}

Matrix inverse(const Matrix &m)
{
    Matrix r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) r.m[i][j] = m.m[j][i];
    return r;
}

Matrix renormalized(const Matrix &m)
{
    // Colonne di un'isometria: una base ortonormale di R^4, la quarta e' il
    // punto. Si sottraggono le proiezioni e si normalizza.
    Matrix r;
    Vec4 done[4];
    const int order[4] = {3, 0, 1, 2};
    for (int n = 0; n < 4; ++n) {
        Vec4 c = column(m, order[n]);
        for (int j = 0; j < n; ++j) c = add(c, scaled(done[j], -dot(c, done[j])));
        done[n] = scaled(c, 1.0 / len4(c));
        setColumn(r, order[n], done[n]);
    }
    return r;
}

double isometryError(const Matrix &m)
{
    double worst = 0.0;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            const double g = dot(column(m, i), column(m, j));
            worst = std::max(worst, std::abs(g - (i == j ? 1.0 : 0.0)));
        }
    return worst;
}

Vec4 drawnPoint(const Vec4 &p, int image)
{
    return image == 0 ? p : scaled(p, -1.0);
}

double imageDistance(const Vec4 &p, int image)
{
    // Il punto disegnato q sta nella direzione di q.xyz a distanza
    // atan2(|q.xyz|, q.w); per l'immagine 1 (q = -p) la luce ha gia' fatto mezzo
    // giro, pi, oltre l'antipodo della camera: pi + (pi - d(0, p)).
    const Vec4 q = drawnPoint(p, image);
    const double along = std::atan2(len3(spatial(q)), q.w);
    return image == 0 ? along : kPi + along;
}

double honeycomb433HalfSide()
{
    // Facce x = a e y = a: normali (1,0,0,-a) e (0,1,0,-a) / sqrt(1 + a^2),
    // angolo diedro interno alpha con cos(alpha) = -a^2 / (1 + a^2) (in H3,
    // Minkowski: a^2 / (1 - a^2)). cos 120 = -1/2 da' a = 1 esatto, scritto
    // cosi' perche' sqrt e cos darebbero 0.9999999999999996: i vertici
    // dell'ipercubo restano (+-1, +-1, +-1, +-1) / 2 al bit.
    return 1.0;
}

double honeycomb433EdgeLength()
{
    const double a = honeycomb433HalfSide();
    return distance(fromGnomonic({a, a, a}), fromGnomonic({a, a, -a}));
}

Matrix honeycomb433Reflection(int face)
{
    // X - 2 <X, n> n, con n la normale unitaria della faccia: il piano
    // x_i / w = +-a ha n = (+-e_i, -a) / sqrt(1 + a^2).
    const double a = honeycomb433HalfSide();
    const double s = std::sqrt(1.0 + a * a);
    const int axis = face / 2;
    const double sign = (face % 2 == 0) ? 1.0 : -1.0;
    double n[4] = {0.0, 0.0, 0.0, -a / s};
    n[axis] = sign / s;
    Matrix r = Matrix::identity();
    for (int i = 0; i < 4; ++i)
        for (int k = 0; k < 4; ++k) r.m[i][k] -= 2.0 * n[i] * n[k];
    return r;
}

Matrix frameTowards(const Vec4 &a, const Vec4 &b)
{
    // Nell'origine (dopo la traslazione inversa) la direzione verso b e' log(b'):
    // una rotazione porta +z li', poi la traslazione in a.
    const Matrix ta = translationTo(a);
    const Vec3 d = logAtOrigin(inverse(ta) * b);
    const double len = len3(d);
    if (len <= 1e-12) return ta;
    return ta * rotationFromZ({d.x / len, d.y / len, d.z / len});
}

Honeycomb honeycomb433()
{
    const double a = honeycomb433HalfSide();
    Matrix reflections[6];
    for (int f = 0; f < 6; ++f) reflections[f] = honeycomb433Reflection(f);
    // I vertici del cubo centrale, nella carta gnomonica (+-a, +-a, +-a), e i
    // suoi dodici spigoli (vertici che differiscono in una coordinata sola).
    Vec4 cubeVertices[8];
    for (int v = 0; v < 8; ++v)
        cubeVertices[v] = fromGnomonic({(v & 1) ? a : -a, (v & 2) ? a : -a, (v & 4) ? a : -a});

    // Punti gia' visti (centri delle celle, vertici): pochi, si cercano tutti.
    // I punti distinti distano almeno meta' lato (pi / 6).
    const double same = 1e-6;
    auto find = [&](const std::vector<Vec4> &points, const Vec4 &p) {
        for (size_t k = 0; k < points.size(); ++k)
            if (distance(points[k], p) < same) return int(k);
        return -1;
    };

    // Le celle in ampiezza: la vicina della cella g oltre la sua faccia f e'
    // g * r_f. Si riconosce dal centro (g * origine); la matrice si raddrizza
    // per non accumulare errori lungo le catene di riflessioni. Il reticolo e'
    // finito: la ricerca si ferma da sola.
    Honeycomb h;
    std::vector<Vec4> centers;
    h.cells.push_back(Matrix::identity());
    centers.push_back(origin());
    for (size_t i = 0; i < h.cells.size(); ++i)
        for (const Matrix &r : reflections) {
            const Matrix g = renormalized(h.cells[i] * r);
            const Vec4 center = g * origin();
            if (find(centers, center) >= 0) continue;
            h.cells.push_back(g);
            centers.push_back(center);
        }

    auto vertexIndex = [&](const Vec4 &p) {
        const int k = find(h.vertices, p);
        if (k >= 0) return k;
        h.vertices.push_back(p);
        return int(h.vertices.size()) - 1;
    };
    std::set<std::pair<int, int>> edges;
    for (const Matrix &g : h.cells) {
        int idx[8];
        for (int v = 0; v < 8; ++v) idx[v] = vertexIndex(g * cubeVertices[v]);
        for (int v = 0; v < 8; ++v)
            for (int bit = 1; bit < 8; bit <<= 1)
                if (!(v & bit)) edges.insert({std::min(idx[v], idx[v | bit]), std::max(idx[v], idx[v | bit])});
    }
    h.edges.assign(edges.begin(), edges.end());
    return h;
}

namespace {

Vec4 normalized4(const Vec4 &v) { return scaled(v, 1.0 / len4(v)); }

// Un politopo regolare sulla sfera: i vertici e i centri delle celle.
struct Polytope {
    std::vector<Vec4> vertices;
    std::vector<Vec4> centres;
};

// I punti di una lista a distanza angolare minima fra loro (gli spigoli):
// il prodotto scalare piu' grande fra punti diversi, con la sua tolleranza.
std::vector<std::pair<int, int>> nearestPairs(const std::vector<Vec4> &v)
{
    double best = -2.0;
    for (size_t i = 0; i < v.size(); ++i)
        for (size_t j = i + 1; j < v.size(); ++j) best = std::max(best, dot(v[i], v[j]));
    std::vector<std::pair<int, int>> pairs;
    for (size_t i = 0; i < v.size(); ++i)
        for (size_t j = i + 1; j < v.size(); ++j)
            if (dot(v[i], v[j]) > best - 1e-9) pairs.emplace_back(int(i), int(j));
    return pairs;
}

// I 120 vertici del 600-cell: (+-1, 0, 0, 0) e permutazioni, (+-1/2)^4, e
// (+-phi, +-1, +-1/phi, 0) / 2 nelle permutazioni pari delle coordinate.
std::vector<Vec4> vertices600()
{
    std::vector<Vec4> v;
    for (int i = 0; i < 4; ++i)
        for (double s : {1.0, -1.0}) {
            double c[4] = {0.0, 0.0, 0.0, 0.0};
            c[i] = s;
            v.push_back({c[0], c[1], c[2], c[3]});
        }
    for (int bits = 0; bits < 16; ++bits)
        v.push_back({(bits & 1) ? 0.5 : -0.5, (bits & 2) ? 0.5 : -0.5, (bits & 4) ? 0.5 : -0.5,
                     (bits & 8) ? 0.5 : -0.5});
    const double phi = (1.0 + std::sqrt(5.0)) / 2.0;
    const double base[4] = {phi, 1.0, 1.0 / phi, 0.0};
    std::array<int, 4> perm = {0, 1, 2, 3};
    do {
        int inversions = 0;
        for (int i = 0; i < 4; ++i)
            for (int j = i + 1; j < 4; ++j)
                if (perm[i] > perm[j]) ++inversions;
        if (inversions % 2) continue;
        for (int signs = 0; signs < 8; ++signs) {
            double c[4];
            for (int k = 0; k < 4; ++k) c[perm[k]] = 0.5 * base[k] * ((k < 3 && (signs >> k) & 1) ? -1.0 : 1.0);
            v.push_back({c[0], c[1], c[2], c[3]});
        }
    } while (std::next_permutation(perm.begin(), perm.end()));
    return v;
}

// Le celle del 600-cell: i tetraedri, quattro vertici a due a due vicini. I
// centri: i loro baricentri portati sulla sfera.
std::vector<Vec4> tetrahedraCentres600(const std::vector<Vec4> &v)
{
    std::vector<std::set<int>> near(v.size());
    for (const auto &[a, b] : nearestPairs(v)) {
        near[size_t(a)].insert(b);
        near[size_t(b)].insert(a);
    }
    std::vector<Vec4> centres;
    for (int a = 0; a < int(v.size()); ++a)
        for (int b : near[size_t(a)]) {
            if (b <= a) continue;
            for (int c : near[size_t(b)]) {
                if (c <= b || !near[size_t(a)].count(c)) continue;
                for (int d : near[size_t(c)]) {
                    if (d <= c || !near[size_t(a)].count(d) || !near[size_t(b)].count(d)) continue;
                    centres.push_back(normalized4(add(add(v[size_t(a)], v[size_t(b)]), add(v[size_t(c)], v[size_t(d)]))));
                }
            }
        }
    return centres;
}

Polytope regularPolytope(Tiling tiling)
{
    Polytope p;
    switch (tiling) {
    case Tiling::Cubes8:
        // Il {4,3,3} di honeycomb433: vertici (+-1/2)^4, centri +-e_i.
        for (int bits = 0; bits < 16; ++bits)
            p.vertices.push_back({(bits & 1) ? 0.5 : -0.5, (bits & 2) ? 0.5 : -0.5, (bits & 4) ? 0.5 : -0.5,
                                  (bits & 8) ? 0.5 : -0.5});
        for (int i = 0; i < 4; ++i)
            for (double s : {1.0, -1.0}) {
                double c[4] = {0.0, 0.0, 0.0, 0.0};
                c[i] = s;
                p.centres.push_back({c[0], c[1], c[2], c[3]});
            }
        break;
    case Tiling::Octahedra24: {
        // Vertici (+-1, +-1, 0, 0) / sqrt 2 e permutazioni; i centri delle
        // celle sono il 24-cell duale, (+-1/2)^4 e +-e_i.
        const double r = 1.0 / std::sqrt(2.0);
        for (int i = 0; i < 4; ++i)
            for (int j = i + 1; j < 4; ++j)
                for (int signs = 0; signs < 4; ++signs) {
                    double c[4] = {0.0, 0.0, 0.0, 0.0};
                    c[i] = (signs & 1) ? -r : r;
                    c[j] = (signs & 2) ? -r : r;
                    p.vertices.push_back({c[0], c[1], c[2], c[3]});
                }
        p.centres = regularPolytope(Tiling::Cubes8).vertices;
        for (const Vec4 &c : regularPolytope(Tiling::Cubes8).centres) p.centres.push_back(c);
        break;
    }
    case Tiling::Tetrahedra600: {
        // L'origine e' un vertice del 600-cell: lo si gira perche' il centro
        // di un tetraedro attorno a lei vada nell'origine.
        p.vertices = vertices600();
        p.centres = tetrahedraCentres600(p.vertices);
        Vec4 nearest = p.centres.front();
        for (const Vec4 &c : p.centres)
            if (dot(c, origin()) > dot(nearest, origin())) nearest = c;
        const Matrix turn = inverse(translationTo(nearest));
        for (Vec4 &v : p.vertices) v = turn * v;
        for (Vec4 &c : p.centres) c = turn * c;
        break;
    }
    case Tiling::Dodecahedra120:
        // Il duale del 600-cell: i suoi vertici sono i centri dei tetraedri, e
        // i vertici del 600-cell (l'origine fra loro) i centri dei dodecaedri.
        p.centres = vertices600();
        p.vertices = tetrahedraCentres600(p.centres);
        break;
    }
    return p;
}

// I punti e gli spigoli della suddivisione, senza ripetizioni: un punto si
// riconosce dalle coordinate arrotondate (i punti distinti distano piu' di
// 1e-3, quelli uguali da due celle meno di 1e-12).
struct LatticeBuilder {
    Lattice lattice;
    std::map<std::array<std::int64_t, 4>, int> index;
    std::set<std::pair<int, int>> edges;
    int point(const Vec4 &p)
    {
        const std::array<std::int64_t, 4> key = {std::llround(p.x * 1e7), std::llround(p.y * 1e7),
                                                 std::llround(p.z * 1e7), std::llround(p.w * 1e7)};
        const auto it = index.find(key);
        if (it != index.end()) return it->second;
        lattice.vertices.push_back(p);
        const int k = int(lattice.vertices.size()) - 1;
        index.emplace(key, k);
        return k;
    }
    void edge(const Vec4 &a, const Vec4 &b)
    {
        const int i = point(a), j = point(b);
        if (i != j) edges.insert({std::min(i, j), std::max(i, j)});
    }
};

// La carta gnomonica attorno al centro c: il vettore tangente in c che va
// verso v (lungo tan della distanza).
Vec4 chart(const Vec4 &c, const Vec4 &v) { return add(scaled(v, 1.0 / dot(v, c)), scaled(c, -1.0)); }

// Un cubo (8 vertici): n^3 cubi, i piani ad angoli uguali visti dal centro.
void subdivideCube(LatticeBuilder &b, const Vec4 &c, const std::vector<Vec4> &cell, int n)
{
    const Vec4 g0 = chart(c, cell[0]);
    // I tre vicini del primo vertice nella cella: gli altri estremi dei suoi spigoli.
    std::vector<std::pair<double, Vec4>> byDistance;
    for (size_t k = 1; k < cell.size(); ++k) {
        const Vec4 d = add(chart(c, cell[k]), scaled(g0, -1.0));
        byDistance.emplace_back(dot(d, d), d);
    }
    std::sort(byDistance.begin(), byDistance.end(), [](const auto &x, const auto &y) { return x.first < y.first; });
    const double a = 0.5 * std::sqrt(byDistance[0].first);
    Vec4 e[3];
    for (int m = 0; m < 3; ++m) e[m] = scaled(byDistance[size_t(m)].second, 1.0 / (2.0 * a));
    const double alpha = std::atan(a);
    std::vector<double> x(size_t(n) + 1);
    for (int i = 0; i <= n; ++i) x[size_t(i)] = std::tan(-alpha + 2.0 * alpha * double(i) / double(n));
    x[0] = -a;
    x[size_t(n)] = a;
    const auto at = [&](int i, int j, int k) {
        return normalized4(add(c, add(add(scaled(e[0], x[size_t(i)]), scaled(e[1], x[size_t(j)])),
                                      scaled(e[2], x[size_t(k)]))));
    };
    for (int i = 0; i <= n; ++i)
        for (int j = 0; j <= n; ++j)
            for (int k = 0; k <= n; ++k) {
                if (i < n) b.edge(at(i, j, k), at(i + 1, j, k));
                if (j < n) b.edge(at(i, j, k), at(i, j + 1, k));
                if (k < n) b.edge(at(i, j, k), at(i, j, k + 1));
            }
}

// Un tetraedro: i punti di peso (i, j, k, l) / n sui quattro vertici, e gli
// spigoli fra i punti che differiscono di un passo lungo uno spigolo.
void subdivideTetrahedron(LatticeBuilder &b, const std::vector<Vec4> &cell, int n)
{
    const auto at = [&](const int w[4]) {
        Vec4 p{0.0, 0.0, 0.0, 0.0};
        for (int m = 0; m < 4; ++m) p = add(p, scaled(cell[size_t(m)], double(w[m]) / double(n)));
        return normalized4(p);
    };
    for (int i = 0; i <= n; ++i)
        for (int j = 0; i + j <= n; ++j)
            for (int k = 0; i + j + k <= n; ++k) {
                const int w[4] = {i, j, k, n - i - j - k};
                for (int from = 0; from < 4; ++from)
                    for (int to = 0; to < 4; ++to) {
                        if (from == to || w[from] == 0 || from > to) continue;
                        int v[4] = {w[0], w[1], w[2], w[3]};
                        --v[from];
                        ++v[to];
                        b.edge(at(w), at(v));
                    }
            }
}

// Un ottaedro: nella carta i vertici sono +-h f_m (tre assi); i punti della
// suddivisione sono h / n (x, y, z) con |x| + |y| + |z| <= n e x + y + z della
// parita' di n, e gli spigoli quelli fra punti vicini, (+-1, +-1, 0) e
// permutazioni: piani paralleli alle facce, ottaedri e tetraedri piu' piccoli.
void subdivideOctahedron(LatticeBuilder &b, const Vec4 &c, const std::vector<Vec4> &cell, int n)
{
    Vec4 f[3];
    int axes = 0;
    double h = 0.0;
    std::vector<bool> used(cell.size(), false);
    for (size_t i = 0; i < cell.size() && axes < 3; ++i) {
        if (used[i]) continue;
        const Vec4 gi = chart(c, cell[i]);
        for (size_t j = i + 1; j < cell.size(); ++j) {
            const Vec4 s = add(gi, chart(c, cell[j]));
            if (dot(s, s) < 1e-18) used[j] = true;   // l'opposto
        }
        h = len4(gi);
        f[axes++] = scaled(gi, 1.0 / h);
    }
    const auto at = [&](int x, int y, int z) {
        const double s = h / double(n);
        return normalized4(add(c, add(add(scaled(f[0], s * x), scaled(f[1], s * y)), scaled(f[2], s * z))));
    };
    const auto inside = [&](int x, int y, int z) {
        return std::abs(x) + std::abs(y) + std::abs(z) <= n && ((x + y + z + n) % 2 + 2) % 2 == 0;
    };
    const int steps[6][3] = {{1, 1, 0}, {1, -1, 0}, {1, 0, 1}, {1, 0, -1}, {0, 1, 1}, {0, 1, -1}};
    for (int x = -n; x <= n; ++x)
        for (int y = -n; y <= n; ++y)
            for (int z = -n; z <= n; ++z) {
                if (!inside(x, y, z)) continue;
                for (const auto &d : steps)
                    if (inside(x + d[0], y + d[1], z + d[2])) b.edge(at(x, y, z), at(x + d[0], y + d[1], z + d[2]));
            }
}

} // namespace

int tilingCells(Tiling tiling)
{
    switch (tiling) {
    case Tiling::Cubes8: return 8;
    case Tiling::Octahedra24: return 24;
    case Tiling::Dodecahedra120: return 120;
    case Tiling::Tetrahedra600: return 600;
    }
    return 0;
}

bool tilingSubdivides(Tiling tiling) { return tiling != Tiling::Dodecahedra120; }

Lattice regularLattice(Tiling tiling, int subdivisions)
{
    const Polytope p = regularPolytope(tiling);
    const int n = tilingSubdivides(tiling) ? std::max(1, subdivisions) : 1;
    LatticeBuilder b;
    b.lattice.cells = int(p.centres.size());
    if (n == 1) {
        b.lattice.vertices = p.vertices;
        for (const auto &e : nearestPairs(p.vertices)) b.edges.insert(e);
    } else {
        // Le celle: i vertici piu' vicini al centro (tutti alla stessa
        // distanza, il politopo e' regolare).
        double nearest = -2.0;
        for (const Vec4 &v : p.vertices) nearest = std::max(nearest, dot(v, p.centres.front()));
        for (const Vec4 &c : p.centres) {
            std::vector<Vec4> cell;
            for (const Vec4 &v : p.vertices)
                if (dot(v, c) > nearest - 1e-9) cell.push_back(v);
            if (cell.size() == 8) subdivideCube(b, c, cell, n);
            else if (cell.size() == 4) subdivideTetrahedron(b, cell, n);
            else if (cell.size() == 6) subdivideOctahedron(b, c, cell, n);
        }
    }
    b.lattice.edges.assign(b.edges.begin(), b.edges.end());
    return b.lattice;
}

Vec3 toGnomonic(const Vec4 &p) { return {p.x / p.w, p.y / p.w, p.z / p.w}; }

Vec4 fromGnomonic(const Vec3 &k)
{
    const double w = 1.0 / std::sqrt(1.0 + (k.x * k.x + k.y * k.y + k.z * k.z));
    return {k.x * w, k.y * w, k.z * w, w};
}

Vec3 toStereographic(const Vec4 &p)
{
    const double s = 1.0 / (1.0 + p.w);
    return {p.x * s, p.y * s, p.z * s};
}

Vec4 fromStereographic(const Vec3 &b)
{
    const double r2 = b.x * b.x + b.y * b.y + b.z * b.z;
    const double s = 1.0 / (1.0 + r2);
    return {2.0 * b.x * s, 2.0 * b.y * s, 2.0 * b.z * s, (1.0 - r2) * s};
}

} // namespace S3
