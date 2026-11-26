#ifndef OCCUPANCYGRID_H
#define OCCUPANCYGRID_H

#include <cstddef>
#include <cstdint>
#include <vector>
#include <string>
#include <mutex>

class OccupancyGrid {
public:
    OccupancyGrid() = default;
    OccupancyGrid(const OccupancyGrid&) = delete;
    OccupancyGrid& operator=(const OccupancyGrid&) = delete;

    void reset(int width_mm, int height_mm, int res_mm);
    void clear();

    int width()  const { return W_; }
    int height() const { return H_; }
    int resMm()  const { return res_mm_; }
    int originXmm() const { return origin_x_mm_; }
    int originYmm() const { return origin_y_mm_; }

    bool worldToCell(int x_mm, int y_mm, int& cx, int& cy) const;
    void cellToWorld(int cx, int cy, int& x_mm, int& y_mm) const;

    void addHit(float rx_mm, float ry_mm, float rth_rad,
                float angle_deg, float dist_mm);
    void addScan(float rx_mm, float ry_mm, float rth_rad,
                 const std::vector<std::pair<float,float>>& pts);

    uint8_t toBytesReadonly(int cx, int cy) const;

    std::vector<uint8_t> toBytes() const;
    std::vector<uint8_t> toDistanceBytes() const;

    std::vector<uint8_t> toBytesRegion(int x0, int y0, int x1, int y1) const;

    bool takeDirtyRect(int& x0, int& y0, int& x1, int& y1);

    bool savePgm(const std::string& path) const;

    std::mutex& mutex() const { return mutex_; }

private:
    int W_ = 0, H_ = 0;
    int res_mm_ = 50;
    int origin_x_mm_ = 0;
    int origin_y_mm_ = 0;
    std::vector<int8_t>   cells_;
    std::vector<uint16_t> dist_;

    mutable std::mutex mutex_;

    int dirty_x0_ = INT32_MAX, dirty_y0_ = INT32_MAX;
    int dirty_x1_ = -1,        dirty_y1_ = -1;

    static constexpr int8_t HIT   =  10;
    static constexpr int8_t MISS  = -3;
    static constexpr int8_t CLAMP = 100;
};

#endif