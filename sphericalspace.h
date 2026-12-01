// sphericalspace.h - Lo spazio sferico S3: punti, isometrie, mappa
// esponenziale. E' il nucleo matematico delle scene dentro S3 viste da un
// abitante, il gemello di hyperbolicspace.h: la camera e le pose degli oggetti
// sono isometrie di questo file.
//
// MODELLO: la sfera unitaria di R^4. Un punto e' (x,y,z,w) con
// x^2 + y^2 + z^2 + w^2 = 1; l'origine e' (0,0,0,1). Le isometrie sono le
// matrici ortogonali 4x4 (M^T M = I): si compongono col prodotto, e l'inversa
// e' la trasposta. Curvatura +1: le lunghezze sono in raggi di curvatura (chi
// usa un'altra scala divide prima).
//
// In double come H3, per la stessa ragione (la camera accumula un prodotto
// per frame), ma senza i suoi problemi di precisione: S3 e' compatto, le
// coordinate non superano mai 1 e gli errori non crescono con la distanza.
// Per questo qui non c'e' l'analogo di H3::splitAlongZ.
//
// LA DOPPIA IMMAGINE. Dalla camera nell'origine, un punto p sta su un cerchio
// massimo che la luce percorre nei due versi: lo si vede nella direzione di
// p.xyz alla distanza d(0, p) (in [0, pi]) e nella direzione opposta alla
// distanza 2 pi - d(0, p). Un raggio va da 0 a 2 pi: a pi passa per
// l'antipodo della camera, a 2 pi torna alla camera. Lo schermo disegna ogni
// oggetto due volte: l'immagine 0 col punto p, l'immagine 1 col punto -p
// (-I e' un'isometria: in 4D ha determinante 1), la cui direzione e' quella
// opposta (drawnPoint, imageDistance).
//
// Le carte per lo schermo:
//   gnomonica      p.xyz / p.w        i cerchi massimi sono rette (raster
//                                     esatto, come Klein in H3); copre la
//                                     meta' w > 0
//   stereografica  p.xyz / (1 + p.w)  conforme, dall'antipodo dell'origine
//                                     (stessa formula di Poincare' in H3):
//                                     tutto S3 tranne quel punto
// Vista dall'origine, la direzione di un punto e' quella di p.xyz in tutte e
// due: cio' che vede una camera nell'origine non dipende dalla carta.
//
// Test: sphericaltest.cpp (ExC/Mac/Test/spherical-test.sh).
#pragma once

#include "space4.h"

#include <utility>
#include <vector>

