#include "logger.hpp"

#include <iostream>
#include <ctime>
#include <cstring>

/**
 * @brief 构造 Logger，以追加模式打开日志文件
 * @param path 日志文件路径
 *
 * 若文件打开失败，仅输出到 stderr 并继续运行。
 */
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

/**
 * @brief 析构，关闭日志文件
 */
Logger::~Logger() {
    info("=== Server stopped ===");
    if (file_.is_open())
        file_.close();
}

/**
 * @brief 生成当前时间字符串（格式：YYYY-MM-DD HH:MM:SS）
 * @return 时间字符串
 */
std::string Logger::timestamp() {
    char buf[32];
    struct timespec ts;
    struct tm tm;

    ::clock_gettime(CLOCK_REALTIME, &ts);
    ::localtime_r(&ts.tv_sec, &tm);
    ::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M:%S", &tm);

    return buf;
}

/**
 * @brief 写入日志条目（线程安全）
 * @param level   日志级别（INFO / ERROR / ACCESS）
 * @param message 日志内容
 *
 * 同时输出到终端（std::cout）和日志文件。
 */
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

/**
 * @brief 记录 HTTP 访问日志
 * @param client_ip 客户端 IP
 * @param method    HTTP 方法
 * @param path      请求路径
 * @param status    响应状态码
 * @param extra     附加信息
 */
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

/**
 * @brief 记录 INFO 级别日志
 * @param message 日志内容
 */
void Logger::info(const std::string& message) {
    write("INFO", message);
}

/**
 * @brief 记录 ERROR 级别日志
 * @param message 错误内容
 */
void Logger::error(const std::string& message) {
    write("ERROR", message);
}
