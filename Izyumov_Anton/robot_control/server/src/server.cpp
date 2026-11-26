#include "server.h"
#include "logging.h"
#include <sstream>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <cstdlib>
#include <cerrno>
#include <cmath>
#include <cstdio>
#include <algorithm>
#include <unistd.h>
#include <sys/socket.h>
#include <sys/select.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>

static int64_t nowMs() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(
        steady_clock::now().time_since_epoch()).count();
}

static constexpr int HEARTBEAT_TIMEOUT_SEC = 10;
static constexpr int SELECT_TIMEOUT_SEC    = 2;

static const char* B64 =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

static std::string base64Encode(const std::vector<uint8_t>& bytes) {
    std::string out;
    out.reserve(((bytes.size() + 2) / 3) * 4);
    size_t i = 0;
    while (i + 3 <= bytes.size()) {
        uint32_t v = (bytes[i] << 16) | (bytes[i+1] << 8) | bytes[i+2];
        out.push_back(B64[(v >> 18) & 63]);
        out.push_back(B64[(v >> 12) & 63]);
        out.push_back(B64[(v >> 6) & 63]);
        out.push_back(B64[v & 63]);
        i += 3;
    }
    if (i + 1 == bytes.size()) {
        uint32_t v = bytes[i] << 16;
        out.push_back(B64[(v >> 18) & 63]);
        out.push_back(B64[(v >> 12) & 63]);
        out.push_back('=');
        out.push_back('=');
    } else if (i + 2 == bytes.size()) {
        uint32_t v = (bytes[i] << 16) | (bytes[i+1] << 8);
        out.push_back(B64[(v >> 18) & 63]);
        out.push_back(B64[(v >> 12) & 63]);
        out.push_back(B64[(v >> 6) & 63]);
        out.push_back('=');
    }
    return out;
}

Server::Server(int port,
               const std::string& arduinoDevice,
               int arduinoBaud,
               const std::string& videoSource,
               const std::string& lidarDevice)
    : port_(port),
      video_source_(videoSource),
      arduino_device_(arduinoDevice),
      arduino_baud_(arduinoBaud),
      lidar_device_(lidarDevice)
{
    telemetry_.open();
    telemetry_.note("server started");

    arduino_.setLineCallback ([this](const std::string& l){ onArduinoLine(l); });
    arduino_.setStateCallback([this](bool c){ onArduinoState(c); });

    LOGLINE("[Server] Arduino not opened yet (lazy open on first command)");
    if (!lidar_device_.empty())
        LOGLINE("[Server] LiDAR device: " << lidar_device_);
}

Server::~Server() { stop(); }

void Server::resetMission() {
    std::lock_guard<std::mutex> lk(mission_mutex_);
    mission_active_ = false;
    return_pending_ = false;
    returning_now_  = false;
    mission_home_   = {};
}

bool Server::sendMoveToArduino(const std::string& baseCmd,
                               const std::string& dir,
                               bool cont) {
    if (!ensureArduinoOpen()) {
        LOGLINE("[Move] arduino not opened, drop: " << baseCmd);
        return false;
    }
    if (!arduino_.send(baseCmd)) {
        LOGLINE("[Move] arduino write failed: " << baseCmd);
        return false;
    }

    if (!slam_) return true;

    if (cont) {
        slam_->setMotionContinuous(dir);
    } else if (dir == "stop") {
        slam_->setMotionContinuous("stop");
    } else {
        int ms = (dir == "left" || dir == "right") ? lastTurn90Ms_ : 500;
        slam_->onMoveCommand(dir, ms);
    }
    return true;
}

void Server::onNavigatorEvent(const std::string& evt) {
    if (evt == "goal:reached") {
        bool        doReturn   = false;
        bool        homeComing = false;
        MissionPose home;

        {
            std::lock_guard<std::mutex> lk(mission_mutex_);
            if (return_pending_) {
                return_pending_ = false;
                returning_now_  = true;
                home            = mission_home_;
                doReturn        = home.valid;
            } else if (returning_now_) {
                returning_now_  = false;
                mission_active_ = false;
                mission_home_   = {};
                homeComing      = true;
            } else if (mission_active_) {
                mission_active_ = false;
                mission_home_   = {};
            }
        }

        if (doReturn) {
            LOGLINE("[Mission] destination reached, collecting data");
            telemetry_.note("mission: destination reached, collect");
            if (arduino_.isOpen()) arduino_.send("collect");
            std::this_thread::sleep_for(std::chrono::seconds(2));

            LOGLINE("[Mission] returning home ("
                    << (int)home.x_mm << "," << (int)home.y_mm << ")");
            telemetry_.note("mission: returning home");
            if (navigator_)
                navigator_->setGoal((int)home.x_mm, (int)home.y_mm);
            broadcastPath();
        } else if (homeComing) {
            LOGLINE("[Mission] home reached, mission complete");
            telemetry_.note("mission: home reached, complete");
            broadcast("mission: complete");
        }

    } else if (evt == "goal:unreachable") {
        bool        doReturn = false;
        MissionPose home;

        {
            std::lock_guard<std::mutex> lk(mission_mutex_);
            if (return_pending_) {
                return_pending_ = false;
                returning_now_  = true;
                home            = mission_home_;
                doReturn        = home.valid;
            } else if (returning_now_) {
                returning_now_  = false;
                mission_active_ = false;
                mission_home_   = {};
            } else if (mission_active_) {
                mission_active_ = false;
                mission_home_   = {};
            }
        }

        if (doReturn) {
            LOGLINE("[Mission] destination unreachable, returning home anyway");
            if (arduino_.isOpen()) arduino_.send("move stop");
            if (slam_) slam_->setMotionContinuous("stop");
            std::this_thread::sleep_for(std::chrono::seconds(1));
            if (navigator_)
                navigator_->setGoal((int)home.x_mm, (int)home.y_mm);
            broadcastPath();
        }
    }
}

