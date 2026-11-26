#ifndef TCPCLIENT_H
#define TCPCLIENT_H

#include <string>
#include <functional>
#include <thread>
#include <atomic>
#include <mutex>

class TCPClient {
public:
    TCPClient();
    ~TCPClient();

    using Callback = std::function<void(const std::string&)>;
    void setMessageCallback(Callback cb) { message_cb_ = std::move(cb); }
    void setErrorCallback  (Callback cb) { error_cb_   = std::move(cb); }

    bool connectTo(const std::string& ip, int port);
    void disconnect();
    bool send(const std::string& data);
    bool isConnected() const { return connected_; }

private:
    void receiveLoop();

    int fd_ = -1;
    std::atomic<bool> connected_{false};
    std::thread rx_thread_;
    std::mutex  send_mutex_;
    Callback message_cb_;
    Callback error_cb_;
};

#endif