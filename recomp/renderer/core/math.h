// Vectors and matrices. Column vectors: (a * b) * v = a * (b * v); a matrix is four columns in memory, as GLSL's mat4.
// The world is right-handed: x and y on the ground, z up. A car's own space: x forward, y left, z up. Metres, seconds, radians.
#pragma once
#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdint>
#include <limits>

namespace core {

inline constexpr float kPi = 3.14159265358979323846f;
inline constexpr float kDegree = kPi / 180.0f;

struct Vec2 {
    float x = 0, y = 0;
    friend constexpr bool operator==(Vec2, Vec2) = default;
};
struct Vec3 {
    float x = 0, y = 0, z = 0;
    friend constexpr bool operator==(Vec3, Vec3) = default;
};
struct Vec4 {
    float x = 0, y = 0, z = 0, w = 0;
    friend constexpr bool operator==(Vec4, Vec4) = default;
};

constexpr Vec2 operator+(Vec2 a, Vec2 b) { return {a.x + b.x, a.y + b.y}; }
constexpr Vec2 operator-(Vec2 a, Vec2 b) { return {a.x - b.x, a.y - b.y}; }
constexpr Vec2 operator*(Vec2 a, float s) { return {a.x * s, a.y * s}; }
constexpr Vec3 operator+(Vec3 a, Vec3 b) { return {a.x + b.x, a.y + b.y, a.z + b.z}; }
constexpr Vec3 operator-(Vec3 a, Vec3 b) { return {a.x - b.x, a.y - b.y, a.z - b.z}; }
constexpr Vec3 operator-(Vec3 a) { return {-a.x, -a.y, -a.z}; }
constexpr Vec3 operator*(Vec3 a, float s) { return {a.x * s, a.y * s, a.z * s}; }
constexpr Vec3 operator*(float s, Vec3 a) { return a * s; }
constexpr Vec3 operator*(Vec3 a, Vec3 b) { return {a.x * b.x, a.y * b.y, a.z * b.z}; }
constexpr Vec4 operator+(Vec4 a, Vec4 b) { return {a.x + b.x, a.y + b.y, a.z + b.z, a.w + b.w}; }
constexpr Vec4 operator-(Vec4 a, Vec4 b) { return {a.x - b.x, a.y - b.y, a.z - b.z, a.w - b.w}; }
constexpr Vec4 operator*(Vec4 a, float s) { return {a.x * s, a.y * s, a.z * s, a.w * s}; }
constexpr Vec4 operator*(Vec4 a, Vec4 b) { return {a.x * b.x, a.y * b.y, a.z * b.z, a.w * b.w}; }
constexpr Vec3 &operator+=(Vec3 &a, Vec3 b) { return a = a + b; }
constexpr Vec2 &operator+=(Vec2 &a, Vec2 b) { return a = a + b; }
constexpr Vec3 &operator-=(Vec3 &a, Vec3 b) { return a = a - b; }

constexpr float dot(Vec2 a, Vec2 b) { return a.x * b.x + a.y * b.y; }
constexpr float dot(Vec3 a, Vec3 b) { return a.x * b.x + a.y * b.y + a.z * b.z; }
constexpr float dot(Vec4 a, Vec4 b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
constexpr Vec3 cross(Vec3 a, Vec3 b) { return {a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x}; }
inline float length(Vec2 a) { return std::sqrt(dot(a, a)); }
inline float length(Vec3 a) { return std::sqrt(dot(a, a)); }

constexpr Vec3 xyz(Vec4 v) { return {v.x, v.y, v.z}; }
constexpr Vec4 vec4(Vec3 v, float w) { return {v.x, v.y, v.z, w}; }

// Division that never gives an infinity or a NaN: a zero divisor gives the largest finite number with the sign of a (0 for a = 0).
inline float safe_divide(float a, float b)
{
    if (b != 0.0f) return a / b;
    return a == 0.0f ? 0.0f : std::copysign(std::numeric_limits<float>::max(), a);
}

// A zero vector stays zero.
inline Vec3 normalize(Vec3 v)
{
    const float l = length(v);
    return l > 0.0f ? v * (1.0f / l) : Vec3{};
}

constexpr float lerp(float a, float b, float t) { return a + (b - a) * t; }
constexpr Vec2 lerp(Vec2 a, Vec2 b, float t) { return a + (b - a) * t; }
constexpr Vec3 lerp(Vec3 a, Vec3 b, float t) { return a + (b - a) * t; }
constexpr Vec4 lerp(Vec4 a, Vec4 b, float t) { return a + (b - a) * t; }

// A float cut to an integer; what does not fit goes to the nearest limit, a NaN to 0. The same on x86 and arm64.
inline std::int32_t to_int(float v)
{
    if (v != v) return 0;
    if (v >= 2147483648.0f) return std::numeric_limits<std::int32_t>::max();
    if (v <= -2147483648.0f) return std::numeric_limits<std::int32_t>::min();
    return static_cast<std::int32_t>(v);
}

// most * x ^ power for x above 0, as the game works it out: by the bits of the float, which are its logarithm with a straight line between
// two powers of two. Right where x is a power of two, less between them, the more so the higher the power: a highlight is narrower than
// by a true power. surface.glsl has the same.
inline float quick_power(float x, float power, float most = 1)
{
    if (!(most > 0)) return 0;
    constexpr std::int32_t kOne = std::bit_cast<std::int32_t>(1.0f);
    const float bits = power * static_cast<float>(std::bit_cast<std::int32_t>(x) - kOne);
    return std::bit_cast<float>(std::max(std::bit_cast<std::int32_t>(most) + to_int(bits), 0));
}

// A placement: p goes to x * p.x + y * p.y + z * p.z + origin.
struct Affine {
    Vec3 x{1, 0, 0};
    Vec3 y{0, 1, 0};
    Vec3 z{0, 0, 1};
    Vec3 origin{0, 0, 0};
    friend constexpr bool operator==(const Affine &, const Affine &) = default;

    constexpr Vec3 point(Vec3 p) const { return x * p.x + y * p.y + z * p.z + origin; }
    constexpr Vec3 direction(Vec3 d) const { return x * d.x + y * d.y + z * d.z; }
};

// How a placement turns things, without where it puts them and how it stretches them.
inline Affine turn_of(const Affine &a) { return {normalize(a.x), normalize(a.y), normalize(a.z), {}}; }

// First b, then a.
constexpr Affine operator*(const Affine &a, const Affine &b)
{
    return {a.direction(b.x), a.direction(b.y), a.direction(b.z), a.point(b.origin)};
}

// Below 0: the placement turns left into right, and with it the winding of triangles.
constexpr float determinant(const Affine &a) { return dot(cross(a.x, a.y), a.z); }

constexpr Affine translation(Vec3 v) { return {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}, v}; }

inline Affine rotation_x(float angle)
{
    const float s = std::sin(angle), c = std::cos(angle);
    return {{1, 0, 0}, {0, c, s}, {0, -s, c}, {}};
}
inline Affine rotation_y(float angle)
{
    const float s = std::sin(angle), c = std::cos(angle);
    return {{c, 0, -s}, {0, 1, 0}, {s, 0, c}, {}};
}
// Positive angles turn x towards y: a heading of 0 looks along x.
inline Affine rotation_z(float angle)
{
    const float s = std::sin(angle), c = std::cos(angle);
    return {{c, s, 0}, {-s, c, 0}, {0, 0, 1}, {}};
}

// Of any placement whose axes are not in one plane; the identity for one that has no inverse.
inline Affine inverse(const Affine &a)
{
    const float det = determinant(a);
    if (det == 0.0f) return {};
    const float k = 1.0f / det;
    const Vec3 r0 = cross(a.y, a.z) * k, r1 = cross(a.z, a.x) * k, r2 = cross(a.x, a.y) * k;
    Affine out{{r0.x, r1.x, r2.x}, {r0.y, r1.y, r2.y}, {r0.z, r1.z, r2.z}, {}};
    out.origin = -out.direction(a.origin);
    return out;
}

// Between two world steps: the origin on the straight line, the axes turned and kept at their lengths. t 0 is a, 1 is b.
inline Affine along(const Affine &a, const Affine &b, float t)             // t below 0: where it was before `a`, had it always moved so
{
    auto axis = [t](Vec3 from, Vec3 to) { return normalize(lerp(from, to, t)) * lerp(length(from), length(to), t); };
    return {axis(a.x, b.x), axis(a.y, b.y), axis(a.z, b.z), lerp(a.origin, b.origin, t)};
}
inline Affine between(const Affine &a, const Affine &b, float t)
{
    if (t <= 0.0f) return a;
    if (t >= 1.0f) return b;
    return along(a, b, t);
}

struct Mat4 {
    Vec4 x{1, 0, 0, 0};
    Vec4 y{0, 1, 0, 0};
    Vec4 z{0, 0, 1, 0};
    Vec4 w{0, 0, 0, 1};
    friend constexpr bool operator==(const Mat4 &, const Mat4 &) = default;
};

constexpr Vec4 operator*(const Mat4 &m, Vec4 v) { return m.x * v.x + m.y * v.y + m.z * v.z + m.w * v.w; }
constexpr Mat4 operator*(const Mat4 &a, const Mat4 &b) { return {a * b.x, a * b.y, a * b.z, a * b.w}; }
constexpr Mat4 to_mat4(const Affine &a) { return {vec4(a.x, 0), vec4(a.y, 0), vec4(a.z, 0), vec4(a.origin, 1)}; }

} // namespace core