void Server::missionStart() {
    std::lock_guard<std::mutex> lk(missionRunMutex_);
    if (missionRun_ != MissionRun::Idle) {
        broadcast("mission: busy");
        return;
    }
    if (!ensureArduinoOpen()) {
        broadcast("mission: error arduino");
        return;
    }

    lastBlocked_ = false;
    lastDistCm_  = -1;

    missionFwdMs_      = 0;
    missionFwdStart_   = nowMs();
    missionStateStart_ = nowMs();
    missionRun_        = MissionRun::DrivingForward;

    telemetry_.note("mission: started");
    LOGLINE("[Mission] start");
    broadcast("mission: started");

    sendMoveToArduino("move forward cont", "forward", true);
}

void Server::missionCancel() {
    std::lock_guard<std::mutex> lk(missionRunMutex_);
    if (missionRun_ == MissionRun::Idle) return;

    if (arduino_.isOpen()) arduino_.send("move stop");
    if (slam_) slam_->setMotionContinuous("stop");

    missionRun_ = MissionRun::Idle;
    telemetry_.note("mission: cancelled");
    LOGLINE("[Mission] cancelled by user");
    broadcast("mission: cancelled");
}

void Server::missionTick() {
    MissionRun st;
    int64_t now = nowMs();
    {
        std::lock_guard<std::mutex> lk(missionRunMutex_);
        st = missionRun_;
    }
    if (st == MissionRun::Idle) return;

    bool blocked = lastBlocked_.load();
    int  dist_cm = lastDistCm_.load();

    switch (st) {
        case MissionRun::DrivingForward: {
            bool stopped = blocked || (dist_cm > 0 && dist_cm < 15);
            bool timeout = (now - missionFwdStart_) > 30000;
            if (!stopped && !timeout) break;

            {
                std::lock_guard<std::mutex> lk(missionRunMutex_);
                missionFwdMs_      = now - missionFwdStart_;
                missionStateStart_ = now;
                missionRun_        = MissionRun::Capturing;
            }
            if (arduino_.isOpen()) arduino_.send("move stop");
            if (slam_) slam_->setMotionContinuous("stop");

            LOGLINE("[Mission] at wall, fwd_ms=" << missionFwdMs_);
            telemetry_.note("mission: at wall");
            broadcast("mission: at_wall");
            break;
        }

        case MissionRun::Capturing: {
            if (now - missionStateStart_ < 1500) break;

            if (arduino_.isOpen()) arduino_.send("collect");

            if (arduino_.isOpen()) arduino_.send("turn 180");

            {
                std::lock_guard<std::mutex> lk(missionRunMutex_);
                missionStateStart_ = now;
                missionRun_        = MissionRun::TurningBack;
            }
            broadcast("mission: turning_back");
            telemetry_.note("mission: turn 180");
            break;
        }

        case MissionRun::TurningBack: {
            if (now - missionStateStart_ > 8000) {
                LOGLINE("[Mission] turn timeout");
                {
                    std::lock_guard<std::mutex> lk(missionRunMutex_);
                    missionRun_ = MissionRun::Idle;
                }
                broadcast("mission: turn_timeout");
                telemetry_.note("mission: turn timeout");
            }
            break;
        }

        case MissionRun::Returning: {
            if (now - missionStateStart_ < missionFwdMs_) break;

            if (arduino_.isOpen()) arduino_.send("move stop");
            if (slam_) slam_->setMotionContinuous("stop");

            {
                std::lock_guard<std::mutex> lk(missionRunMutex_);
                missionRun_ = MissionRun::Idle;
            }
            broadcast("mission: complete");
            telemetry_.note("mission: complete");
            LOGLINE("[Mission] complete");
            break;
        }

        case MissionRun::Idle:
        case MissionRun::Complete:
            break;
    }
}

