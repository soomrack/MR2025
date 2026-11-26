#include "arduinoclient.h"
#include <iostream>
#include <cstring>
#include <cerrno>
#include <unistd.h>
#include <fcntl.h>
#include <termios.h>
#include <sys/select.h>

ArduinoClient::~ArduinoClient() { close(); }

static speed_t baudToSpeed(int baud) {
    switch (baud) {
        case 9600:   return B9600;
        case 19200:  return B19200;
        case 38400:  return B38400;
        case 57600:  return B57600;
        case 115200: return B115200;
        default:     return B9600;
    }
}

bool ArduinoClient::open(const std::string& device, int baud) {
    close();

    fd_ = ::open(device.c_str(), O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (fd_ < 0) {
        std::cerr << "[Arduino] cannot open " << device << ": "
                  << std::strerror(errno) << std::endl;
        return false;
    }

    struct termios tty{};
    if (tcgetattr(fd_, &tty) != 0) {
        std::cerr << "[Arduino] tcgetattr: " << std::strerror(errno) << std::endl;
        ::close(fd_); fd_ = -1; return false;
    }

    speed_t sp = baudToSpeed(baud);
    cfsetospeed(&tty, sp);
    cfsetispeed(&tty, sp);

    tty.c_cflag &= ~CSIZE;
    tty.c_cflag |= CS8 | CLOCAL | CREAD;
    tty.c_cflag &= ~(PARENB | PARODD | CSTOPB | CRTSCTS);

    tty.c_lflag &= ~(ICANON | ECHO | ECHOE | ISIG);
    tty.c_iflag &= ~(IXON | IXOFF | IXANY);
    tty.c_iflag &= ~(INLCR | ICRNL | IGNCR | IGNBRK);
    tty.c_oflag &= ~OPOST;

    tty.c_cc[VMIN]  = 0;
    tty.c_cc[VTIME] = 1;

    if (tcsetattr(fd_, TCSANOW, &tty) != 0) {
        std::cerr << "[Arduino] tcsetattr: " << std::strerror(errno) << std::endl;
        ::close(fd_); fd_ = -1; return false;
    }

    tcflush(fd_, TCIOFLUSH);

    running_ = true;
    thread_  = std::thread(&ArduinoClient::readLoop, this);

    std::cout << "[Arduino] opened " << device << " @ " << baud << std::endl;
    if (state_cb_) state_cb_(true);
    return true;
}

void ArduinoClient::close() {
    if (fd_ < 0 && !running_) return;
    running_ = false;
    if (fd_ >= 0) {
        ::close(fd_);
        fd_ = -1;
    }
    if (thread_.joinable()) thread_.join();
    if (state_cb_) state_cb_(false);
}

bool ArduinoClient::send(const std::string& line) {
    if (fd_ < 0) return false;
    std::lock_guard<std::mutex> lk(write_mutex_);
    std::string data = line;
    if (data.empty() || data.back() != '\n') data.push_back('\n');
    size_t sent = 0;
    while (sent < data.size()) {
        ssize_t n = ::write(fd_, data.data() + sent, data.size() - sent);
        if (n < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        sent += (size_t)n;
    }
    return true;
}

void ArduinoClient::readLoop() {
    char buf[512];
    std::string pending;

    while (running_) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(fd_, &rfds);
        struct timeval tv{0, 100000};
        int r = ::select(fd_ + 1, &rfds, nullptr, nullptr, &tv);
        if (r < 0) { if (errno == EINTR) continue; break; }
        if (r == 0) continue;

        ssize_t n = ::read(fd_, buf, sizeof(buf));
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) continue;
            break;
        }
        if (n == 0) break;
        pending.append(buf, n);

        size_t start = 0;
        while (true) {
            size_t nl = pending.find('\n', start);
            if (nl == std::string::npos) { pending.erase(0, start); break; }
            std::string line = pending.substr(start, nl - start);
            start = nl + 1;
            while (!line.empty() && (line.back() == '\r' || line.back() == ' '))
                line.pop_back();
            if (!line.empty() && line_cb_) line_cb_(line);
        }
    }
    running_ = false;
}