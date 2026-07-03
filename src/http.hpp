#pragma once

#include <string>
#include <unordered_map>
#include <vector>

/**
 * @brief 简单的 HTTP 请求/响应构建与解析
 */

struct HttpRequest {
    std::string method;                              // GET, POST, ...
    std::string path;                                // /path/to/file
    std::string query_string;                        // ?key=value 部分
    std::string version;                             // HTTP/1.1
    std::unordered_map<std::string, std::string> headers;
    std::string body;

    /// 从 header 中提取 cookie 值
    std::string cookie(const std::string& name) const;

    /// POST 表单解析 (application/x-www-form-urlencoded)
    std::unordered_map<std::string, std::string> parse_form() const;

    /// 判断是否有效请求
    bool valid() const { return !method.empty() && !path.empty(); }
};

struct HttpResponse {
    int         status_code{200};
    std::string status_text{"OK"};
    std::unordered_map<std::string, std::string> headers;
    std::string body;

    /// 设置 Set-Cookie 头部
    void set_cookie(const std::string& name, const std::string& value,
                    int max_age_sec = 3600, const std::string& path = "/");

    /// 序列化为完整 HTTP 响应字符串
    std::string to_string() const;

    /// 常用快捷响应
    static HttpResponse redirect(const std::string& location);
    static HttpResponse not_found(const std::string& path = "");
    static HttpResponse server_error(const std::string& msg = "");
};

/**
 * @brief 解析 HTTP 请求
 * @param data 原始请求数据（以 \r\n\r\n 结尾的头部 + 可能的 body）
 * @param len  数据长度
 * @return 解析后的 HttpRequest
 */
HttpRequest parse_http_request(const char* data, size_t len);

/**
 * @brief URL 解码
 */
std::string url_decode(const std::string& encoded);

/**
 * @brief 获取文件扩展名
 */
std::string get_file_extension(const std::string& path);

/**
 * @brief 根据文件扩展名返回 MIME 类型
 */
std::string mime_type(const std::string& ext);
