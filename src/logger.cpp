#include "logger.hpp"

#include <iostream>
#include <ctime>
#include <cstring>

Logger::Logger(const std::string& path)
    : log_path_(path)
{
    file_.open(log_path_, std::ios::app);
    if (!file_.is_open()) {
        std::cerr << "WARNING: Cannot open log file: " << log_path_
                  << " (logging to stderr only)" << std::endl;
    }
    info("=== Server started ===");
}

Logger::~Logger() {
    info("=== Server stopped ===");
    if (file_.is_open())
        file_.close();
}

std::string Logger::timestamp() {
    char buf[32];
    struct timespec ts;
    struct tm tm;

    ::clock_gettime(CLOCK_REALTIME, &ts);
    ::localtime_r(&ts.tv_sec, &tm);
    ::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);

    return buf;
}

void Logger::write(const std::string& level, const std::string& message) {
    std::lock_guard<std::mutex> lock(mutex_);

    std::string line = "[" + timestamp() + "] [" + level + "] " + message;

    // 输出到终端
    std::cout << line << std::endl;

    // 输出到文件
    if (file_.is_open()) {
        file_ << line << std::endl;
        file_.flush();
    }
}

void Logger::log(const std::string& client_ip,
                  const std::string& method,
                  const std::string& path,
                  int status,
                  const std::string& extra)
{
    std::string msg = client_ip + " \"" + method + " " + path + "\" " +
                      std::to_string(status);
    if (!extra.empty())
        msg += " " + extra;
    write("ACCESS", msg);
}

void Logger::info(const std::string& message) {
    write("INFO", message);
}

void Logger::error(const std::string& message) {
    write("ERROR", message);
}
