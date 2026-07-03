#pragma once

#include <string>

struct HttpRequest;
struct HttpResponse;

/**
 * @brief HTTP 文件服务器
 *
 * 处理文件请求和目录列表生成。
 * 不再直接处理 socket I/O，仅构建响应对象。
 */
class FileServer {
public:
    explicit FileServer(const std::string& root_dir);

    /// 处理请求，返回 HTTP 响应
    HttpResponse handle(const HttpRequest& req) const;

private:
    std::string root_dir_;

    bool        is_path_safe(const std::string& path) const;
    std::string resolve_path(const std::string& uri_path) const;
    std::string render_directory_listing(const std::string& dir_path,
                                         const std::string& uri_path) const;
    bool        read_file(const std::string& file_path,
                          std::string& content) const;
};
