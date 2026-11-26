#pragma once

#include <cmath>

namespace MathUtils {

constexpr double PI = 3.14159265358979323846;

inline float DegToRad(float deg) {
    return deg * static_cast<float>(PI) / 180.0f;
}

inline float RadToDeg(float rad) {
    return rad * 180.0f / static_cast<float>(PI);
}

inline float NormalizeAngle(float angle) {
    while (angle > 180.0f) angle -= 360.0f;
    while (angle < -180.0f) angle += 360.0f;
    return angle;
}

inline int RoundTo(float value) {
    return static_cast<int>(std::round(value));
}

inline float UnwrapAngle(float prev, float current) {
    float diff = current - prev;
    if (diff > 180.0f) diff -= 360.0f;
    else if (diff < -180.0f) diff += 360.0f;
    return prev + diff;
}

}