bool Server::start() {
    listen_fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd_ < 0) { perror("socket"); return false; }

    int opt = 1;
    setsockopt(listen_fd_, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons(port_);

    if (::bind(listen_fd_, (sockaddr*)&addr, sizeof(addr)) < 0) {
        perror("bind"); ::close(listen_fd_); listen_fd_ = -1; return false;
    }
    if (::listen(listen_fd_, 5) < 0) {
        perror("listen"); ::close(listen_fd_); listen_fd_ = -1; return false;
    }

    running_ = true;
    accept_thread_ = std::thread(&Server::acceptLoop, this);
    poll_thread_   = std::thread(&Server::pollLoop,   this);

    LOGLINE("[Server] Listening on port " << port_);
    LOGLINE("[Server] Arduino device: " << arduino_device_
             << " @ " << arduino_baud_);
    LOGLINE("[Server] Video source: " << video_source_);
    LOGLINE("[Server] Telemetry log: " << telemetry_.path());

    if (!lidar_device_.empty()) {
        slam_ = std::make_unique<SlamNode>();
        if (slam_->start(lidar_device_, 230400)) {
            slam_->setPoseCallback([this](const SlamNode::Pose& p){
                char buf[128];
                snprintf(buf, sizeof(buf), "pose: %d %d %d %s",
                         (int)p.x_mm, (int)p.y_mm,
                         (int)(p.th_rad * 180.0f / (float)M_PI * 100),
                         p.from_slam ? "slam" : "odom");
                broadcast(buf);
            });

            navigator_ = std::make_unique<Navigator>();
            navigator_->attach(slam_.get(),
                [this](const std::string& cmd){
                    if (cmd.rfind("__event__ ", 0) == 0) {
                        std::string evt = cmd.substr(10);
                        LOGLINE("[Nav] event: " << evt);
                        onNavigatorEvent(evt);
                        broadcast(evt);
                    } else if (!cmd.empty() && cmd[0] == '/') {
                        std::string body = cmd.substr(1);
                        if (body.rfind("move ", 0) == 0) {
                            std::string rest = body.substr(5);
                            std::string dir  = rest;
                            bool cont = false;
                            if (dir.rfind("cont ", 0) == 0) {
                                cont = true;
                                dir = dir.substr(5);
                            }
                            size_t sp = dir.find(' ');
                            if (sp != std::string::npos)
                                dir = dir.substr(0, sp);

                            sendMoveToArduino(body, dir, cont);
                        } else if (arduino_.isOpen()) {
                            arduino_.send(body);
                        }
                    }
                });

            slam_enabled_ = true;
            telemetry_.note("SLAM started on " + lidar_device_);
            LOGLINE("[SLAM] on " << lidar_device_);
        } else {
            LOGLINE("[SLAM] не удалось запустить (" << lidar_device_ << ")");
            telemetry_.note("SLAM start failed");
            slam_.reset();
        }
    }

    return true;
}

void Server::stop() {
    running_ = false;

    if (listen_fd_ >= 0) {
        ::shutdown(listen_fd_, SHUT_RDWR);
        ::close(listen_fd_);
        listen_fd_ = -1;
    }
    if (accept_thread_.joinable()) accept_thread_.join();
    if (poll_thread_.joinable())   poll_thread_.join();

    {
        std::lock_guard<std::mutex> lk(recovery_mutex_);
        if (recovery_thread_.joinable()) recovery_thread_.join();
    }

    if (slam_) slam_->setMotionContinuous("stop");

    if (navigator_) { navigator_->detach(); navigator_.reset(); }
    if (slam_)      { slam_->stop();         slam_.reset();     }
    slam_enabled_ = false;
    resetMission();

    closeArduino();

    {
        std::lock_guard<std::mutex> lk(clients_mutex_);
        for (int fd : clients_) { ::shutdown(fd, SHUT_RDWR); ::close(fd); }
        clients_.clear();
    }
    stopVideo();

    telemetry_.note("server stopped");
    telemetry_.close();
}

bool Server::ensureArduinoOpen() {
    if (arduino_.isOpen()) return true;
    LOGLINE("[Server] opening Arduino " << arduino_device_
             << " @ " << arduino_baud_);
    telemetry_.note("opening arduino " + arduino_device_);
    bool ok = arduino_.open(arduino_device_, arduino_baud_);
    if (!ok) telemetry_.note("arduino open failed");
    return ok;
}

void Server::closeArduino() {
    if (arduino_.isOpen()) {
        telemetry_.note("closing arduino");
        arduino_.close();
    }
}

void Server::recordMove(const std::string& dir) {
    std::lock_guard<std::mutex> lk(hist_mutex_);

    if (dir == "stop") {
        if (currentMove_.empty()) return;
        int64_t dur = nowMs() - currentMoveStartMs_;
        std::string mv = currentMove_;
        currentMove_.clear();
        if (dur < MIN_MOVE_MS) return;
        if (mv == "left" || mv == "right") dur = lastTurn90Ms_;
        else if (dur > MAX_LINEAR_MS) dur = MAX_LINEAR_MS;
        moveHistory_.push_back({mv, dur});
        if ((int)moveHistory_.size() > MAX_HISTORY) moveHistory_.pop_front();
        return;
    }

    if (currentMove_ == dir) return;

    if (!currentMove_.empty()) {
        int64_t dur = nowMs() - currentMoveStartMs_;
        std::string mv = currentMove_;
        if (dur >= MIN_MOVE_MS) {
            if (mv == "left" || mv == "right") dur = lastTurn90Ms_;
            else if (dur > MAX_LINEAR_MS) dur = MAX_LINEAR_MS;
            moveHistory_.push_back({mv, dur});
            if ((int)moveHistory_.size() > MAX_HISTORY) moveHistory_.pop_front();
        }
    }
    currentMove_ = dir;
    currentMoveStartMs_ = nowMs();
}

void Server::recoverPath() {
    {
        std::lock_guard<std::mutex> lk(hist_mutex_);
        if (!currentMove_.empty()) {
            int64_t dur = nowMs() - currentMoveStartMs_;
            std::string mv = currentMove_;
            currentMove_.clear();
            if (dur >= MIN_MOVE_MS) {
                if (mv == "left" || mv == "right") dur = lastTurn90Ms_;
                else if (dur > MAX_LINEAR_MS) dur = MAX_LINEAR_MS;
                moveHistory_.push_back({mv, dur});
                if ((int)moveHistory_.size() > MAX_HISTORY)
                    moveHistory_.pop_front();
            }
        }
    }

    std::deque<MoveRecord> snapshot;
    {
        std::lock_guard<std::mutex> lk(hist_mutex_);
        snapshot = moveHistory_;
        moveHistory_.clear();
    }
    if (snapshot.empty()) {
        LOGLINE("[Recovery] история пуста");
        return;
    }
    if (!arduino_.isOpen()) {
        LOGLINE("[Recovery] Arduino не открыт");
        return;
    }
    LOGLINE("[Recovery] старт, шагов=" << snapshot.size());

    for (auto it = snapshot.rbegin(); it != snapshot.rend(); ++it) {
        const MoveRecord& m = *it;
        std::string rev;
        if      (m.dir == "forward") rev = "back";
        else if (m.dir == "back")    rev = "forward";
        else if (m.dir == "left")    rev = "right";
        else if (m.dir == "right")   rev = "left";
        else continue;

        LOGLINE("[Recovery] " << m.dir << " " << m.ms
                 << " ms -> " << rev << " " << m.ms << " ms");
        sendMoveToArduino("move " + rev, rev, false);
        std::this_thread::sleep_for(std::chrono::milliseconds(m.ms));
        if (arduino_.isOpen()) arduino_.send("move stop");
        if (slam_) slam_->setMotionContinuous("stop");
        std::this_thread::sleep_for(std::chrono::milliseconds(80));
    }
    LOGLINE("[Recovery] готово");
}

