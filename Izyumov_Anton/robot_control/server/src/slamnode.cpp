#include "slamnode.h"
#include "scanmatcher.h"
#include "logging.h"
#include <cmath>
#include <chrono>
#include <algorithm>

static int64_t steady_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(
        steady_clock::now().time_since_epoch()).count();
}

static SlamNode::Motion parseMotion(const std::string& d) {
    if (d == "forward" || d == "fwd")      return SlamNode::Motion::Fwd;
    if (d == "back"    || d == "backward") return SlamNode::Motion::Back;
    if (d == "left")                       return SlamNode::Motion::Left;
    if (d == "right")                      return SlamNode::Motion::Right;
    return SlamNode::Motion::Stop;
}

static inline float normAngle(float a) {
    while (a >  (float)M_PI) a -= 2.0f * (float)M_PI;
    while (a < -(float)M_PI) a += 2.0f * (float)M_PI;
    return a;
}

SlamNode::SlamNode() {}
SlamNode::~SlamNode() { stop(); }

void SlamNode::applyDelta(Pose& p, Motion kind, float dt_sec,
                          float mm_s, float deg_s,
                          bool skip_rotation) {
    switch (kind) {
        case Motion::Fwd:
            p.x_mm += std::cos(p.th_rad) * mm_s * dt_sec;
            p.y_mm += std::sin(p.th_rad) * mm_s * dt_sec;
            break;
        case Motion::Back:
            p.x_mm -= std::cos(p.th_rad) * mm_s * dt_sec;
            p.y_mm -= std::sin(p.th_rad) * mm_s * dt_sec;
            break;
        case Motion::Left:
            if (!skip_rotation)
                p.th_rad += deg_s * dt_sec * (float)M_PI / 180.0f;
            break;
        case Motion::Right:
            if (!skip_rotation)
                p.th_rad -= deg_s * dt_sec * (float)M_PI / 180.0f;
            break;
        default: break;
    }
}

void SlamNode::applyMotion(Motion kind, int64_t end_ms) {
    int64_t now = steady_ms();
    bool skip_rot = false;
    {
        std::lock_guard<std::mutex> lk(yaw_mutex_);
        skip_rot = use_external_yaw_;
    }

    {
        std::lock_guard<std::mutex> lk(motion_mutex_);
        if (motion_kind_ != Motion::Stop && motion_last_ms_ != 0) {
            int64_t apply_until = now;
            if (motion_end_ms_ != 0 && motion_end_ms_ < apply_until)
                apply_until = motion_end_ms_;
            int64_t elapsed = apply_until - motion_last_ms_;
            if (elapsed > 0) {
                float dt = elapsed / 1000.0f;
                std::lock_guard<std::mutex> plk(pose_mutex_);
                applyDelta(pose_, motion_kind_, dt,
                           mm_per_sec_full_, deg_per_sec_full_, skip_rot);
            }
        }
        motion_kind_    = kind;
        motion_end_ms_  = end_ms;
        motion_last_ms_ = now;
    }

    Pose p = pose();
    if (pose_cb_) pose_cb_(p);
}

void SlamNode::onMoveCommand(const std::string& dir, int durationMs) {
    Motion k = parseMotion(dir);
    if (k == Motion::Stop) {
        applyMotion(Motion::Stop, 0);
        return;
    }
    int64_t end = steady_ms() + std::max(1, durationMs);
    applyMotion(k, end);
}

void SlamNode::setMotionContinuous(const std::string& dir) {
    Motion k = parseMotion(dir);
    applyMotion(k, 0);
}

void SlamNode::integrateMotion() {
    int64_t now = steady_ms();
    Motion kind;
    int64_t elapsed_ms = 0;
    bool use_ext = false;
    float ext_yaw = 0.0f;

    {
        std::lock_guard<std::mutex> lk(yaw_mutex_);
        use_ext = use_external_yaw_;
        ext_yaw = external_yaw_rad_;
    }

    {
        std::lock_guard<std::mutex> lk(motion_mutex_);
        kind = motion_kind_;
        if (motion_last_ms_ == 0) { motion_last_ms_ = now; return; }

        int64_t apply_until = now;
        if (motion_end_ms_ != 0 && motion_end_ms_ < apply_until)
            apply_until = motion_end_ms_;

        elapsed_ms = apply_until - motion_last_ms_;
        motion_last_ms_ = now;

        if (motion_end_ms_ != 0 && now >= motion_end_ms_) {
            motion_kind_   = Motion::Stop;
            motion_end_ms_ = 0;
            kind = Motion::Stop;
        }
    }

    {
        std::lock_guard<std::mutex> plk(pose_mutex_);
        if (elapsed_ms > 0 && kind != Motion::Stop) {
            float dt = elapsed_ms / 1000.0f;
            applyDelta(pose_, kind, dt,
                       mm_per_sec_full_, deg_per_sec_full_,
                       /*skip_rotation=*/use_ext);
        }
        if (use_ext) {
            pose_.th_rad = ext_yaw;
        }
    }

    Pose p = pose();
    if (pose_cb_) pose_cb_(p);
}

