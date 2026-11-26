#ifndef LIDARREADER_H
#define LIDARREADER_H

#include <string>
#include <vector>
#include <functional>
#include <atomic>
#include <thread>
#include <cstdint>

struct LidarPoint {
    float angle_deg;
    float dist_mm;
};

struct LidarScan {
    std::vector<LidarPoint> points;
    double timestamp_sec = 0.0;
};

class LidarReader {
public:
    using ScanCallback = std::function<void(const LidarScan&)>;

    LidarReader() = default;
    ~LidarReader();

    bool open(const std::string& device, int baud = 230400);
    void close();
    bool isOpen() const { return fd_ >= 0; }

    void setScanCallback(ScanCallback cb) { cb_ = std::move(cb); }

private:
    void readLoop();
    void feedByte(uint8_t b);
    void parsePacket(const uint8_t* p, size_t len);

    static uint8_t crc8(const uint8_t* data, size_t len);

    int fd_ = -1;
    std::atomic<bool> running_{false};
    std::thread thread_;
    ScanCallback cb_;

    uint8_t buf_[64];
    int     buf_len_ = 0;
    LidarScan scan_;

    float last_end_deg_ = -1.0f;

    uint32_t pkts_ok_    = 0;
    uint32_t pkts_crc_   = 0;
    uint32_t pkts_drop_  = 0;
    uint32_t scans_sent_ = 0;
    int64_t  last_diag_ms_ = 0;
};

#endif