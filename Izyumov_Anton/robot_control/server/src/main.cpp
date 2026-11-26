#include <gst/gst.h>
#include <csignal>
#include <cstdlib>
#include <thread>
#include <chrono>
#include "server.h"
#include "logging.h"

static Server* g_server = nullptr;
static void onSig(int) {
    if (g_server) g_server->stop();
    std::exit(0);
}

int main(int argc, char* argv[]) {
    gst_init(&argc, &argv);
    std::signal(SIGINT,  onSig);
    std::signal(SIGTERM, onSig);

    int         port   = (argc >= 2) ? std::atoi(argv[1]) : 7000;
    std::string device = (argc >= 3) ? argv[2]            : "/dev/ttyACM0";
    int         baud   = (argc >= 4) ? std::atoi(argv[3]) : 9600;

    std::string videoSource = (argc >= 5)
        ? argv[4]
        : std::string("libcamerasrc");

    std::string lidarDevice = (argc >= 6) ? argv[5] : std::string();

    LOGLINE("Server: port=" << port
             << " arduino=" << device
             << " baud=" << baud);
    LOGLINE("Video source: " << videoSource);
    if (lidarDevice.empty())
        LOGLINE("LiDAR: (не задан, SLAM выключен)");
    else
        LOGLINE("LiDAR: " << lidarDevice);

    Server server(port, device, baud, videoSource, lidarDevice);
    g_server = &server;
    if (!server.start()) return 1;

    LOGLINE("Press Ctrl+C to stop.");
    while (true) std::this_thread::sleep_for(std::chrono::seconds(1));
    return 0;
}