void Server::acceptLoop() {
    while (running_) {
        sockaddr_in caddr{};
        socklen_t clen = sizeof(caddr);
        int cfd = ::accept(listen_fd_, (sockaddr*)&caddr, &clen);
        if (cfd < 0) { if (!running_) break; continue; }
        std::string ip = inet_ntoa(caddr.sin_addr);
        LOGLINE("[Server] client connected: " << ip);
        {
            std::lock_guard<std::mutex> lk(clients_mutex_);
            clients_.insert(cfd);
        }
        {
            std::lock_guard<std::mutex> lk(recovery_mutex_);
            recoveryConsumed_ = false;
        }
        std::thread(&Server::handleClient, this, cfd, ip).detach();
    }
}

void Server::handleClient(int fd, const std::string& clientIp) {
    int flag = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag));

    int yes = 1;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &yes, sizeof(yes));

    int idle     = 5;
    int interval = 2;
    int count    = 3;
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPIDLE,  &idle,     sizeof(idle));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPINTVL, &interval, sizeof(interval));
    setsockopt(fd, IPPROTO_TCP, TCP_KEEPCNT,   &count,    sizeof(count));

    sendLine(fd, "welcome");
    sendLine(fd, arduino_.isOpen() ? "arduino: connected"
                                   : "arduino: not opened");
    sendLine(fd, std::string("telemetry: auto ") +
                 (auto_poll_ ? "ON" : "OFF"));
    sendLine(fd, "telemetry: log " + telemetry_.path());
    sendLine(fd, std::string("video: bitrate ") + std::to_string(video_bitrate_));
    sendLine(fd, std::string("video: resolution ") +
                 std::to_string(video_width_) + " " + std::to_string(video_height_));
    sendLine(fd, slam_enabled_ ? "slam: on" : "slam: off");

    if (slam_) {
        auto p = slam_->pose();
        char buf[128];
        snprintf(buf, sizeof(buf), "pose: %d %d %d %s",
                 (int)p.x_mm, (int)p.y_mm,
                 (int)(p.th_rad * 180.0f / (float)M_PI * 100),
                 p.from_slam ? "slam" : "odom");
        sendLine(fd, buf);
    }

    bool cleanDisconnect = false;
    auto lastActivity = std::chrono::steady_clock::now();

    char buf[4096];
    std::string pending;

    while (running_) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd, &rfds);
        struct timeval tv{ SELECT_TIMEOUT_SEC, 0 };

        int r = ::select(fd + 1, &rfds, nullptr, nullptr, &tv);
        if (r < 0) {
            if (errno == EINTR) continue;
            LOGLINE("[Server] select error on client " << clientIp
                     << ": " << strerror(errno));
            break;
        }
        if (r == 0) {
            auto now = std::chrono::steady_clock::now();
            auto sec = std::chrono::duration_cast<std::chrono::seconds>(
                        now - lastActivity).count();
            if (sec >= HEARTBEAT_TIMEOUT_SEC) {
                LOGLINE("[Server] heartbeat timeout (" << sec
                         << "s) — клиент потерян: " << clientIp);
                break;
            }
            continue;
        }

        ssize_t n = ::recv(fd, buf, sizeof(buf), 0);
        if (n <= 0) {
            LOGLINE("[Server] recv() = " << n << " (" << strerror(errno)
                     << ") от " << clientIp);
            break;
        }
        lastActivity = std::chrono::steady_clock::now();
        pending.append(buf, n);

        size_t start = 0;
        while (true) {
            size_t nl = pending.find('\n', start);
            if (nl == std::string::npos) { pending.erase(0, start); break; }
            std::string line = pending.substr(start, nl - start);
            start = nl + 1;
            while (!line.empty() &&
                   (line.back() == '\r' || line.back() == ' '))
                line.pop_back();
            if (line.empty()) continue;

            if (line == "/goodbye") {
                cleanDisconnect = true;
                LOGLINE("[Server] clean disconnect by client request");
                continue;
            }

            LOGLINE("[Server] RX: " << line);
            handleCommand(fd, clientIp, line);
        }
    }

    {
        std::lock_guard<std::mutex> lk(clients_mutex_);
        clients_.erase(fd);
    }
    ::close(fd);
    LOGLINE("[Server] client disconnected: " << clientIp
             << (cleanDisconnect ? " (clean)" : " (unclean)"));
    if (clientIp == current_client_ip_) stopVideo();

    if (cleanDisconnect) {
        if (navigator_) navigator_->cancel();
        if (arduino_.isOpen()) arduino_.send("move stop");
        if (slam_) slam_->setMotionContinuous("stop");
        missionCancel();
        resetMission();
        broadcast("path: clear");
        return;
    }

    bool isLast;
    {
        std::lock_guard<std::mutex> lk(clients_mutex_);
        isLast = clients_.empty();
    }
    if (!isLast) return;

    bool missionInFlight = false;
    {
        std::lock_guard<std::mutex> lk(mission_mutex_);
        if (mission_active_ && !returning_now_) {
            return_pending_ = true;
            missionInFlight = true;
        }
    }

    if (missionInFlight) {
        LOGLINE("[Mission] client lost — finishing goal, then auto-return home");
        telemetry_.note("client lost: auto-return after goal");
    } else if (slam_enabled_) {
        if (arduino_.isOpen()) arduino_.send("move stop");
        if (slam_) slam_->setMotionContinuous("stop");
        LOGLINE("[Mission] client lost, no active mission — stopped");
    } else {
        bool shouldRun = false;
        {
            std::lock_guard<std::mutex> lk(recovery_mutex_);
            shouldRun = !recoveryConsumed_;
            if (shouldRun) recoveryConsumed_ = true;
        }
        if (shouldRun) {
            LOGLINE("[Recovery] fallback — replay last moves");
            if (recovery_thread_.joinable()) recovery_thread_.join();
            recovery_thread_ = std::thread(&Server::recoverPath, this);
        }
    }
}

