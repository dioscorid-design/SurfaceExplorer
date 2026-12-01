// curvedspace.cpp - Le scene curve, H3 e S3: vedi curvedspace.h.

#include "curvedspace.h"

#include <cmath>
#include <limits>

namespace Curved {

namespace {

double len3(const Vec3 &v) { return std::sqrt(v.x * v.x + v.y * v.y + v.z * v.z); }

} // namespace

Vec4 Space::expAtOrigin(const Vec3 &v) const
{
    return spherical() ? S3::expAtOrigin(v) : H3::expAtOrigin(v);
}

Vec3 Space::logAtOrigin(const Vec4 &p) const
{
    return spherical() ? S3::logAtOrigin(p) : H3::logAtOrigin(p);
}

double Space::distance(const Vec4 &p, const Vec4 &q) const
{
    return spherical() ? S3::distance(p, q) : H3::distance(p, q);
}

Matrix Space::rotation(const Vec3 &axis, double angle) const
{
    return spherical() ? S3::rotation(axis, angle) : H3::rotation(axis, angle);
}

Matrix Space::translation(const Vec3 &v) const
{
    return spherical() ? S3::translation(v) : H3::translation(v);
}

Matrix Space::translationTo(const Vec4 &p) const
{
    return spherical() ? S3::translationTo(p) : H3::translationTo(p);
}

Matrix Space::inverse(const Matrix &m) const
{
    return spherical() ? S3::inverse(m) : H3::inverse(m);
}

Matrix Space::renormalized(const Matrix &m) const
{
    return spherical() ? S3::renormalized(m) : H3::renormalized(m);
}

double Space::isometryError(const Matrix &m) const
{
    return spherical() ? S3::isometryError(m) : H3::isometryError(m);
}

double Space::maxCameraDistance() const
{
    return spherical() ? std::numeric_limits<double>::infinity() : kH3MaxCameraDistance;
}

Vec3 Space::toOutsideChart(const Vec4 &p) const
{
    return spherical() ? S3::toStereographic(p) : H3::toPoincare(p);
}

Vec4 Space::fromOutsideChart(const Vec3 &b) const
{
    return spherical() ? S3::fromStereographic(b) : H3::fromPoincare(b);
}

bool Space::inOutsideChart(const Vec3 &b) const
{
    const double r2 = b.x * b.x + b.y * b.y + b.z * b.z;
    return spherical() ? std::isfinite(r2) : r2 < 1.0 - 1e-9;
}

Matrix transportedToCentre(const Space &s, const Matrix &camera)
{
    return s.inverse(s.translationTo(camera * Space::origin())) * camera;
}

Matrix rescaledCamera(const Space &s, const Matrix &camera, double fromK, double toK)
{
    const Vec4 p = camera * Space::origin();
    const Matrix rotation = s.inverse(s.translationTo(p)) * camera;
    Vec3 v = s.logAtOrigin(p);
    double f = toK / fromK;
    const double len = len3(v) * f;
    if (len > s.maxCameraDistance()) f *= s.maxCameraDistance() / len;
    v = {v.x * f, v.y * f, v.z * f};
    return s.renormalized(s.translation(v) * rotation);
}

bool steppedCamera(const Space &s, const Matrix &camera, const Matrix &localStep, Matrix *moved)
{
    // Raddrizzata a ogni passo: in double la deriva e' gia' trascurabile
    // (hyperbolic-test, spherical-test), cosi' resta tale per qualunque durata.
    const Matrix m = s.renormalized(camera * localStep);
    const double before = s.distance(Space::origin(), camera * Space::origin());
    const double after = s.distance(Space::origin(), m * Space::origin());
    if (after > s.maxCameraDistance() && after > before) return false;
    *moved = m;
    return true;
}

Matrix orbitedCamera(const Space &s, const Matrix &camera, double yaw, double pitch)
{
    const Matrix rc = transportedToCentre(s, camera);
    const Matrix r = s.rotation({0.0, 1.0, 0.0}, yaw) * s.rotation({1.0, 0.0, 0.0}, pitch);
    const Matrix world = rc * r * s.inverse(rc);
    return s.renormalized(s.inverse(world) * camera);
}

Matrix turnedCamera(const Space &s, const Matrix &camera, double yaw, double pitch)
{
    // Il mondo gira di r attorno alla camera, nel suo riferimento: la camera
    // di r^-1.
    const Matrix r = s.rotation({0.0, 1.0, 0.0}, yaw) * s.rotation({1.0, 0.0, 0.0}, pitch);
    return s.renormalized(camera * s.inverse(r));
}

Matrix lookAtCamera(const Space &s, double k, const Vec3 &pos, const Vec3 &target, const Vec3 &up,
                    double rollRadians)
{
    Vec3 v = {pos.x * k, pos.y * k, pos.z * k};
    const double len = len3(v);
    if (len > s.maxCameraDistance()) {
        const double f = s.maxCameraDistance() / len;
        v = {v.x * f, v.y * f, v.z * f};
    }
    const Matrix tp = s.translationTo(s.expAtOrigin(v));
    // La direzione verso il bersaglio nel riferimento portato dall'origine (il
    // logaritmo dopo la traslazione inversa); bersaglio coincidente: il centro.
    Vec3 d = s.logAtOrigin(s.inverse(tp) * s.expAtOrigin({target.x * k, target.y * k, target.z * k}));
    double dl = len3(d);
    if (dl < 1e-9) {
        d = s.logAtOrigin(s.inverse(tp) * Space::origin());
        dl = len3(d);
    }
    if (dl < 1e-9) { d = {0.0, 0.0, -1.0}; dl = 1.0; }
    d = {d.x / dl, d.y / dl, d.z / dl};
    // L'alto perpendicolare alla vista (come QMatrix4x4::lookAt), poi il lato.
    Vec3 u = up;
    double du = u.x * d.x + u.y * d.y + u.z * d.z;
    u = {u.x - du * d.x, u.y - du * d.y, u.z - du * d.z};
    double ul = len3(u);
    if (ul < 1e-9) {
        u = std::abs(d.y) < 0.9 ? Vec3{0.0, 1.0, 0.0} : Vec3{1.0, 0.0, 0.0};
        du = u.x * d.x + u.y * d.y + u.z * d.z;
        u = {u.x - du * d.x, u.y - du * d.y, u.z - du * d.z};
        ul = len3(u);
    }
    u = {u.x / ul, u.y / ul, u.z / ul};
    const Vec3 side = {d.y * u.z - d.z * u.y, d.z * u.x - d.x * u.z, d.x * u.y - d.y * u.x};
    // Colonne del riferimento della camera: lato, alto, indietro (guarda lungo -z).
    Matrix r = Matrix::identity();
    const Vec3 cols[3] = {side, u, {-d.x, -d.y, -d.z}};
    for (int c = 0; c < 3; ++c) {
        r.m[0][c] = cols[c].x; r.m[1][c] = cols[c].y; r.m[2][c] = cols[c].z;
    }
    if (rollRadians != 0.0) r = r * s.rotation({0.0, 0.0, 1.0}, -rollRadians);
    return s.renormalized(tp * r);
}

Matrix cameraFromPlacement(const Space &s, double k, const double rotation[3][3], const Vec3 &position)
{
    Vec3 v = {position.x * k, position.y * k, position.z * k};
    const double len = len3(v);
    if (len > s.maxCameraDistance()) {
        const double f = s.maxCameraDistance() / len;
        v = {v.x * f, v.y * f, v.z * f};
    }
    Matrix r = Matrix::identity();
    for (int i = 0; i < 3; ++i)
        for (int j = 0; j < 3; ++j) r.m[i][j] = rotation[i][j];
    return s.renormalized(s.translation(v) * r);
}

Vec3 cameraPosition(const Space &s, double k, const Matrix &camera)
{
    const Vec3 v = s.logAtOrigin(camera * Space::origin());
    return {v.x / k, v.y / k, v.z / k};
}

} // namespace Curved
