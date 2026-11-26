#ifndef LOGGING_H
#define LOGGING_H

#include <mutex>
#include <iostream>

inline std::mutex& logMutex() {
    static std::mutex m;
    return m;
}

#define LOGLINE(expr) do { \
    std::lock_guard<std::mutex> _lk(logMutex()); \
    std::cout << expr << std::endl; \
} while (0)

#endif