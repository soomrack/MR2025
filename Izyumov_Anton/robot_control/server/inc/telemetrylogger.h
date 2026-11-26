#ifndef TELEMETRYLOGGER_H
#define TELEMETRYLOGGER_H

#include <string>
#include <fstream>
#include <mutex>

class TelemetryLogger {
public:
    TelemetryLogger() = default;
    ~TelemetryLogger();

    bool open(const std::string& path = "");
    void close();
    bool isOpen() const { return file_.is_open(); }

    void log(const std::string& tag, const std::string& line);

    void note(const std::string& text);

    const std::string& path() const { return path_; }

private:
    std::ofstream file_;
    std::string   path_;
    std::mutex    mutex_;
};

#endif