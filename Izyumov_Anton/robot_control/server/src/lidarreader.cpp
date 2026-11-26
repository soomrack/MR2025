#include "lidarreader.h"
#include "logging.h"
#include <cstring>
#include <cerrno>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <chrono>
#include <cmath>

static constexpr int PKT_SIZE = 47;

LidarReader::~LidarReader() { close(); }

static speed_t baudToSpeed(int baud) {
    switch (baud) {
        case 9600:   return B9600;
        case 115200: return B115200;
        case 230400: return B230400;
        case 460800: return B460800;
        default:     return B230400;
    }
}

uint8_t LidarReader::crc8(const uint8_t* data, size_t len) {
    uint8_t crc = 0;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            if (crc & 0x80) crc = (uint8_t)((crc << 1) ^ 0x4D);
            else            crc = (uint8_t)(crc << 1);
        }
    }
    return crc;
}

bool LidarReader::open(const std::string& device, int baud) {
    close();

    fd_ = ::open(device.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd_ < 0) {
        LOGLINE("[Lidar] cannot open " << device << ": " << strerror(errno));
        return false;
    }

    struct termios tty{};
    if (tcgetattr(fd_, &tty) != 0) {
        ::close(fd_); fd_ = -1; return false;
    }

    speed_t sp = baudToSpeed(baud);
    cfsetospeed(&tty, sp);
    cfsetispeed(&tty, sp);

    tty.c_cflag &= ~CSIZE;
    tty.c_cflag |= CS8 | CLOCAL | CREAD;
    tty.c_cflag &= ~(PARENB | PARODD | CSTOPB | CRTSCTS);
    tty.c_lflag &= ~(ICANON | ECHO | ECHOE | ISIG);
    tty.c_iflag &= ~(IXON | IXOFF | IXANY | INLCR | ICRNL | IGNCR | IGNBRK);
    tty.c_oflag &= ~OPOST;
    tty.c_cc[VMIN]  = 0;
    tty.c_cc[VTIME] = 1;

    if (tcsetattr(fd_, TCSANOW, &tty) != 0) {
        ::close(fd_); fd_ = -1; return false;
    }
    tcflush(fd_, TCIOFLUSH);

    running_ = true;
    thread_  = std::thread(&LidarReader::readLoop, this);

    LOGLINE("[Lidar] opened " << device << " @ " << baud);
    return true;
}

void LidarReader::close() {
    if (fd_ < 0 && !running_) return;
    running_ = false;
    if (thread_.joinable()) thread_.join();
    if (fd_ >= 0) { ::close(fd_); fd_ = -1; }
}

void LidarReader::readLoop() {
    uint8_t tmp[2048];
    while (running_) {
        const int fd = fd_;
        if (fd < 0) break;
        ssize_t n = ::read(fd, tmp, sizeof(tmp));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
                ::usleep(1000);
                continue;
            }
            break;
        }
        for (ssize_t i = 0; i < n; ++i) feedByte(tmp[i]);
    }
}

void LidarReader::feedByte(uint8_t b) {
    if (buf_len_ == 0 && b != 0x54) return;
    if (buf_len_ == 1 && b != 0x2C) {
        buf_len_ = (b == 0x54) ? 1 : 0;
        return;
    }
    if (buf_len_ >= (int)sizeof(buf_)) { buf_len_ = 0; return; }
    buf_[buf_len_++] = b;
    if (buf_len_ == PKT_SIZE) {
        parsePacket(buf_, buf_len_);
        buf_len_ = 0;
    }
}

void LidarReader::parsePacket(const uint8_t* p, size_t len) {
    if (len != PKT_SIZE) return;
    if (p[0] != 0x54 || p[1] != 0x2C) { ++pkts_drop_; return; }

    uint8_t expected = crc8(p, 46);
    if (p[46] != expected) {
        ++pkts_crc_;
        return;
    }
    ++pkts_ok_;

    const uint16_t start_raw = (uint16_t)p[4] | ((uint16_t)p[5] << 8);
    const uint16_t end_raw   = (uint16_t)p[42] | ((uint16_t)p[43] << 8);

    const float start_deg = (start_raw % 36000) * 0.01f;
    const float end_deg   = (end_raw   % 36000) * 0.01f;

    float diff = end_deg - start_deg;
    if (diff < 0) diff += 360.0f;
    const float step = diff / 11.0f;

    for (int i = 0; i < 12; ++i) {
        const uint8_t* q = p + 6 + i * 3;
        const uint16_t dist = (uint16_t)q[0] | ((uint16_t)q[1] << 8);
        if (dist == 0) continue;

        float angle_deg = start_deg + step * i;
        if (angle_deg >= 360.0f) angle_deg -= 360.0f;

        scan_.points.push_back({ angle_deg, (float)dist });
    }

    if (last_end_deg_ >= 0.0f &&
        start_deg < last_end_deg_ &&
        last_end_deg_ > 180.0f)
    {
        if (!scan_.points.empty() && cb_) {
            scan_.timestamp_sec =
                std::chrono::duration<double>(
                    std::chrono::steady_clock::now().time_since_epoch()).count();
            cb_(scan_);
            ++scans_sent_;
            scan_.points.clear();
        }
    }
    last_end_deg_ = end_deg;

    const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now().time_since_epoch()).count();
    if (last_diag_ms_ == 0) last_diag_ms_ = now_ms;
    if (now_ms - last_diag_ms_ >= 1000) {
        last_diag_ms_ = now_ms;
        LOGLINE("[Lidar] ok=" << pkts_ok_
                 << " crc_fail=" << pkts_crc_
                 << " drop=" << pkts_drop_
                 << " scans=" << scans_sent_);
    }
}