bool SlamNode::start(const std::string& lidarDevice, int lidarBaud) {
    if (running_) return true;

    grid_.reset(20000, 20000, 50);
    first_scan_accepted_ = false;
    have_last_add_ = false;

    {
        std::lock_guard<std::mutex> lk(motion_mutex_);
        motion_kind_ = Motion::Stop;
        motion_end_ms_ = 0;
        motion_last_ms_ = 0;
    }
    {
        std::lock_guard<std::mutex> lk(yaw_mutex_);
        external_yaw_rad_ = 0.0f;
        yaw_offset_rad_   = 0.0f;
        use_external_yaw_ = false;
        yaw_offset_set_   = false;
    }

    lidar_.setScanCallback([this](const LidarScan& s){ onScan(s); });
    if (!lidar_.open(lidarDevice, lidarBaud)) {
        LOGLINE("[SLAM] lidar open failed");
        return false;
    }

    running_ = true;
    tick_thread_ = std::thread([this](){
        while (running_) {
            std::this_thread::sleep_for(std::chrono::milliseconds(50));
            integrateMotion();
        }
    });
    LOGLINE("[SLAM] started");
    return true;
}

void SlamNode::stop() {
    if (!running_) return;
    running_ = false;
    if (tick_thread_.joinable()) tick_thread_.join();
    lidar_.close();
    LOGLINE("[SLAM] stopped");
}

SlamNode::Pose SlamNode::pose() const {
    std::lock_guard<std::mutex> lk(pose_mutex_);
    return pose_;
}

void SlamNode::setPose(float x_mm, float y_mm, float th_rad) {
    std::lock_guard<std::mutex> lk(pose_mutex_);
    pose_.x_mm = x_mm; pose_.y_mm = y_mm; pose_.th_rad = th_rad;
    {
        std::lock_guard<std::mutex> ylk(yaw_mutex_);
        yaw_offset_set_ = false;
    }
}

void SlamNode::setExternalYawRad(float yaw_rad) {
    std::lock_guard<std::mutex> lk(yaw_mutex_);

    if (!yaw_offset_set_) {
        float cur_th;
        {
            std::lock_guard<std::mutex> plk(pose_mutex_);
            cur_th = pose_.th_rad;
        }
        yaw_offset_rad_ = yaw_rad - cur_th;
        yaw_offset_set_ = true;
        LOGLINE("[SLAM] yaw offset set: " << yaw_offset_rad_);
    }

    external_yaw_rad_ = yaw_rad - yaw_offset_rad_;
    use_external_yaw_ = true;
}

void SlamNode::setOdomCalibration(float mm, float deg) {
    mm_per_sec_full_  = mm;
    deg_per_sec_full_ = deg;
}

void SlamNode::clearMap() {
    grid_.clear();
    first_scan_accepted_ = false;
    have_last_add_ = false;
    LOGLINE("[SLAM] map cleared");
}

void SlamNode::onScan(const LidarScan& scan) {
    if (scan.points.empty()) return;

    Pose init = pose();

    float init_th = init.th_rad;
    {
        std::lock_guard<std::mutex> lk(yaw_mutex_);
        if (use_external_yaw_) init_th = external_yaw_rad_;
    }

    std::vector<std::pair<float,float>> pts;
    pts.reserve(scan.points.size());
    for (const auto& p : scan.points) pts.push_back({p.angle_deg, p.dist_mm});

    float x = init.x_mm, y = init.y_mm, th = init_th;
    bool from_slam = false;
    float match_score = 0.0f;

    if (!first_scan_accepted_) {
        first_scan_accepted_ = true;
        from_slam = false;
        LOGLINE("[SLAM] первый скан принят на позе (0,0,0)");
    } else {
        auto res = ScanMatcher::match(grid_, init.x_mm, init.y_mm,
                                      init_th, pts);
        match_score = res.score;
        if (res.ok) {
            x = res.x_mm; y = res.y_mm; th = res.th_rad;
            from_slam = true;

            {
                std::lock_guard<std::mutex> lk(yaw_mutex_);
                if (use_external_yaw_) {
                    float diff = normAngle(th - external_yaw_rad_);
                    external_yaw_rad_ += diff * 0.05f;
                }
            }
        } else {
            x = init.x_mm; y = init.y_mm; th = init_th;
            from_slam = false;
            LOGLINE("[SLAM] lost (score=" << res.score
                     << "), skip map update");
            {
                std::lock_guard<std::mutex> lk(pose_mutex_);
                pose_.from_slam = false;
            }
            if (pose_cb_) pose_cb_(pose());
            return;
        }
    }

    {
        std::lock_guard<std::mutex> lk(pose_mutex_);
        pose_.x_mm = x;
        pose_.y_mm = y;
        pose_.th_rad = th;
        pose_.from_slam = from_slam;
    }

    const float MIN_DX     = 50.0f;
    const float MIN_DTH    = 0.05f;
    const float MIN_SCORE  = 0.55f;

    float ddx = x - last_add_x_;
    float ddy = y - last_add_y_;
    float dth = std::fabs(normAngle(th - last_add_th_));

    bool moved = !have_last_add_ ||
                 (ddx*ddx + ddy*ddy) > (MIN_DX * MIN_DX) ||
                 dth > MIN_DTH;

    bool trustworthy = !have_last_add_ || (match_score >= MIN_SCORE);

    if (moved && trustworthy) {
        grid_.addScan(x, y, th, pts);
        last_add_x_ = x; last_add_y_ = y; last_add_th_ = th;
        have_last_add_ = true;
    }

    if (pose_cb_) pose_cb_(pose());
}

void SlamNode::snapshotBytes(std::vector<uint8_t>& out, int& W, int& H,
                             int& res_mm, int& ox_mm, int& oy_mm) const {
    out = grid_.toBytes();
    W = grid_.width();
    H = grid_.height();
    res_mm = grid_.resMm();
    ox_mm  = grid_.originXmm();
    oy_mm  = grid_.originYmm();
}

void SlamNode::snapshotDistances(std::vector<uint8_t>& out) const {
    out = grid_.toDistanceBytes();
}

bool SlamNode::savePgm(const std::string& path) const {
    return grid_.savePgm(path);
}