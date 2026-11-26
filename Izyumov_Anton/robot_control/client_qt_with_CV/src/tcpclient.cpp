#include "tcpclient.h"
#include <sys/socket.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <arpa/inet.h>
#include <unistd.h>
#include <cstring>

TCPClient::TCPClient() {}
TCPClient::~TCPClient() { disconnect(); }

bool TCPClient::connectTo(const std::string& ip, int port) {
    disconnect();

    fd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (fd_ < 0) return false;

    int flag = 1;
    setsockopt(fd_, IPPROTO_TCP, TCP_NODELAY, &flag, sizeof(flag));

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port   = htons(port);
    addr.sin_addr.s_addr = inet_addr(ip.c_str());

    if (::connect(fd_, (sockaddr*)&addr, sizeof(addr)) < 0) {
        ::close(fd_); fd_ = -1; return false;
    }

    connected_ = true;
    rx_thread_ = std::thread(&TCPClient::receiveLoop, this);
    return true;
}

void TCPClient::disconnect() {
    if (fd_ < 0 && !connected_) return;
    connected_ = false;
    if (fd_ >= 0) {
        ::shutdown(fd_, SHUT_RDWR);
        ::close(fd_);
        fd_ = -1;
    }
    if (rx_thread_.joinable()) rx_thread_.join();
}

bool TCPClient::send(const std::string& data) {
    if (!connected_ || fd_ < 0) return false;
    std::lock_guard<std::mutex> lk(send_mutex_);
    std::string line = data;
    if (line.empty() || line.back() != '\n') line.push_back('\n');
    size_t sent = 0;
    while (sent < line.size()) {
        ssize_t n = ::send(fd_, line.data() + sent,
                           line.size() - sent, MSG_NOSIGNAL);
        if (n <= 0) { connected_ = false; return false; }
        sent += (size_t)n;
    }
    return true;
}

void TCPClient::receiveLoop() {
    char buf[4096];
    std::string pending;
    while (connected_) {
        ssize_t n = ::recv(fd_, buf, sizeof(buf), 0);
        if (n <= 0) break;
        pending.append(buf, n);

        size_t start = 0;
        while (true) {
            size_t nl = pending.find('\n', start);
            if (nl == std::string::npos) { pending.erase(0, start); break; }
            std::string line = pending.substr(start, nl - start);
            if (!line.empty() && message_cb_) message_cb_(line);
            start = nl + 1;
        }
    }
    if (connected_) {
        connected_ = false;
        if (error_cb_) error_cb_("Connection lost");
    }
}