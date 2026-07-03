#include "http.hpp"

#include <cctype>
#include <cstdio>
#include <cstring>
#include <sstream>
#include <algorithm>

// ============= HttpRequest =============

/**
 * @brief 从 Cookie 头部提取指定名称的值
 * @param name Cookie 键名
 * @return 对应的值，不存在返回空字符串
 */
std::string HttpRequest::cookie(const std::string& name) const {
    auto it = headers.find("Cookie");
    if (it == headers.end()) return {};

    const std::string& cookie_str = it->second;
    size_t pos = cookie_str.find(name + "=");
    if (pos == std::string::npos) return {};

    pos += name.size() + 1; // skip "name="
    size_t end = cookie_str.find(';', pos);
    if (end == std::string::npos) end = cookie_str.size();

    // Trim spaces
    while (pos < end && std::isspace(static_cast<unsigned char>(cookie_str[pos])))
        ++pos;
    return cookie_str.substr(pos, end - pos);
}

/**
 * @brief 解析 application/x-www-form-urlencoded 格式的 POST 请求体
 * @return key-value 映射表
 */
std::unordered_map<std::string, std::string> HttpRequest::parse_form() const {
    std::unordered_map<std::string, std::string> result;
    std::string content_type;
    auto ctit = headers.find("Content-Type");
    if (ctit != headers.end()) content_type = ctit->second;

    // 只支持 application/x-www-form-urlencoded
    if (content_type.find("application/x-www-form-urlencoded") == std::string::npos)
        return result;

    std::string data = body;
    size_t pos = 0;
    while (pos < data.size()) {
        size_t amp = data.find('&', pos);
        if (amp == std::string::npos) amp = data.size();
        std::string kv = data.substr(pos, amp - pos);
        size_t eq = kv.find('=');
        if (eq != std::string::npos) {
            std::string key = url_decode(kv.substr(0, eq));
            std::string val = url_decode(kv.substr(eq + 1));
            result[key] = val;
        }
        pos = amp + 1;
    }
    return result;
}

// ============= HttpResponse =============

/**
 * @brief 设置 Set-Cookie 响应头部
 * @param name       Cookie 键名
 * @param value      Cookie 值
 * @param max_age_sec 过期时间（秒）
 * @param path       Cookie 作用路径
 */
void HttpResponse::set_cookie(const std::string& name, const std::string& value,
                               int max_age_sec, const std::string& path) {
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "%s=%s; Path=%s; Max-Age=%d; HttpOnly",
                  name.c_str(), value.c_str(), path.c_str(), max_age_sec);
    headers["Set-Cookie"] = buf;
}

/**
 * @brief 将 HttpResponse 序列化为完整的 HTTP 响应字符串
 * @return HTTP 协议格式的响应
 *
 * 自动补全 Content-Type（默认 text/html）和 Content-Length 头部。
 */
std::string HttpResponse::to_string() const {
    std::ostringstream oss;
    oss << "HTTP/1.1 " << status_code << " " << status_text << "\r\n";

    // Content-Type 和 Content-Length 如果没有设置则自动补
    bool has_content_type = false;
    bool has_content_length = false;
    for (const auto& h : headers) {
        const std::string& k = h.first;
        std::string key_lower = k;
        std::transform(key_lower.begin(), key_lower.end(), key_lower.begin(),
                       [](unsigned char c) { return std::tolower(c); });
        if (key_lower == "content-type") has_content_type = true;
        if (key_lower == "content-length") has_content_length = true;
    }

    if (!has_content_type && !body.empty())
        oss << "Content-Type: text/html; charset=utf-8\r\n";
    if (!has_content_length)
        oss << "Content-Length: " << body.size() << "\r\n";

    for (const auto& h : headers)
        oss << h.first << ": " << h.second << "\r\n";

    oss << "Connection: close\r\n";
    oss << "\r\n";
    oss << body;
    return oss.str();
}

/**
 * @brief 构造 302 重定向响应
 * @param location 目标 URL
 * @return 重定向响应
 */
HttpResponse HttpResponse::redirect(const std::string& location) {
    HttpResponse resp;
    resp.status_code = 302;
    resp.status_text = "Found";
    resp.headers["Location"] = location;
    resp.body = "<html><body><a href=\"" + location + "\">" + location + "</a></body></html>";
    return resp;
}

/**
 * @brief 构造 404 Not Found 响应
 * @param path 请求的路径（用于提示信息）
 * @return 404 响应
 */
HttpResponse HttpResponse::not_found(const std::string& path) {
    HttpResponse resp;
    resp.status_code = 404;
    resp.status_text = "Not Found";
    resp.body = "<html><body><h1>404 Not Found</h1><p>" + path + "</p></body></html>";
    return resp;
}

/**
 * @brief 构造 500 Internal Server Error 响应
 * @param msg 错误描述
 * @return 500 响应
 */
HttpResponse HttpResponse::server_error(const std::string& msg) {
    HttpResponse resp;
    resp.status_code = 500;
    resp.status_text = "Internal Server Error";
    resp.body = "<html><body><h1>500 Internal Server Error</h1><p>" + msg + "</p></body></html>";
    return resp;
}