void Server::handleCommand(int fd, const std::string& clientIp,
                           const std::string& line) {
    if (line == "/ping") { sendLine(fd, "pong"); return; }

    if (line == "/video start") {
        startVideo(clientIp);
        sendLine(fd, "video started");
        return;
    }
    if (line == "/video stop") {
        stopVideo();
        sendLine(fd, "video stopped");
        return;
    }

    if (line == "/mission start") {
        sendLine(fd, "mission: accepted");
        missionStart();
        return;
    }
    if (line == "/mission cancel") {
        missionCancel();
        sendLine(fd, "mission: cancelled");
        return;
    }

    if (line == "/slam on") {
        if (!slam_ && !lidar_device_.empty()) {
            slam_ = std::make_unique<SlamNode>();
            if (!slam_->start(lidar_device_, 230400)) {
                slam_.reset();
                sendLine(fd, "slam: lidar open failed");
                return;
            }
            slam_->setPoseCallback([this](const SlamNode::Pose& p){
                char buf[128];
                snprintf(buf, sizeof(buf), "pose: %d %d %d %s",
                         (int)p.x_mm, (int)p.y_mm,
                         (int)(p.th_rad * 180.0f / (float)M_PI * 100),
                         p.from_slam ? "slam" : "odom");
                broadcast(buf);
            });
            navigator_ = std::make_unique<Navigator>();
            navigator_->attach(slam_.get(),
                [this](const std::string& cmd){
                    if (cmd.rfind("__event__ ", 0) == 0) {
                        std::string evt = cmd.substr(10);
                        LOGLINE("[Nav] event: " << evt);
                        onNavigatorEvent(evt);
                        broadcast(evt);
                    } else if (!cmd.empty() && cmd[0] == '/') {
                        std::string body = cmd.substr(1);
                        if (body.rfind("move ", 0) == 0) {
                            std::string rest = body.substr(5);
                            std::string dir  = rest;
                            bool cont = false;
                            if (dir.rfind("cont ", 0) == 0) {
                                cont = true;
                                dir = dir.substr(5);
                            }
                            size_t sp = dir.find(' ');
                            if (sp != std::string::npos)
                                dir = dir.substr(0, sp);

                            sendMoveToArduino(body, dir, cont);
                        } else if (arduino_.isOpen()) {
                            arduino_.send(body);
                        }
                    }
                });
        }
        if (!slam_) { sendLine(fd, "slam: unavailable"); return; }
        slam_enabled_ = true;
        broadcast("slam: on");
        return;
    }
    if (line == "/slam off") {
        slam_enabled_ = false;
        if (navigator_) navigator_->cancel();
        if (slam_) slam_->setMotionContinuous("stop");
        resetMission();
        broadcast("path: clear");
        broadcast("slam: off");
        return;
    }

    if (line == "/map request") {
        if (!slam_) { sendLine(fd, "map: none"); return; }
        std::vector<uint8_t> occ_bytes;
        int W = 0, H = 0, res = 0, ox = 0, oy = 0;
        slam_->snapshotBytes(occ_bytes, W, H, res, ox, oy);
        if (W <= 0 || H <= 0) { sendLine(fd, "map: none"); return; }

        char meta[128];
        snprintf(meta, sizeof(meta), "map: meta %d %d %d %d %d",
                 W, H, res, ox, oy);
        sendLine(fd, meta);

        const size_t CHUNK = 8192;
        std::string enc = base64Encode(occ_bytes);
        for (size_t off = 0; off < enc.size(); off += CHUNK)
            sendLine(fd, "map: occ bin " + enc.substr(off, CHUNK));
        sendLine(fd, "map: end");
        return;
    }

    if (line == "/map dist") {
        if (!slam_) { sendLine(fd, "map: none"); return; }
        std::vector<uint8_t> dist_bytes;
        slam_->snapshotDistances(dist_bytes);
        if (dist_bytes.empty()) { sendLine(fd, "map: dist empty"); return; }

        const size_t CHUNK = 8192;
        std::string enc = base64Encode(dist_bytes);
        for (size_t off = 0; off < enc.size(); off += CHUNK)
            sendLine(fd, "map: dist bin " + enc.substr(off, CHUNK));
        sendLine(fd, "map: end");
        return;
    }

    if (line == "/map diff") {
        if (!slam_) { sendLine(fd, "map: none"); return; }
        int x0, y0, x1, y1;
        if (!slam_->takeDirtyRect(x0, y0, x1, y1)) {
            sendLine(fd, "map: diff empty");
            return;
        }
        auto bytes = slam_->snapshotBytesRegion(x0, y0, x1, y1);
        if (bytes.empty()) { sendLine(fd, "map: diff empty"); return; }

        char meta[128];
        snprintf(meta, sizeof(meta), "map: diff %d %d %d %d",
                 x0, y0, x1, y1);
        sendLine(fd, meta);

        const size_t CHUNK = 8192;
        std::string enc = base64Encode(bytes);
        for (size_t off = 0; off < enc.size(); off += CHUNK)
            sendLine(fd, "map: bin " + enc.substr(off, CHUNK));
        sendLine(fd, "map: end");
        return;
    }

    if (line == "/map clear") {
        if (!slam_) { sendLine(fd, "map: none"); return; }
        slam_->clearMap();
        if (navigator_) navigator_->cancel();
        resetMission();
        broadcast("path: clear");
        broadcast("map: cleared");
        sendLine(fd, "map: cleared");
        return;
    }

    if (line.rfind("/map save ", 0) == 0) {
        if (!slam_) { sendLine(fd, "map: none"); return; }
        std::string p = line.substr(10);
        if (slam_->savePgm(p)) sendLine(fd, "map: saved " + p);
        else                   sendLine(fd, "map: save failed");
        return;
    }

    if (line == "/goal cancel") {
        if (navigator_) navigator_->cancel();
        if (arduino_.isOpen()) arduino_.send("move stop");
        if (slam_) slam_->setMotionContinuous("stop");
        resetMission();
        broadcast("path: clear");
        sendLine(fd, "goal: cancelled");
        return;
    }

    if (line.rfind("/goal ", 0) == 0) {
        if (!navigator_ || !slam_) {
            sendLine(fd, "goal: unreachable");
            return;
        }
        int x = 0, y = 0;
        if (sscanf(line.c_str() + 6, "%d %d", &x, &y) != 2) {
            sendLine(fd, "goal: bad args");
            return;
        }

        bool newMission = false;
        MissionPose homeNow;
        {
            std::lock_guard<std::mutex> lk(mission_mutex_);
            if (!mission_active_ || returning_now_) {
                auto p = slam_->pose();
                mission_home_ = {p.x_mm, p.y_mm, p.th_rad, true};
                homeNow = mission_home_;
                mission_active_ = true;
                return_pending_ = false;
                returning_now_  = false;
                newMission = true;
            }
        }
        if (newMission) {
            LOGLINE("[Mission] home saved: ("
                     << (int)homeNow.x_mm << "," << (int)homeNow.y_mm << ")");
            telemetry_.note("mission: home saved");
        }

        if (navigator_->setGoal(x, y)) {
            sendLine(fd, "goal: accepted");
            broadcastPath();
        } else {
            sendLine(fd, "goal: unreachable");
        }
        return;
    }

    if (line.rfind("/odom set ", 0) == 0) {
        if (!slam_) { sendLine(fd, "slam: unavailable"); return; }
        int x = 0, y = 0, deg = 0;
        if (sscanf(line.c_str() + 10, "%d %d %d", &x, &y, &deg) == 3) {
            float th = deg * (float)M_PI / 180.0f;
            slam_->setPose((float)x, (float)y, th);
            sendLine(fd, "pose: set");
        }
        return;
    }

    if (line.rfind("/odom calib ", 0) == 0) {
        if (!slam_) { sendLine(fd, "slam: unavailable"); return; }
        float mm = 0, deg = 0;
        if (sscanf(line.c_str() + 12, "%f %f", &mm, &deg) == 2) {
            slam_->setOdomCalibration(mm, deg);
            char buf[96];
            snprintf(buf, sizeof(buf), "odom: calib mm=%d deg=%d",
                     (int)mm, (int)deg);
            sendLine(fd, buf);
        }
        return;
    }

    if (line.rfind("/video bitrate ", 0) == 0) {
        int kbps = video_bitrate_;
        try { kbps = std::stoi(line.substr(15)); } catch (...) {}
        if (kbps < 100)  kbps = 100;
        if (kbps > 5000) kbps = 5000;
        std::lock_guard<std::mutex> lk(video_mutex_);
        video_bitrate_ = kbps;
        if (pipeline_) {
            GstElement *enc = gst_bin_get_by_name(GST_BIN(pipeline_), "venc");
            if (enc) {
                g_object_set(enc, "bitrate", kbps, NULL);
                gst_object_unref(enc);
            }
        }
        std::string reply = "video: bitrate " + std::to_string(video_bitrate_);
        sendLine(fd, reply);
        broadcast(reply);
        return;
    }

    if (line.rfind("/video resolution ", 0) == 0) {
        std::string rest = line.substr(18);
        size_t sp = rest.find(' ');
        int w = video_width_, h = video_height_;
        if (sp != std::string::npos) {
            try { w = std::stoi(rest.substr(0, sp)); } catch (...) {}
            try { h = std::stoi(rest.substr(sp + 1)); } catch (...) {}
        }
        if (w < 160)  w = 160;
        if (w > 1920) w = 1920;
        if (h < 120)  h = 120;
        if (h > 1080) h = 1080;

        bool needRestart = false;
        {
            std::lock_guard<std::mutex> lk(video_mutex_);
            if (w != video_width_ || h != video_height_) {
                video_width_ = w; video_height_ = h;
                needRestart = (pipeline_ != nullptr);
            }
        }
        if (needRestart) { stopVideo(); startVideo(clientIp); }
        std::string reply = "video: resolution " +
                            std::to_string(video_width_) + " " +
                            std::to_string(video_height_);
        sendLine(fd, reply);
        broadcast(reply);
        return;
    }

    if (line == "/arduino connect") {
        if (ensureArduinoOpen()) sendLine(fd, "arduino: connected");
        else                     sendLine(fd, "arduino: open failed");
        return;
    }
    if (line == "/arduino disconnect") {
        closeArduino();
        sendLine(fd, "arduino: disconnected");
        return;
    }
    if (line == "/arduino status") {
        if (arduino_.isOpen()) { arduino_.send("status"); return; }
        sendLine(fd, "arduino: not opened");
        return;
    }

    if (line == "/telemetry on" || line == "/telemetry start") {
        if (!ensureArduinoOpen()) { sendLine(fd, "arduino: open failed"); return; }
        auto_poll_ = true;
        telemetry_.note("auto-poll ON (client " + clientIp + ")");
        broadcast("telemetry: auto ON");
        return;
    }
    if (line == "/telemetry off" || line == "/telemetry stop") {
        auto_poll_ = false;
        telemetry_.note("auto-poll OFF (client " + clientIp + ")");
        broadcast("telemetry: auto OFF");
        return;
    }
    if (line == "/telemetry status") {
        sendLine(fd, std::string("telemetry: auto ") + (auto_poll_ ? "ON" : "OFF"));
        sendLine(fd, "telemetry: log " + telemetry_.path());
        return;
    }
    if (line == "/telemetry request") {
        if (!ensureArduinoOpen()) { sendLine(fd, "arduino: open failed"); return; }
        telemetry_.note("manual collect (client " + clientIp + ")");
        arduino_.send("collect");
        return;
    }

    std::string cmd;

    bool        isMove    = false;
    std::string moveDir;
    int         moveMs    = 0;
    bool        moveCont  = false;

    if (line.rfind("/move ",  0) == 0) {
        std::string rest = line.substr(6);
        std::string restCopy = rest;
        std::string dir = restCopy;
        if (dir.rfind("cont ", 0) == 0) dir = dir.substr(5);
        size_t sp = dir.find(' ');
        if (sp != std::string::npos) dir = dir.substr(0, sp);

        recordMove(dir);

        isMove   = true;
        moveDir  = dir;
        moveCont = (restCopy.rfind("cont ", 0) == 0);
        moveMs   = (dir == "left" || dir == "right") ? lastTurn90Ms_ : 500;

        cmd = "move " + rest;
    }
    else if (line.rfind("/turn ", 0) == 0) {
        cmd = "turn " + line.substr(6);
        int ms = 0;
        try { ms = std::stoi(line.substr(6)); } catch (...) {}
        if (ms != 0) {
            std::lock_guard<std::mutex> lk(hist_mutex_);
            lastTurn90Ms_ = 200;
        }
    }
    else if (line.rfind("/speed ", 0) == 0) cmd = "speed " + line.substr(7);
    else if (line == "/beep")    cmd = "beep";
    else if (line == "/collect") cmd = "collect";
    else if (line == "/auto")    cmd = "auto";
    else if (line == "/status")  cmd = "status";
    else if (line == "/help")    cmd = "help";
    else { sendLine(fd, "unknown: " + line); return; }

    if (!ensureArduinoOpen()) {
        sendLine(fd, "arduino: open failed");
        return;
    }
    if (!arduino_.send(cmd)) {
        sendLine(fd, "arduino: write failed");
        return;
    }

    if (isMove && slam_) {
        if (moveCont) {
            slam_->setMotionContinuous(moveDir);
        } else if (moveDir == "stop") {
            slam_->setMotionContinuous("stop");
        } else {
            slam_->onMoveCommand(moveDir, moveMs);
        }
    }
}

