#ifndef SERVER_H
#define SERVER_H

#include <string>
#include <thread>
#include <atomic>
#include <mutex>
#include <set>
#include <deque>
#include <cstdint>
#include <memory>
#include <gst/gst.h>
#include "arduinoclient.h"
#include "telemetrylogger.h"
#include "slamnode.h"
#include "navigator.h"

class Server {
public:
    Server(int port,
           const std::string& arduinoDevice,
           int arduinoBaud,
           const std::string& videoSource,
           const std::string& lidarDevice = std::string());
    ~Server();

    bool start();
    void stop();

private:
    void acceptLoop();
    void handleClient(int fd, const std::string& clientIp);
    void handleCommand(int fd, const std::string& clientIp,
                       const std::string& line);
    void startVideo(const std::string& clientIp);
    void stopVideo();
    void sendLine(int fd, const std::string& line);
    void broadcast(const std::string& line);
    void broadcastPath();

    void onArduinoLine(const std::string& line);
    void onArduinoState(bool connected);

    void logArduinoLine(const std::string& line);
    void pollLoop();

    bool ensureArduinoOpen();
    void closeArduino();

    bool sendMoveToArduino(const std::string& baseCmd,
                           const std::string& dir,
                           bool cont);

    struct MissionPose {
        float x_mm = 0, y_mm = 0, th_rad = 0;
        bool  valid = false;
    };

    void onNavigatorEvent(const std::string& evt);
    void resetMission();

    std::mutex  mission_mutex_;
    MissionPose mission_home_;
    bool        mission_active_  = false;
    bool        return_pending_  = false;
    bool        returning_now_   = false;

    enum class MissionRun {
        Idle,
        DrivingForward,
        Capturing,
        TurningBack,
        Returning,
        Complete
    };

    void missionStart();
    void missionCancel();
    void missionTick();

    mutable std::mutex  missionRunMutex_;
    MissionRun          missionRun_        = MissionRun::Idle;
    int64_t             missionFwdMs_      = 0;
    int64_t             missionFwdStart_   = 0;
    int64_t             missionStateStart_ = 0;

    std::atomic<bool> lastBlocked_{false};
    std::atomic<int>  lastDistCm_{-1};

    struct MoveRecord {
        std::string dir;
        int64_t     ms;
    };
    void recordMove(const std::string& dir);
    void recoverPath();

    static constexpr int     MAX_HISTORY   = 5;
    static constexpr int64_t MAX_LINEAR_MS = 5000;
    static constexpr int64_t MIN_MOVE_MS   = 50;

    std::mutex              hist_mutex_;
    std::deque<MoveRecord>  moveHistory_;
    std::string             currentMove_;
    int64_t                 currentMoveStartMs_ = 0;
    int                     lastTurn90Ms_       = 200;

    std::mutex   recovery_mutex_;
    std::thread  recovery_thread_;
    bool         recoveryConsumed_ = false;

    int port_;
    int listen_fd_ = -1;
    std::atomic<bool> running_{false};
    std::thread accept_thread_;

    std::mutex    clients_mutex_;
    std::set<int> clients_;

    ArduinoClient arduino_;
    std::string   arduino_device_;
    int           arduino_baud_ = 9600;

    std::mutex   video_mutex_;
    GstElement  *pipeline_ = nullptr;
    std::string  current_client_ip_;
    std::string  video_source_;

    int video_bitrate_ = 800;
    int video_width_   = 640;
    int video_height_  = 480;

    std::string lidar_device_;
    std::unique_ptr<SlamNode>  slam_;
    std::unique_ptr<Navigator> navigator_;
    std::atomic<bool> slam_enabled_{false};

    TelemetryLogger   telemetry_;
    std::thread       poll_thread_;
    std::atomic<bool> auto_poll_{false};
};

#endif