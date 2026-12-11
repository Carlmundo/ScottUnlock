#include "../Ultrawide.h"
#include <cassert>
#include <initializer_list>
#include <limits>

static bool Near(float a, float b) { return std::fabs(a - b) < 0.001f; }

int main() {
    float left = 0.0f, right = 384.0f;
    assert(WidenCamera(3440.0f / 1440.0f, 0.0f, 216.0f, left, right));
    assert(Near(left, -66.0f) && Near(right, 450.0f));
    assert(Near((right - left) / 216.0f, 3440.0f / 1440.0f));

    left = -192.0f; right = 192.0f;
    assert(WidenCamera(32.0f / 9.0f, -108.0f, 108.0f, left, right));
    assert(Near(left, -384.0f) && Near(right, 384.0f));

    // A second render must not accumulate another expansion.
    assert(!WidenCamera(32.0f / 9.0f, -108.0f, 108.0f, left, right));
    assert(Near(left, -384.0f) && Near(right, 384.0f));

    for (float aspect : {16.0f / 9.0f, 16.0f / 10.0f, 4.0f / 3.0f, 0.0f,
             std::numeric_limits<float>::infinity(), std::numeric_limits<float>::quiet_NaN()}) {
        left = 0.0f; right = 384.0f;
        assert(!WidenCamera(aspect, 0.0f, 216.0f, left, right));
        assert(left == 0.0f && right == 384.0f);
    }
    assert(!WidenCamera(21.0f / 9.0f, 0.0f, 0.0f, left, right));
    assert(!WidenCamera(21.0f / 9.0f, 216.0f, 0.0f, left, right));
    left = 384.0f; right = 0.0f;
    assert(!WidenCamera(21.0f / 9.0f, 0.0f, 216.0f, left, right));
}
