#pragma once

#include <string>
#include <fstream>
#include <mutex>

/**
 * @brief 简单的日志系统
 *
 * 同时输出到文件和终端。
 * 日志格式: [2026-07-01 19:30:15] 192.168.1.100 "GET /file.txt" 200
 * 支持多线程安全（虽然协程单线程，但为信号处理保护）。
 */
class Logger {
public:
    /// 默认日志文件路径
    explicit Logger(const std::string& path = "server.log");

    ~Logger();

    /**
     * @brief 记录访问日志
     * @param client_ip  客户端 IP
     * @param method     HTTP 方法
     * @param path       请求路径
     * @param status     状态码
     * @param extra      额外信息（如 User-Agent）
     */
    void log(const std::string& client_ip,
             const std::string& method,
             const std::string& path,
             int status,
             const std::string& extra = "");

    /**
     * @brief 记录一般信息
     */
    void info(const std::string& message);

    /**
     * @brief 记录错误
     */
    void error(const std::string& message);

private:
    /// 获取当前时间字符串
    static std::string timestamp();

    /// 写入日志
    void write(const std::string& level, const std::string& message);

    std::string log_path_;
    std::ofstream file_;
    std::mutex mutex_;  // 保护文件写入
};