// ============= HTTP 请求解析 =============

/**
 * @brief 解析原始 HTTP 请求数据
 * @param data 请求数据缓冲区
 * @param len  数据长度
 * @return 解析后的 HttpRequest 结构体
 *
 * 按顺序解析：请求行（方法、路径、版本）→ 头部字段 → 空行 → 请求体。
 */
HttpRequest parse_http_request(const char* data, size_t len) {
    HttpRequest req;
    if (!data || len == 0) return req;

    std::string raw(data, len);

    // 解析请求行: METHOD PATH VERSION
    size_t eol = raw.find("\r\n");
    if (eol == std::string::npos) return req;

    std::string request_line = raw.substr(0, eol);
    std::istringstream line_stream(request_line);
    line_stream >> req.method >> req.path >> req.version;

    // 分离路径和查询字符串
    size_t qpos = req.path.find('?');
    if (qpos != std::string::npos) {
        req.query_string = req.path.substr(qpos + 1);
        req.path = req.path.substr(0, qpos);
    }

    // URL 解码路径
    req.path = url_decode(req.path);

    // 解析头部
    size_t pos = eol + 2;
    while (pos < raw.size()) {
        size_t end = raw.find("\r\n", pos);
        if (end == std::string::npos) break;
        if (end == pos) { // 空行 = 头部结束
            pos = end + 2;
            break;
        }
        std::string header_line = raw.substr(pos, end - pos);
        size_t colon = header_line.find(':');
        if (colon != std::string::npos) {
            std::string key = header_line.substr(0, colon);
            std::string val = header_line.substr(colon + 1);
            // Trim leading spaces
            while (!val.empty() && std::isspace(static_cast<unsigned char>(val.front())))
                val.erase(val.begin());
            // Trim trailing spaces
            while (!val.empty() && std::isspace(static_cast<unsigned char>(val.back())))
                val.pop_back();
            req.headers[key] = val;
        }
        pos = end + 2;
    }

    // 剩余部分为 body
    if (pos < raw.size()) {
        req.body = raw.substr(pos);
    }

    return req;
}

// ============= URL 解码 =============

/**
 * @brief URL 解码：将 %XX 还原为原始字符，将 + 还原为空格
 * @param encoded 编码后的 URL 字符串
 * @return 解码后的字符串
 */
std::string url_decode(const std::string& encoded) {
    std::string result;
    result.reserve(encoded.size());
    for (size_t i = 0; i < encoded.size(); ++i) {
        if (encoded[i] == '%' && i + 2 < encoded.size()) {
            char hex[3] = {encoded[i+1], encoded[i+2], '\0'};
            char* end = nullptr;
            long val = std::strtol(hex, &end, 16);
            if (end == hex + 2) {
                result += static_cast<char>(val);
                i += 2;
            } else {
                result += encoded[i];
            }
        } else if (encoded[i] == '+') {
            result += ' ';
        } else {
            result += encoded[i];
        }
    }
    return result;
}

// ============= MIME 类型 =============

/**
 * @brief 从文件路径中提取小写扩展名（如 ".html"）
 * @param path 文件路径
 * @return 扩展名字符串，无扩展名返回空字符串
 */
std::string get_file_extension(const std::string& path) {
    size_t dot = path.rfind('.');
    if (dot == std::string::npos) return "";
    std::string ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return ext;
}

/**
 * @brief 根据文件扩展名返回对应的 MIME 类型
 * @param ext 小写扩展名（含 "."，如 ".html"）
 * @return MIME 类型字符串，未知类型返回 "application/octet-stream"
 */
std::string mime_type(const std::string& ext) {
    static const std::unordered_map<std::string, std::string> mime_map = {
        {".html", "text/html; charset=utf-8"},
        {".htm",  "text/html; charset=utf-8"},
        {".css",  "text/css; charset=utf-8"},
        {".js",   "application/javascript; charset=utf-8"},
        {".json", "application/json; charset=utf-8"},
        {".xml",  "application/xml; charset=utf-8"},
        {".txt",  "text/plain; charset=utf-8"},
        {".md",   "text/markdown; charset=utf-8"},
        {".png",  "image/png"},
        {".jpg",  "image/jpeg"},
        {".jpeg", "image/jpeg"},
        {".gif",  "image/gif"},
        {".svg",  "image/svg+xml"},
        {".ico",  "image/x-icon"},
        {".webp", "image/webp"},
        {".bmp",  "image/bmp"},
        {".pdf",  "application/pdf"},
        {".zip",  "application/zip"},
        {".tar",  "application/x-tar"},
        {".gz",   "application/gzip"},
        {".mp3",  "audio/mpeg"},
        {".mp4",  "video/mp4"},
        {".woff", "font/woff"},
        {".woff2","font/woff2"},
        {".ttf",  "font/ttf"},
    };
    auto it = mime_map.find(ext);
    if (it != mime_map.end()) return it->second;
    return "application/octet-stream";
}
