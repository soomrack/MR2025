#include "navigator.h"
#include "logging.h"
#include <cmath>
#include <chrono>
#include <queue>
#include <algorithm>

Navigator::Navigator() {}
Navigator::~Navigator() { detach(); }

void Navigator::attach(SlamNode* slam, SendMoveFn send) {
    slam_ = slam;
    send_ = std::move(send);
    if (running_) return;
    running_ = true;
    thread_ = std::thread(&Navigator::loop, this);
}

void Navigator::detach() {
    running_ = false;
    if (thread_.joinable()) thread_.join();
    slam_ = nullptr;
}

bool Navigator::setGoal(int x_mm, int y_mm) {
    if (!slam_) return false;

    std::vector<uint8_t> bytes; int W,H,res,ox,oy;
    slam_->snapshotBytes(bytes, W, H, res, ox, oy);
    if (W == 0) return false;

    int cx = (x_mm - ox) / res;
    int cy = (y_mm - oy) / res;
    if (cx < 0 || cx >= W || cy < 0 || cy >= H) return false;

    std::lock_guard<std::mutex> lk(mutex_);
    have_goal_ = true;
    goal_cx_ = cx;
    goal_cy_ = cy;
    path_.clear();
    LOGLINE("[Nav] goal " << x_mm << "," << y_mm);
    return true;
}

void Navigator::cancel() {
    std::lock_guard<std::mutex> lk(mutex_);
    have_goal_ = false;
    path_.clear();
    if (send_) send_("/move stop");
    turn_dir_ = 0;
    last_cmd_.clear();
}

std::vector<std::pair<int,int>> Navigator::currentPath() const {
    std::lock_guard<std::mutex> lk(mutex_);
    std::vector<std::pair<int,int>> out;
    if (!slam_) return out;

    std::vector<uint8_t> bytes; int W,H,res,ox,oy;
    slam_->snapshotBytes(bytes, W, H, res, ox, oy);

    for (auto& c : path_) {
        int x_mm = ox + c.first  * res + res/2;
        int y_mm = oy + c.second * res + res/2;
        out.push_back({x_mm, y_mm});
    }
    return out;
}

std::vector<std::pair<int,int>> Navigator::plan(int sx, int sy, int gx, int gy) {
    std::vector<std::pair<int,int>> empty;
    if (!slam_) return empty;

    std::vector<uint8_t> bytes; int W,H,res,ox,oy;
    slam_->snapshotBytes(bytes, W, H, res, ox, oy);
    if (W == 0) return empty;

    auto idx = [W](int x, int y){ return y * W + x; };

    auto passable = [&](int x, int y) -> bool {
        if (x < 0 || x >= W || y < 0 || y >= H) return false;
        return bytes[idx(x, y)] < 60;
    };

    if (!passable(sx, sy)) {
        int bestd = 1 << 30, bx = -1, by = -1;
        for (int dy = -5; dy <= 5; ++dy)
            for (int dx = -5; dx <= 5; ++dx) {
                int nx = sx + dx, ny = sy + dy;
                if (!passable(nx, ny)) continue;
                int d = dx*dx + dy*dy;
                if (d < bestd) { bestd = d; bx = nx; by = ny; }
            }
        if (bx < 0) return empty;
        sx = bx; sy = by;
    }

    if (!passable(gx, gy)) {
        int bestd = 1 << 30, bx = -1, by = -1;
        for (int dy = -5; dy <= 5; ++dy)
            for (int dx = -5; dx <= 5; ++dx) {
                int nx = gx + dx, ny = gy + dy;
                if (!passable(nx, ny)) continue;
                int d = dx*dx + dy*dy;
                if (d < bestd) { bestd = d; bx = nx; by = ny; }
            }
        if (bx < 0) return empty;
        gx = bx; gy = by;
    }

    struct Node { int x, y; float f; };
    auto cmp = [](const Node& a, const Node& b){ return a.f > b.f; };
    std::priority_queue<Node, std::vector<Node>, decltype(cmp)> open(cmp);

    std::vector<float> gscore(W*H, 1e9f);
    std::vector<int>   came(W*H, -1);
    gscore[idx(sx,sy)] = 0.0f;
    open.push({sx, sy, 0.0f});

    const int dx8[] = {1,-1,0,0,1,1,-1,-1};
    const int dy8[] = {0,0,1,-1,1,-1,1,-1};
    const float cost[] = {1,1,1,1,1.414f,1.414f,1.414f,1.414f};

    while (!open.empty()) {
        auto cur = open.top(); open.pop();
        if (cur.x == gx && cur.y == gy) {
            std::vector<std::pair<int,int>> path;
            int c = idx(gx,gy);
            while (c != -1) {
                path.push_back({c % W, c / W});
                c = came[c];
            }
            std::reverse(path.begin(), path.end());
            return path;
        }
        for (int k = 0; k < 8; ++k) {
            int nx = cur.x + dx8[k], ny = cur.y + dy8[k];
            if (!passable(nx, ny)) continue;
            float ng = gscore[idx(cur.x,cur.y)] + cost[k];
            if (ng < gscore[idx(nx,ny)]) {
                gscore[idx(nx,ny)] = ng;
                came[idx(nx,ny)]   = idx(cur.x,cur.y);
                float h = std::hypot((float)(nx - gx), (float)(ny - gy));
                open.push({nx, ny, ng + h});
            }
        }
    }
    return empty;
}

