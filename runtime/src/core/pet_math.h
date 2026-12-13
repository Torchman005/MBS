#pragma once

namespace pet {

// Translation and scale use xyz; rotations use xyzw.
struct Vec4 {
    float x = 0, y = 0, z = 0, w = 0;
};
struct Pose {
    Vec4 t, r{0, 0, 0, 1}, s{1, 1, 1, 0};
};
struct Mat4 {
    float m[16]{}; // m[column * 4 + row], column vectors
};

Vec4 operator+(Vec4 a, Vec4 b);
Vec4 operator*(Vec4 a, float k);
float dot(Vec4 a, Vec4 b);
Vec4 unit_quat(Vec4 q);
Vec4 nlerp(Vec4 a, Vec4 b, float u);
Vec4 slerp(Vec4 a, Vec4 b, float u);
Mat4 operator*(const Mat4& a, const Mat4& b);
Mat4 compose(const Pose& p);
bool inverse_affine(const Mat4& a, Mat4& out);
bool decompose(const Mat4& a, Pose& out);

} // namespace pet
