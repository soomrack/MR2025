#ifndef SCANMATCHER_H
#define SCANMATCHER_H

#include <cstddef>
#include <cstdint>
#include <vector>
#include <utility>
#include "occupancygrid.h"

class ScanMatcher {
public:
    struct Result {
        float x_mm  = 0.0f;
        float y_mm  = 0.0f;
        float th_rad = 0.0f;
        float score = 0.0f;
        bool  ok    = false;
    };

    static Result match(const OccupancyGrid& grid,
                        float init_x_mm, float init_y_mm, float init_th_rad,
                        const std::vector<std::pair<float,float>>& pts);

private:
    static float scoreAt(const OccupancyGrid& grid,
                         float x_mm, float y_mm, float th_rad,
                         const std::vector<std::pair<float,float>>& pts);
};

#endif