void Server::sendLine(int fd, const std::string& line) {
    std::string data = line + "\n";
    ::send(fd, data.data(), data.size(), MSG_NOSIGNAL);
}

void Server::broadcast(const std::string& line) {
    std::string data = line + "\n";
    std::vector<int> targets;
    {
        std::lock_guard<std::mutex> lk(clients_mutex_);
        targets.assign(clients_.begin(), clients_.end());
    }
    for (int fd : targets)
        ::send(fd, data.data(), data.size(), MSG_NOSIGNAL | MSG_DONTWAIT);
}

void Server::broadcastPath() {
    if (!navigator_) return;
    auto path = navigator_->currentPath();
    if (path.empty()) { broadcast("path: clear"); return; }

    std::vector<uint8_t> bytes;
    bytes.reserve(path.size() * 4);
    for (const auto& p : path) {
        int x = std::max(-32768, std::min(32767, p.first));
        int y = std::max(-32768, std::min(32767, p.second));
        bytes.push_back((uint8_t)(x & 0xFF));
        bytes.push_back((uint8_t)((x >> 8) & 0xFF));
        bytes.push_back((uint8_t)(y & 0xFF));
        bytes.push_back((uint8_t)((y >> 8) & 0xFF));
    }
    broadcast("path: bin " + base64Encode(bytes));
}

