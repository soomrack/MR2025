#include "scanmatcher.h"

#include <cmath>
#include <cstddef>
#include <algorithm>

float ScanMatcher::scoreAt(const OccupancyGrid& grid,
                           float x_mm, float y_mm, float th_rad,
                           const std::vector<std::pair<float,float>>& pts) {
    if (pts.empty()) return 0.0f;

    int hits = 0, total = 0;
    const int step = std::max(1, (int)(pts.size() / 200));

    for (std::size_t i = 0; i < pts.size(); i += (std::size_t)step) {
        const float a_deg = pts[i].first;
        const float d_mm  = pts[i].second;
        if (d_mm <= 0) continue;

        const float a = th_rad + a_deg * (float)M_PI / 180.0f;
        const int ex = (int)(x_mm + std::cos(a) * d_mm);
        const int ey = (int)(y_mm + std::sin(a) * d_mm);

        int cx, cy;
        if (!grid.worldToCell(ex, ey, cx, cy)) continue;
        ++total;

        bool hit = false;
        for (int dy = -1; dy <= 1 && !hit; ++dy) {
            for (int dx = -1; dx <= 1 && !hit; ++dx) {
                int xx = cx + dx, yy = cy + dy;
                if (xx < 0 || xx >= grid.width() ||
                    yy < 0 || yy >= grid.height()) continue;
                if (grid.toBytesReadonly(xx, yy) > 52) hit = true;
            }
        }
        if (hit) ++hits;
    }
    if (total == 0) return 0.0f;
    return (float)hits / total;
}

ScanMatcher::Result ScanMatcher::match(
    const OccupancyGrid& grid,
    float init_x_mm, float init_y_mm, float init_th_rad,
    const std::vector<std::pair<float,float>>& pts) {

    Result r;
    r.x_mm  = init_x_mm;
    r.y_mm  = init_y_mm;
    r.th_rad = init_th_rad;

    if (pts.empty() || grid.width() == 0) return r;

    float best = scoreAt(grid, r.x_mm, r.y_mm, r.th_rad, pts);

    struct Step { float dx, dy, dth; };
    const Step steps[] = {
        {  150.f,   0.f,  0.f }, { -150.f,   0.f,  0.f },
        {    0.f, 150.f,  0.f }, {    0.f, -150.f,  0.f },
        {   75.f,   0.f,  0.f }, {  -75.f,   0.f,  0.f },
        {    0.f,  75.f,  0.f }, {    0.f,  -75.f,  0.f },
        {    0.f,   0.f, 0.25f }, {   0.f,   0.f, -0.25f },
        {    0.f,   0.f, 0.10f }, {   0.f,   0.f, -0.10f },
    };

    for (int iter = 0; iter < 30; ++iter) {
        bool improved = false;
        const float scales[] = { 1.0f, 0.5f, 0.25f, 0.1f };

        for (float s : scales) {
            for (const auto& st : steps) {
                float nx  = r.x_mm  + st.dx  * s;
                float ny  = r.y_mm  + st.dy  * s;
                float nth = r.th_rad + st.dth * s;

                float sc = scoreAt(grid, nx, ny, nth, pts);
                if (sc > best + 1e-4f) {
                    best = sc;
                    r.x_mm = nx;
                    r.y_mm = ny;
                    r.th_rad = nth;
                    improved = true;
                    break;
                }
            }
            if (improved) break;
        }
        if (!improved) break;
    }

    r.score = best;
    r.ok = best > 0.55f;
    return r;
}