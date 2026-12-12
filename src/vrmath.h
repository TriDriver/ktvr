// KTVR - kleine Mathe-Bibliothek
// Konvention wie in der KT Engine (aus WRC9.exe ermittelt):
//   Matrix44 im Speicher row-major (m[zeile*4+spalte]), Spaltenvektor-Mathe (M * v),
//   Translation in Spalte 3, Kamera-/View-Space rechtshaendig: +X rechts, +Y oben, -Z vorne.
// Das entspricht exakt dem OpenXR-Koordinatensystem.
#pragma once
#include <cmath>
#include <cstring>

namespace vrm {

struct Vec3 { float x = 0, y = 0, z = 0; };
struct Quat { float x = 0, y = 0, z = 0, w = 1; };
struct Mat4 { float m[16]; };

inline Vec3 operator+(Vec3 a, Vec3 b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline Vec3 operator-(Vec3 a, Vec3 b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline Vec3 operator*(Vec3 a, float s) { return { a.x * s, a.y * s, a.z * s }; }

inline Quat Mul(Quat a, Quat b) {
    return {
        a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
        a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
        a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
        a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}
inline Quat Conj(Quat q) { return { -q.x, -q.y, -q.z, q.w }; }
inline Quat Normalize(Quat q) {
    float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
    if (l < 1e-8f) return {};
    return { q.x / l, q.y / l, q.z / l, q.w / l };
}
inline Vec3 Rotate(Quat q, Vec3 v) {
    Quat p{ v.x, v.y, v.z, 0 };
    Quat r = Mul(Mul(q, p), Conj(q));
    return { r.x, r.y, r.z };
}
// Nur die Gierdrehung (um +Y) eines Quaternions behalten.
inline Quat YawOnly(Quat q) {
    Vec3 f = Rotate(q, { 0, 0, -1 });
    float yaw = std::atan2(-f.x, -f.z);
    return { 0, std::sin(yaw * 0.5f), 0, std::cos(yaw * 0.5f) };
}

struct Pose { Quat q; Vec3 p; };
inline Pose Inverse(const Pose& a) {
    Quat qi = Conj(a.q);
    return { qi, Rotate(qi, a.p * -1.0f) };
}
inline Pose Mul(const Pose& a, const Pose& b) { // a * b
    return { Normalize(Mul(a.q, b.q)), a.p + Rotate(a.q, b.p) };
}

inline Mat4 Identity() {
    Mat4 r{}; r.m[0] = r.m[5] = r.m[10] = r.m[15] = 1.f; return r;
}
inline Mat4 Mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            float s = 0;
            for (int k = 0; k < 4; ++k) s += a.m[i * 4 + k] * b.m[k * 4 + j];
            r.m[i * 4 + j] = s;
        }
    return r;
}
// Starre Transformation (Rotation + Translation) als Matrix, Spaltenvektor-Konvention.
inline Mat4 FromPose(const Pose& pose) {
    Quat q = Normalize(pose.q);
    float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
    float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
    float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;
    Mat4 r = Identity();
    r.m[0] = 1 - 2 * (yy + zz); r.m[1] = 2 * (xy - wz);     r.m[2] = 2 * (xz + wy);
    r.m[4] = 2 * (xy + wz);     r.m[5] = 1 - 2 * (xx + zz); r.m[6] = 2 * (yz - wx);
    r.m[8] = 2 * (xz - wy);     r.m[9] = 2 * (yz + wx);     r.m[10] = 1 - 2 * (xx + yy);
    r.m[3] = pose.p.x; r.m[7] = pose.p.y; r.m[11] = pose.p.z;
    return r;
}

// Off-Center-Terme einer Projektion aus OpenXR-Winkeln (Spaltenvektor, w = -z).
struct EyeProj { float p00, p11, p02, p12; };
inline EyeProj ProjFromFov(float angleLeft, float angleRight, float angleUp, float angleDown) {
    float tl = std::tan(angleLeft), tr = std::tan(angleRight);
    float tu = std::tan(angleUp), td = std::tan(angleDown);
    EyeProj e;
    e.p00 = 2.f / (tr - tl);
    e.p11 = 2.f / (tu - td);
    e.p02 = (tr + tl) / (tr - tl);
    e.p12 = (tu + td) / (tu - td);
    return e;
}

} // namespace vrm