void Server::onArduinoLine(const std::string& line) {
    LOGLINE("[Arduino] " << line);
    logArduinoLine(line);

    if (slam_) {
        if (line.rfind("YAW ", 0) == 0) {
            int yaw10 = atoi(line.c_str() + 4);
            float yaw_rad = (yaw10 / 10.0f) * (float)M_PI / 180.0f;
            slam_->setExternalYawRad(yaw_rad);
        } else if (line.rfind("STATE ", 0) == 0) {
            size_t pos = line.find("yaw=");
            if (pos != std::string::npos) {
                int yaw10 = atoi(line.c_str() + pos + 4);
                float yaw_rad = (yaw10 / 10.0f) * (float)M_PI / 180.0f;
                slam_->setExternalYawRad(yaw_rad);
            }
        }
    }

    if (line.rfind("DATA ", 0) == 0 || line.rfind("STATE ", 0) == 0) {
        size_t bp = line.find(" b=");
        if (bp != std::string::npos && bp + 3 < line.size()) {
            lastBlocked_ = (line[bp + 3] == '1');
        }
        size_t dp = line.find(" d=");
        if (dp != std::string::npos) {
            lastDistCm_ = atoi(line.c_str() + dp + 3);
        }
    }

    if (line.rfind("EVT turn_done", 0) == 0) {
        std::lock_guard<std::mutex> lk(missionRunMutex_);
        if (missionRun_ == MissionRun::TurningBack) {
            missionStateStart_ = nowMs();
            missionRun_        = MissionRun::Returning;
            if (arduino_.isOpen())
                arduino_.send("move forward cont");
            if (slam_)
                slam_->setMotionContinuous("forward");
            LOGLINE("[Mission] turn done, returning");
            telemetry_.note("mission: returning");
            broadcast("mission: returning");
        }
    }

    broadcast("arduino: " + line);
}

