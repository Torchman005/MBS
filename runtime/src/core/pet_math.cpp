#include "pet_math.h"
#include <cmath>

namespace pet {

Vec4 operator+(Vec4 a, Vec4 b) {
    return {a.x+b.x, a.y+b.y, a.z+b.z, a.w+b.w};
}
Vec4 operator*(Vec4 a, float k) {
    return {a.x*k, a.y*k, a.z*k, a.w*k};
}
float dot(Vec4 a, Vec4 b) {
    return a.x*b.x + a.y*b.y + a.z*b.z + a.w*b.w;
}
static Vec4 cross(Vec4 a, Vec4 b) {
    return {a.y*b.z-a.z*b.y, a.z*b.x-a.x*b.z, a.x*b.y-a.y*b.x};
}
Vec4 unit_quat(Vec4 q) {
    const float d = dot(q, q);
    return d > 0 && std::isfinite(d) ? q * (1.0f / std::sqrt(d)) : Vec4{0, 0, 0, 1};
}
Vec4 nlerp(Vec4 a, Vec4 b, float u) {
    return unit_quat(a * (1-u) + b * (dot(a,b) < 0 ? -u : u));
}
Vec4 slerp(Vec4 a, Vec4 b, float u) {
    float d = dot(a,b);
    if (d < 0) { b = b * -1; d = -d; }
    if (d > 0.9995f) return nlerp(a,b,u);
    const float theta = std::acos(d);
    return unit_quat(a * std::sin((1-u)*theta) + b * std::sin(u*theta));
}

Mat4 operator*(const Mat4& a, const Mat4& b) {
    Mat4 result;
    for (int c = 0; c < 16; c += 4)
        for (int r = 0; r < 4; ++r)
            for (int k = 0; k < 4; ++k)
                result.m[c+r] += a.m[4*k+r] * b.m[c+k];
    return result;
}
Mat4 compose(const Pose& p) {
    const auto [x,y,z,w] = p.r;
    const auto& s = p.s;
    return {{(1-2*(y*y+z*z))*s.x, 2*(x*y+w*z)*s.x, 2*(x*z-w*y)*s.x, 0,
             2*(x*y-w*z)*s.y, (1-2*(x*x+z*z))*s.y, 2*(y*z+w*x)*s.y, 0,
             2*(x*z+w*y)*s.z, 2*(y*z-w*x)*s.z, (1-2*(x*x+y*y))*s.z, 0,
             p.t.x, p.t.y, p.t.z, 1}};
}
static Vec4 column(const Mat4& a, int i) {
    const float* v = a.m + i*4;
    return {v[0], v[1], v[2]};
}
bool inverse_affine(const Mat4& a, Mat4& out) {
    if (a.m[3] != 0 || a.m[7] != 0 || a.m[11] != 0 || a.m[15] != 1) return false;
    const Vec4 x = column(a,0), y = column(a,1), z = column(a,2), t = column(a,3);
    const Vec4 rows[] = {cross(y,z), cross(z,x), cross(x,y)};
    const float det = dot(x,rows[0]);
    if (det == 0 || !std::isfinite(det)) return false;
    out = {};
    for (int i = 0; i < 3; ++i) {
        const Vec4 row = rows[i] * (1/det);
        out.m[i] = row.x;
        out.m[i+4] = row.y;
        out.m[i+8] = row.z;
        out.m[i+12] = -dot(row,t);
    }
    out.m[15] = 1;
    return true;
}

// v1 stores only inverse world binds. Recover local TRS defaults for missing tracks.
bool decompose(const Mat4& a, Pose& p) {
    Vec4 x = column(a,0), y = column(a,1), z = column(a,2);
    p.t = column(a,3);
    p.s = {std::sqrt(dot(x,x)), std::sqrt(dot(y,y)), std::sqrt(dot(z,z))};
    if (!(p.s.x > 0 && p.s.y > 0 && p.s.z > 0) ||
        !std::isfinite(p.s.x+p.s.y+p.s.z) || !std::isfinite(dot(p.t,p.t))) return false;
    if (dot(cross(x,y),z) < 0) p.s.x = -p.s.x;
    x = x * (1/p.s.x);
    y = y * (1/p.s.y);
    z = z * (1/p.s.z);
    // Select a large quaternion component to avoid cancellation near a half turn.
    const float trace = x.x + y.y + z.z;
    if (trace > 0)
        p.r = {y.z-z.y, z.x-x.z, x.y-y.x, 1+trace};
    else if (x.x >= y.y && x.x >= z.z)
        p.r = {1+x.x-y.y-z.z, x.y+y.x, x.z+z.x, y.z-z.y};
    else if (y.y >= z.z)
        p.r = {x.y+y.x, 1+y.y-x.x-z.z, y.z+z.y, z.x-x.z};
    else
        p.r = {x.z+z.x, y.z+z.y, 1+z.z-x.x-y.y, x.y-y.x};
    p.r = unit_quat(p.r);
    return true;
}

} // namespace pet
