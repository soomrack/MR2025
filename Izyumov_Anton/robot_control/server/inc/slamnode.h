#ifndef SLAMNODE_H
#define SLAMNODE_H

#include <string>
#include <atomic>
#include <mutex>
#include <thread>
#include <vector>
#include <functional>
#include <cstdint>
#include "occupancygrid.h"
#include "lidarreader.h"

class SlamNode {
public:
    struct Pose {
        float x_mm = 0, y_mm = 0, th_rad = 0;
        bool  from_slam = false;
    };

    enum class Motion : int8_t { Stop=0, Fwd, Back, Left, Right };

    SlamNode();
    ~SlamNode();

    bool start(const std::string& lidarDevice, int lidarBaud = 230400);
    void stop();
    bool isRunning() const { return running_; }

    void onMoveCommand(const std::string& dir, int durationMs);
    void setMotionContinuous(const std::string& dir);

    Pose pose() const;
    void setPose(float x_mm, float y_mm, float th_rad);

    void setExternalYawRad(float yaw_rad);
    bool hasExternalYaw() const { return use_external_yaw_; }

    void snapshotBytes(std::vector<uint8_t>& out, int& W, int& H,
                       int& res_mm, int& ox_mm, int& oy_mm) const;
    void snapshotDistances(std::vector<uint8_t>& out) const;

    bool takeDirtyRect(int& x0, int& y0, int& x1, int& y1) {
        return grid_.takeDirtyRect(x0, y0, x1, y1);
    }
    std::vector<uint8_t> snapshotBytesRegion(int x0, int y0, int x1, int y1) const {
        return grid_.toBytesRegion(x0, y0, x1, y1);
    }

    bool savePgm(const std::string& path) const;
    void clearMap();

    void setOdomCalibration(float mm_per_sec_full, float deg_per_sec_full);
    float odomMmPerSec()  const { return mm_per_sec_full_;  }
    float odomDegPerSec() const { return deg_per_sec_full_; }

    using PoseCallback = std::function<void(const Pose&)>;
    void setPoseCallback(PoseCallback cb) { pose_cb_ = std::move(cb); }

private:
    void onScan(const LidarScan& scan);
    void integrateMotion();
    void applyMotion(Motion kind, int64_t end_ms);

    static void applyDelta(Pose& p, Motion kind, float dt_sec,
                           float mm_s, float deg_s,
                           bool skip_rotation);

    OccupancyGrid grid_;
    LidarReader   lidar_;

    mutable std::mutex pose_mutex_;
    Pose pose_;

    mutable std::mutex yaw_mutex_;
    float external_yaw_rad_ = 0.0f;
    float yaw_offset_rad_   = 0.0f;
    bool  use_external_yaw_ = false;
    bool  yaw_offset_set_   = false;

    mutable std::mutex motion_mutex_;
    Motion  motion_kind_    = Motion::Stop;
    int64_t motion_end_ms_  = 0;
    int64_t motion_last_ms_ = 0;

    float mm_per_sec_full_  = 250.0f;
    float deg_per_sec_full_ = 225.0f;

    std::atomic<bool> running_{false};
    std::thread tick_thread_;

    bool first_scan_accepted_ = false;

    bool  have_last_add_ = false;
    float last_add_x_ = 0, last_add_y_ = 0, last_add_th_ = 0;

    PoseCallback pose_cb_;
};

#endif