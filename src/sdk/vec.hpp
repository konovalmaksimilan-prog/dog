#pragma once
#include <algorithm>
#include <cmath>
#include <numbers>

namespace sdk {

constexpr float kPi = std::numbers::pi_v<float>;
constexpr float kRad2Deg = 180.0f / kPi;
constexpr float kDeg2Rad = kPi / 180.0f;
constexpr float kTickInterval = 1.0f / 64.0f; // CS2 sim rate; subtick inputs are fractions of this

struct Vec3 {
    float x = 0.f, y = 0.f, z = 0.f;

    constexpr Vec3() = default;
    constexpr Vec3(float x_, float y_, float z_) : x(x_), y(y_), z(z_) {}

    constexpr Vec3 operator+(const Vec3& o) const { return {x + o.x, y + o.y, z + o.z}; }
    constexpr Vec3 operator-(const Vec3& o) const { return {x - o.x, y - o.y, z - o.z}; }
    constexpr Vec3 operator*(float s) const { return {x * s, y * s, z * s}; }
    constexpr float dot(const Vec3& o) const { return x * o.x + y * o.y + z * o.z; }

    float length() const { return std::sqrt(x * x + y * y + z * z); }
    float length2d() const { return std::sqrt(x * x + y * y); }
    bool finite() const { return std::isfinite(x) && std::isfinite(y) && std::isfinite(z); }
};

// Wraps an angle in degrees into (-180, 180].
inline float normalize_yaw(float a) {
    if (!std::isfinite(a))
        return 0.f;
    a = std::fmod(a, 360.f);
    if (a > 180.f)
        a -= 360.f;
    else if (a <= -180.f)
        a += 360.f;
    return a;
}

inline float clampf(float v, float lo, float hi) { return std::min(std::max(v, lo), hi); }

} // namespace sdk
