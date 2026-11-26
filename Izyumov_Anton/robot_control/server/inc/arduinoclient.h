#ifndef ARDUINOCLIENT_H
#define ARDUINOCLIENT_H

#include <string>
#include <functional>
#include <atomic>
#include <thread>
#include <mutex>

class ArduinoClient {
public:
    using LineCallback  = std::function<void(const std::string&)>;
    using StateCallback = std::function<void(bool connected)>;

    ArduinoClient() = default;
    ~ArduinoClient();

    bool open(const std::string& device, int baud);
    void close();
    bool isOpen() const { return fd_ >= 0; }

    bool send(const std::string& line);

    void setLineCallback (LineCallback  cb) { line_cb_  = std::move(cb); }
    void setStateCallback(StateCallback cb) { state_cb_ = std::move(cb); }

private:
    void readLoop();

    int  fd_ = -1;
    std::atomic<bool> running_{false};
    std::thread thread_;
    std::mutex  write_mutex_;
    LineCallback  line_cb_;
    StateCallback state_cb_;
};

#endif