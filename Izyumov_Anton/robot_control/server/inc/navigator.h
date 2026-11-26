#ifndef NAVIGATOR_H
#define NAVIGATOR_H

#include <vector>
#include <utility>
#include <atomic>
#include <mutex>
#include <functional>
#include <string>
#include "slamnode.h"
#include "occupancygrid.h"

class Navigator {
public:
    using SendMoveFn = std::function<void(const std::string&)>;

    Navigator();
    ~Navigator();

    void attach(SlamNode* slam, SendMoveFn send);
    void detach();

    bool setGoal(int x_mm, int y_mm);
    void cancel();

    bool hasGoal() const { return have_goal_; }

    std::vector<std::pair<int,int>> currentPath() const;

private:
    void loop();
    std::vector<std::pair<int,int>> plan(int sx, int sy, int gx, int gy);

    SlamNode* slam_ = nullptr;
    SendMoveFn send_;

    std::atomic<bool> running_{false};
    std::thread thread_;

    mutable std::mutex mutex_;
    bool have_goal_ = false;
    int goal_cx_ = 0, goal_cy_ = 0;
    std::vector<std::pair<int,int>> path_;

    int         turn_dir_ = 0;
    std::string last_cmd_;
};

#endif