void Server::onArduinoState(bool connected) {
    telemetry_.note(connected ? "arduino connected" : "arduino disconnected");
    broadcast(connected ? "arduino: connected" : "arduino: disconnected");
}

void Server::logArduinoLine(const std::string& line) {
    auto starts = [&](const char* p){ return line.rfind(p, 0) == 0; };
    if      (starts("DATA "))  telemetry_.log("DATA",  line);
    else if (starts("STATE ")) telemetry_.log("STATE", line);
    else if (starts("EVT "))   telemetry_.log("EVT",   line);
    else if (starts("ERR "))   telemetry_.log("ERR",   line);
    else if (starts("# "))     telemetry_.log("LOG",   line);
}

void Server::pollLoop() {
    while (running_) {
        for (int i = 0; i < 10 && running_; ++i)
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        if (!running_) break;

        missionTick();

        broadcastPath();
        if (!auto_poll_)        continue;
        if (!arduino_.isOpen()) continue;
        arduino_.send("collect");
    }
}

void Server::startVideo(const std::string& clientIp) {
    std::lock_guard<std::mutex> lk(video_mutex_);
    if (pipeline_) return;
    current_client_ip_ = clientIp;

    std::ostringstream d;
    d << video_source_
      << " ! video/x-raw,width="  << video_width_
      << ",height=" << video_height_ << ",framerate=30/1"
      << " ! queue max-size-buffers=4 leaky=downstream"
      << " ! videoconvert"
      << " ! video/x-raw,format=I420"
      << " ! x264enc name=venc tune=zerolatency speed-preset=ultrafast"
         " bitrate=" << video_bitrate_ << " key-int-max=20 bframes=0"
      << " ! video/x-h264,profile=baseline"
      << " ! rtph264pay config-interval=1 pt=96"
      << " ! udpsink host=" << clientIp << " port=7001 sync=false async=false";

    GError *err = nullptr;
    pipeline_ = gst_parse_launch(d.str().c_str(), &err);
    if (!pipeline_ || err) {
        LOGLINE("[Server] pipeline error: " << (err ? err->message : "?"));
        if (err) g_error_free(err);
        if (pipeline_) { gst_object_unref(pipeline_); pipeline_ = nullptr; }
        return;
    }

    GstBus *bus = gst_element_get_bus(pipeline_);
    gst_bus_add_signal_watch(bus);
    g_signal_connect(bus, "message::error",
        G_CALLBACK(+[](GstBus*, GstMessage* msg, gpointer){
            GError *e = nullptr; gchar *dbg = nullptr;
            gst_message_parse_error(msg, &e, &dbg);
            LOGLINE("[Server] GST error: " << (e ? e->message : "?")
                     << " (" << (dbg ? dbg : "") << ")");
            if (e) g_error_free(e);
            if (dbg) g_free(dbg);
        }), nullptr);
    g_signal_connect(bus, "message::warning",
        G_CALLBACK(+[](GstBus*, GstMessage* msg, gpointer){
            GError *e = nullptr; gchar *dbg = nullptr;
            gst_message_parse_warning(msg, &e, &dbg);
            LOGLINE("[Server] GST warning: " << (e ? e->message : "?")
                     << " (" << (dbg ? dbg : "") << ")");
            if (e) g_error_free(e);
            if (dbg) g_free(dbg);
        }), nullptr);
    gst_object_unref(bus);

    gst_element_set_state(pipeline_, GST_STATE_PLAYING);
    LOGLINE("[Server] video -> " << clientIp << ":7001");
}

void Server::stopVideo() {
    std::lock_guard<std::mutex> lk(video_mutex_);
    if (pipeline_) {
        gst_element_set_state(pipeline_, GST_STATE_NULL);
        gst_object_unref(pipeline_);
        pipeline_ = nullptr;
        LOGLINE("[Server] video stopped");
    }
    current_client_ip_.clear();
}