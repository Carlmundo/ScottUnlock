#pragma once

#include <cmath>

// Expand an orthographic view horizontally, preserving its centre and height.
// Narrower displays retain the game's existing viewport behaviour.
inline bool WidenCamera(float aspect, float bottom, float top, float& left, float& right) {
    constexpr float nativeAspect = 16.0f / 9.0f;
    if (!std::isfinite(aspect) || aspect <= nativeAspect + 0.001f ||
        !std::isfinite(left) || !std::isfinite(right) ||
        !std::isfinite(bottom) || !std::isfinite(top)) return false;
    const float height = top - bottom;
    const float width = right - left;
    const float targetWidth = height * aspect;
    if (!(height > 0.0f) || !(width > 0.0f) ||
        !std::isfinite(targetWidth) || targetWidth <= width + 0.001f) return false;
    const float extra = (targetWidth - width) * 0.5f;
    const float widerLeft = left - extra;
    const float widerRight = right + extra;
    if (!std::isfinite(widerLeft) || !std::isfinite(widerRight)) return false;
    left = widerLeft;
    right = widerRight;
    return true;
}