namespace S3 {

// Vettori e matrici 4x4 (m[riga][colonna], agiscono sui punti come colonne:
// M * p), col prodotto: i tipi comuni con H3 (space4.h).
using Space4::Vec3;
using Space4::Vec4;
using Space4::Matrix;

// Prodotto scalare euclideo di R^4 (in H3 e' quello di Minkowski).
double dot(const Vec4 &a, const Vec4 &b);
Vec4 origin();

// Mappa esponenziale nell'origine: il punto raggiunto partendo dall'origine
// lungo la direzione di v per una distanza |v|. Periodica: |v| e |v| + 2 pi
// danno lo stesso punto, e oltre pi si arriva dall'altro lato. logAtOrigin e'
// l'inversa sul tratto |v| <= pi; nell'antipodo dell'origine ogni direzione
// va bene, e da' +z.
Vec4 expAtOrigin(const Vec3 &v);
Vec3 logAtOrigin(const Vec4 &p);

// In [0, pi].
double distance(const Vec4 &p, const Vec4 &q);
// Angolo in a fra le geodetiche che vanno da a verso b e da a verso c (b e c
// non nell'antipodo di a, dove la direzione non e' definita).
double angleAt(const Vec4 &a, const Vec4 &b, const Vec4 &c);

// ISOMETRIE
// Rotazione attorno all'origine (asse qualunque, non nullo; angolo in radianti).
Matrix rotation(const Vec3 &axis, double angle);
// Traslazione lungo la geodetica per l'origine di direzione v, di |v|: porta
// l'origine in expAtOrigin(v) e trasporta parallelamente lungo quella
// geodetica. E' una rotazione nel piano (v, w) di R^4 che lascia fermo il
// resto; con |v| = 2 pi torna l'identita'.
Matrix translation(const Vec3 &v);
// La traslazione che porta l'origine in p (la stessa di translation(logAtOrigin(p))).
Matrix translationTo(const Vec4 &p);
// Inversa di un'isometria: la trasposta.
Matrix inverse(const Matrix &m);
// Riporta nel gruppo una matrice che ne e' uscita per gli arrotondamenti
// (Gram-Schmidt sulle colonne, a partire dalla quarta, che e' la posizione
// M * origine e cosi' cambia meno di tutte).
Matrix renormalized(const Matrix &m);
// Quanto m e' lontana dal gruppo: max |(M^T M - I)_ij|. Zero per un'isometria esatta.
double isometryError(const Matrix &m);

// LA DOPPIA IMMAGINE (vedi in cima): il punto che l'immagine `image` (0 o 1)
// disegna per p, e la distanza lungo il raggio a cui la camera nell'origine
// lo vede, nella direzione di drawnPoint(p, image).xyz: d(0, p) per
// l'immagine 0, 2 pi - d(0, p) per l'immagine 1. E' la profondita' dello
// schermo, da 0 a 2 pi.
Vec4 drawnPoint(const Vec4 &p, int image);
double imageDistance(const Vec4 &p, int image);

// IL RETICOLO {4,3,3} (le pareti della scena S3): l'ipercubo, otto cubi con
// angoli diedri di 120 gradi, tre attorno a ogni spigolo, quattro attorno a
// ogni vertice; la stessa famiglia del {4,3,4} di R3 (quattro per spigolo) e
// del {4,3,5} di H3 (cinque). Finito: tutto S3 in otto celle. Il cubo
// centrale, nella carta gnomonica, e' [-a, a]^3 con cos(120) = -a^2 / (1 + a^2),
// cioe' a = 1; gli altri sono le sue immagini per le riflessioni nelle facce.
struct Honeycomb {
    std::vector<Matrix> cells;                 // l'isometria che porta il cubo centrale in ciascuna cella
    std::vector<Vec4> vertices;                // senza ripetizioni
    std::vector<std::pair<int, int>> edges;    // indici in vertices, senza ripetizioni
};
double honeycomb433HalfSide();                 // a: meta' lato del cubo centrale nella carta gnomonica
double honeycomb433EdgeLength();               // il lato di ogni cubo, in raggi di curvatura (pi / 3)
// La riflessione nella faccia `face` del cubo centrale: 0/1 = x = +a/-a, 2/3 = y, 4/5 = z.
Matrix honeycomb433Reflection(int face);
// Tutto il reticolo: le otto celle, i loro sedici vertici e trentadue spigoli.
Honeycomb honeycomb433();

// I QUATTRO RETICOLI REGOLARI DI S3 (richiesta dell'utente, 2026-12-01: il
// {4,3,3} da solo e' scarno, e una densita' serve): le tassellazioni di S3 coi
// politopi regolari di R4, ognuna con una cella centrata nell'origine (il
// centro della scena).
//   Cubes8          {4,3,3}  8 cubi,          16 vertici,   32 spigoli (pi / 3)
//   Octahedra24     {3,4,3}  24 ottaedri,     24 vertici,   96 spigoli (pi / 3)
//   Dodecahedra120  {5,3,3}  120 dodecaedri,  600 vertici,  1200 spigoli (0.27)
//   Tetrahedra600   {3,3,5}  600 tetraedri,   120 vertici,  720 spigoli (pi / 5)
// Il {3,3,5} e il {5,3,3} sono duali: i centri delle celle dell'uno sono i
// vertici dell'altro. Il 600-cell ha l'origine in un vertice: e' girato
// perche' ci stia il centro di una cella, come negli altri.
// LA SUDDIVISIONE (Density): ogni cella divisa in n parti per spigolo, con
// spigoli geodetici (le superfici che la dividono sono sfere massime, piani
// nella carta gnomonica della cella). I cubi in n^3 cubi, ad angoli uguali
// visti dal centro della cella; tetraedri e ottaedri coi piani paralleli alle
// facce, equidistanti nella carta: tetraedri e ottaedri piu' piccoli. I
// dodecaedri non si dividono in dodecaedri: per loro n e' sempre 1. Le celle
// vicine si dividono allo stesso modo sulla faccia in comune: punti e spigoli
// ripetuti si contano una volta.
enum class Tiling { Cubes8, Octahedra24, Dodecahedra120, Tetrahedra600 };
struct Lattice {
    std::vector<Vec4> vertices;                // senza ripetizioni
    std::vector<std::pair<int, int>> edges;    // indici in vertices, senza ripetizioni
    int cells = 0;                             // le celle del reticolo regolare (prima della suddivisione)
};
Lattice regularLattice(Tiling tiling, int subdivisions = 1);
// Le celle del reticolo regolare: 8, 24, 120, 600.
int tilingCells(Tiling tiling);
// Si puo' suddividere (tutti tranne i dodecaedri).
bool tilingSubdivides(Tiling tiling);

// Il riferimento di un segmento geodetico: l'isometria che porta l'origine in a
// e la direzione +z dell'origine verso b (b = frame * expAtOrigin(0, 0, d(a,b))).
// b non nell'antipodo di a.
Matrix frameTowards(const Vec4 &a, const Vec4 &b);

// CARTE
Vec3 toGnomonic(const Vec4 &p);           // p.w > 0
Vec4 fromGnomonic(const Vec3 &k);
Vec3 toStereographic(const Vec4 &p);      // p diverso da -origine
Vec4 fromStereographic(const Vec3 &b);

} // namespace S3
