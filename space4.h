// space4.h - I tipi comuni ai due spazi curvi delle scene, H3 (hyperbolicspace.h)
// e S3 (sphericalspace.h): vettori e matrici 4x4 in double, col loro prodotto.
// Lo stesso tipo nei due spazi, cosi' la camera e le pose degli oggetti si
// costruiscono una volta sola per tutti e due (curvedspace.h); la geometria
// (prodotto scalare, isometrie, mappa esponenziale) e' quella di ciascuno.
// H3::Vec4, S3::Matrix e compagni sono questi stessi tipi.
#pragma once

namespace Space4 {

struct Vec3 { double x = 0, y = 0, z = 0; };
struct Vec4 { double x = 0, y = 0, z = 0, w = 0; };

// Matrice 4x4, m[riga][colonna]. Agisce sui punti come colonne: M * p.
struct Matrix {
    double m[4][4] = {};
    static Matrix identity()
    {
        Matrix r;
        for (int i = 0; i < 4; ++i) r.m[i][i] = 1.0;
        return r;
    }
};

inline Matrix operator*(const Matrix &a, const Matrix &b)
{
    Matrix r;
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            double s = 0.0;
            for (int k = 0; k < 4; ++k) s += a.m[i][k] * b.m[k][j];
            r.m[i][j] = s;
        }
    return r;
}

inline Vec4 operator*(const Matrix &a, const Vec4 &p)
{
    const double v[4] = {p.x, p.y, p.z, p.w};
    double r[4];
    for (int i = 0; i < 4; ++i)
        r[i] = a.m[i][0] * v[0] + a.m[i][1] * v[1] + a.m[i][2] * v[2] + a.m[i][3] * v[3];
    return {r[0], r[1], r[2], r[3]};
}

} // namespace Space4
