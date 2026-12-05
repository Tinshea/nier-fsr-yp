#include "camera/camera.h"

#include <cmath>
#include <cstring>
#include <mutex>
#include <utility>

namespace camera {
namespace {

std::mutex g_mutex;
Block g_pending{};
Block g_current{};
Block g_previous{};
bool g_has_pending = false;
bool g_has_current = false;
bool g_has_previous = false;

// Le calcul se fait en double : les positions du monde sont grandes.
void multiply(const double a[16], const double b[16], double out[16]) {
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            double sum = 0;
            for (int k = 0; k < 4; ++k) {
                sum += a[4 * i + k] * b[4 * k + j];
            }
            out[4 * i + j] = sum;
        }
    }
}

bool invert(const double m[16], double out[16]) {
    double rows[4][8] = {};
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            rows[i][j] = m[4 * i + j];
        }
        rows[i][4 + i] = 1;
    }
    for (int column = 0; column < 4; ++column) {
        int pivot = column;
        for (int r = column + 1; r < 4; ++r) {
            if (std::fabs(rows[r][column]) > std::fabs(rows[pivot][column])) {
                pivot = r;
            }
        }
        if (std::fabs(rows[pivot][column]) < 1e-12) {
            return false;
        }
        for (int j = 0; j < 8; ++j) {
            std::swap(rows[column][j], rows[pivot][j]);
        }
        const double scale = rows[column][column];
        for (int j = 0; j < 8; ++j) {
            rows[column][j] /= scale;
        }
        for (int r = 0; r < 4; ++r) {
            if (r == column) {
                continue;
            }
            const double factor = rows[r][column];
            for (int j = 0; j < 8; ++j) {
                rows[r][j] -= factor * rows[column][j];
            }
        }
    }
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            out[4 * i + j] = rows[i][4 + j];
        }
    }
    return true;
}

}  // namespace

bool parse(const void* data, std::size_t size, Block& out) {
    if (data == nullptr || size < sizeof(Block)) {
        return false;
    }
    Block block;
    std::memcpy(&block, data, sizeof(Block));
    const float* v = block.view;
    const float* p = block.projection;
    for (int i = 0; i < 16; ++i) {
        if (!std::isfinite(v[i]) || !std::isfinite(p[i]) || !std::isfinite(block.view_projection[i])) {
            return false;
        }
    }
    // Vue : dernière ligne 0 0 0 1. Projection en perspective : dernière ligne 0 0 -1 0.
    if (std::fabs(v[12]) > 1e-5f || std::fabs(v[13]) > 1e-5f || std::fabs(v[14]) > 1e-5f ||
        std::fabs(v[15] - 1) > 1e-5f) {
        return false;
    }
    if (p[0] <= 0 || p[5] <= 0 || std::fabs(p[14] + 1) > 1e-5f || std::fabs(p[15]) > 1e-5f) {
        return false;
    }
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            float product = 0;
            for (int k = 0; k < 4; ++k) {
                product += p[4 * i + k] * v[4 * k + j];
            }
            if (std::fabs(product - block.view_projection[4 * i + j]) > 0.05f) {
                return false;
            }
        }
    }
    out = block;
    return true;
}

bool reprojection(const Block& current, const Block& previous, float out[16]) {
    double now[16], before[16], inverse[16], result[16];
    for (int i = 0; i < 16; ++i) {
        now[i] = current.view_projection[i];
        before[i] = previous.view_projection[i];
    }
    if (!invert(now, inverse)) {
        return false;
    }
    multiply(before, inverse, result);
    for (int i = 0; i < 16; ++i) {
        out[i] = static_cast<float>(result[i]);
    }
    return true;
}

void submit(const Block& block) {
    const std::lock_guard lock(g_mutex);
    g_pending = block;
    g_has_pending = true;
}

void end_frame() {
    const std::lock_guard lock(g_mutex);
    // Une image sans caméra (menu, chargement) rompt la continuité.
    g_previous = g_current;
    g_has_previous = g_has_current;
    g_current = g_pending;
    g_has_current = g_has_pending;
    g_has_pending = false;
}

bool frame_reprojection(float out[16]) {
    const std::lock_guard lock(g_mutex);
    return g_has_current && g_has_previous && reprojection(g_current, g_previous, out);
}

}  // namespace camera
