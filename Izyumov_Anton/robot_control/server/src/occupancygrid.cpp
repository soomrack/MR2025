#include "occupancygrid.h"
#include "logging.h"
#include <cmath>
#include <cstring>
#include <fstream>
#include <algorithm>

void OccupancyGrid::reset(int width_mm, int height_mm, int res_mm) {
    std::lock_guard<std::mutex> lk(mutex_);
    res_mm_ = std::max(10, res_mm);
    W_ = std::max(1, width_mm  / res_mm_);
    H_ = std::max(1, height_mm / res_mm_);
    origin_x_mm_ = -width_mm  / 2;
    origin_y_mm_ = -height_mm / 2;
    cells_.assign((size_t)W_ * H_, 0);
    dist_.assign((size_t)W_ * H_, 0);
    dirty_x0_ = INT32_MAX; dirty_y0_ = INT32_MAX;
    dirty_x1_ = -1;        dirty_y1_ = -1;
    LOGLINE("[Grid] " << W_ << "x" << H_ << " @" << res_mm_ << "mm");
}

void OccupancyGrid::clear() {
    std::lock_guard<std::mutex> lk(mutex_);
    std::fill(cells_.begin(), cells_.end(), 0);
    std::fill(dist_.begin(),  dist_.end(),  0);
    dirty_x0_ = INT32_MAX; dirty_y0_ = INT32_MAX;
    dirty_x1_ = -1;        dirty_y1_ = -1;
    LOGLINE("[Grid] cleared");
}

bool OccupancyGrid::worldToCell(int x_mm, int y_mm, int& cx, int& cy) const {
    cx = (x_mm - origin_x_mm_) / res_mm_;
    cy = (y_mm - origin_y_mm_) / res_mm_;
    return cx >= 0 && cx < W_ && cy >= 0 && cy < H_;
}

void OccupancyGrid::cellToWorld(int cx, int cy, int& x_mm, int& y_mm) const {
    x_mm = origin_x_mm_ + cx * res_mm_ + res_mm_ / 2;
    y_mm = origin_y_mm_ + cy * res_mm_ + res_mm_ / 2;
}

void OccupancyGrid::addScan(float rx_mm, float ry_mm, float rth_rad,
                            const std::vector<std::pair<float,float>>& pts) {
    std::lock_guard<std::mutex> lk(mutex_);
    if (cells_.empty()) return;

    for (const auto& p : pts) {
        const float angle_deg = p.first;
        const float dist_mm   = p.second;
        if (dist_mm <= 0.0f) continue;

const float a = rth_rad + angle_deg * (float)M_PI / 180.0f;        const float ex = rx_mm + std::cos(a) * dist_mm;
        const float ey = ry_mm + std::sin(a) * dist_mm;

        int x0, y0, x1, y1;
        if (!worldToCell((int)rx_mm, (int)ry_mm, x0, y0)) continue;
        if (!worldToCell((int)ex,     (int)ey,     x1, y1)) continue;

        int dx =  std::abs(x1 - x0), sx = x0 < x1 ?  1 : -1;
        int dy = -std::abs(y1 - y0), sy = y0 < y1 ?  1 : -1;
        int err = dx + dy;

        int cx = x0, cy = y0;
        bool first = true;
        while (true) {
            const int idx = cy * W_ + cx;

            if (cx < dirty_x0_) dirty_x0_ = cx;
            if (cy < dirty_y0_) dirty_y0_ = cy;
            if (cx > dirty_x1_) dirty_x1_ = cx;
            if (cy > dirty_y1_) dirty_y1_ = cy;

            if (first) {
                first = false;
            } else if (cx == x1 && cy == y1) {
                int v = cells_[idx] + HIT;
                cells_[idx] = (int8_t)std::min<int>(v, CLAMP);
                dist_[idx] = (uint16_t)std::min((int)dist_mm, 65535);
                break;
            } else {
                int v = cells_[idx] + MISS;
                cells_[idx] = (int8_t)std::max<int>(v, -CLAMP);
            }

            if (cx == x1 && cy == y1) break;
            int e2 = 2 * err;
            if (e2 >= dy) { err += dy; cx += sx; }
            if (e2 <= dx) { err += dx; cy += sy; }
            if (cx < 0 || cx >= W_ || cy < 0 || cy >= H_) break;
        }
    }
}

