#include "telemetrylogger.h"
#include "logging.h"
#include <sstream>
#include <iomanip>
#include <chrono>
#include <ctime>

TelemetryLogger::~TelemetryLogger() { close(); }

static std::string nowStr() {
    auto now = std::chrono::system_clock::now();
    auto t   = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_r(&t, &tm);
    std::ostringstream os;
    os << std::put_time(&tm, "%Y-%m-%d %H:%M:%S");
    return os.str();
}

static std::string defaultName() {
    auto now = std::chrono::system_clock::now();
    auto t   = std::chrono::system_clock::to_time_t(now);
    std::tm tm{};
    localtime_r(&t, &tm);
    std::ostringstream os;
    os << "telemetry_" << std::put_time(&tm, "%Y%m%d_%H%M%S") << ".log";
    return os.str();
}

bool TelemetryLogger::open(const std::string& path) {
    std::lock_guard<std::mutex> lk(mutex_);
    if (file_.is_open()) file_.close();

    path_ = path.empty() ? defaultName() : path;
    file_.open(path_, std::ios::out | std::ios::app);
    if (!file_.is_open()) {
        LOGLINE("[Telemetry] cannot open " << path_);
        return false;
    }
    file_ << "# telemetry log started at " << nowStr() << std::endl;
    file_.flush();
    LOGLINE("[Telemetry] logging to " << path_);
    return true;
}

void TelemetryLogger::close() {
    std::lock_guard<std::mutex> lk(mutex_);
    if (file_.is_open()) {
        file_ << "# telemetry log closed at " << nowStr() << std::endl;
        file_.close();
    }
}

void TelemetryLogger::log(const std::string& tag, const std::string& line) {
    std::lock_guard<std::mutex> lk(mutex_);
    if (!file_.is_open()) return;
    file_ << "[" << nowStr() << "] " << tag << " " << line << std::endl;
}

void TelemetryLogger::note(const std::string& text) {
    std::lock_guard<std::mutex> lk(mutex_);
    if (!file_.is_open()) return;
    file_ << "[" << nowStr() << "] # " << text << std::endl;
}