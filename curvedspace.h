// curvedspace.h - Le scene curve, H3 e S3: cio' che la camera e le pose
// degli oggetti fanno allo stesso modo nei due spazi, scritto una volta sola.
//
// I due spazi hanno lo stesso modello in R^4 (un punto e' (x,y,z,w),
// l'origine (0,0,0,1)), le isometrie sono matrici 4x4 che si compongono col
// prodotto (space4.h), e le costruzioni della camera -- un passo nel suo
// riferimento, il giro attorno al centro, la lookAt da posizione e bersaglio,
// il riferimento in unita' della scena -- sono le stesse parole sulle
// funzioni del nucleo. Cambia solo il nucleo: Curved::Space sceglie quello di
// H3 (hyperbolicspace.h) o di S3 (sphericalspace.h). Cio' che e' di uno solo
// (la scomposizione lungo z di H3, il suo reticolo e il cielo di Poincare'; la
// doppia immagine di S3) resta nel suo nucleo.
//
// LE LUNGHEZZE: le funzioni dello spazio lavorano in raggi di curvatura; la
// scena in unita' sue, e k = raggi per unita' della scena (1 / raggio).
//
// Le usa GLWidget per le scene H3 e S3: una costruzione nuova della camera va
// scritta qui, non in due copie (vedi il CLAUDE.md sulle copie che divergono).
#pragma once

#include "hyperbolicspace.h"
#include "sphericalspace.h"

namespace Curved {

using Space4::Vec3;
using Space4::Vec4;
using Space4::Matrix;

enum class Geometry { Hyperbolic, Spherical };

// La distanza massima della camera dal centro in H3, in raggi (vedi
// Space::maxCameraDistance).
constexpr double kH3MaxCameraDistance = 6.0;

// Le funzioni del nucleo dello spazio scelto, con gli stessi nomi.
class Space {
public:
    explicit Space(Geometry g) : m_geometry(g) {}
    Geometry geometry() const { return m_geometry; }
    bool spherical() const { return m_geometry == Geometry::Spherical; }

    static Vec4 origin() { return {0.0, 0.0, 0.0, 1.0}; }
    Vec4 expAtOrigin(const Vec3 &v) const;
    Vec3 logAtOrigin(const Vec4 &p) const;
    double distance(const Vec4 &p, const Vec4 &q) const;
    Matrix rotation(const Vec3 &axis, double angle) const;
    Matrix translation(const Vec3 &v) const;
    Matrix translationTo(const Vec4 &p) const;
    Matrix inverse(const Matrix &m) const;
    Matrix renormalized(const Matrix &m) const;
    double isometryError(const Matrix &m) const;

    // LA DISTANZA MASSIMA DELLA CAMERA DAL CENTRO DELLA SCENA, in raggi. In H3
    // 6: le coordinate crescono come e^d, e lo sfondo, in float, degenera sul
    // bordo della palla (a 6 il raggio nella palla e' tanh 3 = 0.995). In S3
    // nessuna: lo spazio e' compatto e le coordinate non superano 1.
    double maxCameraDistance() const;

    // LA CARTA DELLA VISTA DA FUORI (proiezione ortogonale): il modello dello
    // spazio in R3, centrato nel centro della scena, xyz / (1 + w) in tutti e
    // due. In H3 la palla di Poincare' (raggio 1: oltre c'e' l'infinito); in
    // S3 la proiezione stereografica dall'antipodo del centro, che arriva
    // dappertutto (quel punto solo va all'infinito).
    Vec3 toOutsideChart(const Vec4 &p) const;
    Vec4 fromOutsideChart(const Vec3 &b) const;
    // Il punto della carta e' dello spazio (in H3 dentro la palla).
    bool inOutsideChart(const Vec3 &b) const;

private:
    Geometry m_geometry;
};

// L'orientamento di una camera trasportato nel centro: la matrice che resta
// togliendo la traslazione (una rotazione attorno all'origine).
Matrix transportedToCentre(const Space &s, const Matrix &camera);

// Una camera scritta col raggio di curvatura fromK (raggi per unita' della
// scena) riportata a toK restando dov'e' in unita' della scena: la sua
// posizione e' un vettore dal centro (logaritmo nell'origine, in raggi), che si
// riscala; l'orientamento resta. Entro la distanza massima.
Matrix rescaledCamera(const Space &s, const Matrix &camera, double fromK, double toK);

// Un passo nel riferimento della camera (camera * passo), raddrizzato. false,
// e la camera non cambia, se la porterebbe oltre la distanza massima
// allontanandola dal centro.
bool steppedCamera(const Space &s, const Matrix &camera, const Matrix &localStep, Matrix *moved);

// Il mondo gira attorno al centro della scena sugli assi dello SCHERMO (yaw
// attorno all'alto, pitch attorno al lato, in radianti): la parte fra la camera
// e il centro segue il mouse. Gli assi della camera trasportati nel centro;
// girare il mondo di W e' muovere la camera di W^-1.
Matrix orbitedCamera(const Space &s, const Matrix &camera, double yaw, double pitch);
// LA CAMERA GIRA SU SE STESSA (Maiuscole + trascinamento, richiesta
// dell'utente 2026-12-01): lo stesso giro di orbitedCamera, sugli assi dello
// schermo e nello stesso verso (cio' che si vede segue il mouse), ma attorno
// alla camera invece che al centro: la posizione resta, cambia dove guarda.
Matrix turnedCamera(const Space &s, const Matrix &camera, double yaw, double pitch);

// LA CAMERA DA POSIZIONE, BERSAGLIO E ALTO, in unita' della scena (k raggi per
// unita'), come QMatrix4x4::lookAt: la posizione e' un vettore dal centro
// (entro la distanza massima), la direzione quella verso il bersaglio nel
// riferimento portato dall'origine (bersaglio coincidente: il centro), l'alto
// perpendicolare alla vista. Poi il rollio attorno all'asse di vista, di -roll
// nel riferimento della camera (come rollMat * vista nel render euclideo).
Matrix lookAtCamera(const Space &s, double k, const Vec3 &pos, const Vec3 &target, const Vec3 &up,
                    double rollRadians);

// La camera da un riferimento: rotation le colonne lato, alto, indietro (in
// righe e colonne come m[i][j]), position il vettore dal centro in unita' della
// scena (entro la distanza massima). Il float del riferimento lo raddrizza.
Matrix cameraFromPlacement(const Space &s, double k, const double rotation[3][3], const Vec3 &position);

// La posizione della camera come vettore dal centro, in unita' della scena.
Vec3 cameraPosition(const Space &s, double k, const Matrix &camera);

} // namespace Curved