void Navigator::loop() {
    int tick = 0;
    while (running_) {
        std::this_thread::sleep_for(std::chrono::milliseconds(50));
        if (!slam_ || !send_) continue;

        bool have;
        int gx, gy;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            have = have_goal_;
            gx = goal_cx_; gy = goal_cy_;
        }
        if (!have) {
            turn_dir_ = 0;
            last_cmd_.clear();
            continue;
        }

        auto pose = slam_->pose();
        std::vector<uint8_t> bytes; int W,H,res,ox,oy;
        slam_->snapshotBytes(bytes, W, H, res, ox, oy);
        if (W == 0) continue;

        int scx = (int)((pose.x_mm - ox) / res);
        int scy = (int)((pose.y_mm - oy) / res);

        if (tick % 5 == 0) {
            auto p = plan(scx, scy, gx, gy);
            bool empty_path = false;
            {
                std::lock_guard<std::mutex> lk(mutex_);
                path_ = p;
                if (path_.empty()) {
                    have_goal_ = false;
                    empty_path = true;
                }
            }
            if (empty_path) {
                send_("/move stop");
                send_("__event__ goal:unreachable");
                turn_dir_ = 0;
                last_cmd_.clear();
                continue;
            }
        }
        ++tick;

        std::pair<int,int> wp;
        {
            std::lock_guard<std::mutex> lk(mutex_);
            if (path_.empty()) continue;
            size_t i = std::min(path_.size() - 1, (size_t)6);
            wp = path_[i];
        }

        if (std::abs(wp.first - gx) <= 1 && std::abs(wp.second - gy) <= 1) {
            if (std::hypot(pose.x_mm - (ox + gx*res),
                           pose.y_mm - (oy + gy*res)) < 100.0f) {
                {
                    std::lock_guard<std::mutex> lk(mutex_);
                    have_goal_ = false;
                    path_.clear();
                }
                send_("/move stop");
                send_("__event__ goal:reached");
                turn_dir_ = 0;
                last_cmd_.clear();
                continue;
            }
        }

        int wxm = ox + wp.first  * res + res/2;
        int wym = oy + wp.second * res + res/2;
        float dx = wxm - pose.x_mm;
        float dy = wym - pose.y_mm;
        float ang = std::atan2(dy, dx);
        float err = ang - pose.th_rad;
        while (err >  (float)M_PI) err -= 2*(float)M_PI;
        while (err < -(float)M_PI) err += 2*(float)M_PI;

        const float TURN_START = 0.45f;
        const float TURN_STOP  = 0.15f;

        if (turn_dir_ == 0) {
            if      (err >  TURN_START) turn_dir_ = +1;
            else if (err < -TURN_START) turn_dir_ = -1;
        } else if (turn_dir_ > 0) {
            if (err < TURN_STOP) turn_dir_ = 0;
        } else {
            if (err > -TURN_STOP) turn_dir_ = 0;
        }

        if      (turn_dir_ > 0) {
            if (last_cmd_ != "cl") {
                send_("/move cont left");
                last_cmd_ = "cl";
            }
        } else if (turn_dir_ < 0) {
            if (last_cmd_ != "cr") {
                send_("/move cont right");
                last_cmd_ = "cr";
            }
        } else {
            if (last_cmd_ != "fw") {
                send_("/move forward");
                last_cmd_ = "fw";
            }
        }
    }
}