void OccupancyGrid::addHit(float rx_mm, float ry_mm, float rth_rad,
                           float angle_deg, float dist_mm) {
    addScan(rx_mm, ry_mm, rth_rad, {{angle_deg, dist_mm}});
}

uint8_t OccupancyGrid::toBytesReadonly(int cx, int cy) const {
    std::lock_guard<std::mutex> lk(mutex_);
    if (cx < 0 || cx >= W_ || cy < 0 || cy >= H_) return 50;
    int v = cells_[cy * W_ + cx];
    if (v == 0) return 50;
    int r = 50 + v / 2;
    if (r < 0)   r = 0;
    if (r > 100) r = 100;
    return (uint8_t)r;
}

std::vector<uint8_t> OccupancyGrid::toBytes() const {
    std::lock_guard<std::mutex> lk(mutex_);
    std::vector<uint8_t> out(cells_.size());
    for (size_t i = 0; i < cells_.size(); ++i) {
        int v = cells_[i];
        if (v == 0) { out[i] = 50; continue; }
        int r = 50 + v / 2;
        if (r < 0)   r = 0;
        if (r > 100) r = 100;
        out[i] = (uint8_t)r;
    }
    return out;
}

std::vector<uint8_t> OccupancyGrid::toBytesRegion(int x0, int y0,
                                                  int x1, int y1) const {
    std::lock_guard<std::mutex> lk(mutex_);
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= W_) x1 = W_ - 1;
    if (y1 >= H_) y1 = H_ - 1;
    if (x1 < x0 || y1 < y0) return {};

    int w = x1 - x0 + 1;
    int h = y1 - y0 + 1;
    std::vector<uint8_t> out((size_t)w * h);
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            int v = cells_[(size_t)(y0 + y) * W_ + (x0 + x)];
            int r = (v == 0) ? 50 : 50 + v / 2;
            if (r < 0)   r = 0;
            if (r > 100) r = 100;
            out[(size_t)y * w + x] = (uint8_t)r;
        }
    }
    return out;
}

bool OccupancyGrid::takeDirtyRect(int& x0, int& y0, int& x1, int& y1) {
    std::lock_guard<std::mutex> lk(mutex_);
    if (dirty_x0_ > dirty_x1_ || dirty_y0_ > dirty_y1_) return false;
    x0 = std::max(0, dirty_x0_ - 2);
    y0 = std::max(0, dirty_y0_ - 2);
    x1 = std::min(W_ - 1, dirty_x1_ + 2);
    y1 = std::min(H_ - 1, dirty_y1_ + 2);
    dirty_x0_ = INT32_MAX; dirty_y0_ = INT32_MAX;
    dirty_x1_ = -1;        dirty_y1_ = -1;
    return true;
}

std::vector<uint8_t> OccupancyGrid::toDistanceBytes() const {
    std::lock_guard<std::mutex> lock(mutex_);
    std::vector<uint8_t> out(dist_.size() * 2);
    for (size_t i = 0; i < dist_.size(); ++i) {
        out[i*2]     = (uint8_t)(dist_[i] & 0xFF);
        out[i*2 + 1] = (uint8_t)((dist_[i] >> 8) & 0xFF);
    }
    return out;
}

bool OccupancyGrid::savePgm(const std::string& path) const {
    std::lock_guard<std::mutex> lk(mutex_);
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    f << "P5\n" << W_ << " " << H_ << "\n255\n";
    for (int y = H_ - 1; y >= 0; --y) {
        for (int x = 0; x < W_; ++x) {
            int v = cells_[y * W_ + x];
            uint8_t p;
            if (v == 0) p = 128;
            else if (v > 0) p = (uint8_t)std::min(255, 255 - v * 2);
            else p = (uint8_t)std::min(255, 255 + v * 2);
            f.write((char*)&p, 1);
        }
    }
    LOGLINE("[Grid] saved " << path);
    return true;
}