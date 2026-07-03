#include "file_server.hpp"
#include "http.hpp"

#include <sys/stat.h>
#include <dirent.h>
#include <cstring>
#include <cerrno>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <unistd.h>

/**
 * @brief 构造 FileServer
 * @param root_dir 文件根目录路径
 *
 * 确保 root_dir 以 '/' 结尾，便于后续路径拼接。
 */
FileServer::FileServer(const std::string& root_dir)
    : root_dir_(root_dir)
{
    if (!root_dir_.empty() && root_dir_.back() != '/')
        root_dir_.push_back('/');
}

/**
 * @brief 检查请求路径是否安全（禁止路径穿越）
 * @param path URL 路径
 * @return true 安全，false 包含 ".." 或为空
 */
bool FileServer::is_path_safe(const std::string& path) const {
    if (path.find("..") != std::string::npos) return false;
    if (path.empty()) return false;
    return true;
}

/**
 * @brief 将 URI 路径解析为本地文件系统路径
 * @param uri_path 请求的 URI（如 "/subdir/file.txt"）
 * @return 完整的本地路径（如 "/var/webroot/subdir/file.txt"）
 */
std::string FileServer::resolve_path(const std::string& uri_path) const {
    std::string rel = uri_path;
    if (!rel.empty() && rel.front() == '/')
        rel.erase(rel.begin());
    return root_dir_ + rel;
}

/**
 * @brief 以二进制方式读取文件全部内容
 * @param file_path 本地文件路径
 * @param content   [out] 读取到的文件内容
 * @return true 读取成功，false 文件不存在或读取失败
 */
bool FileServer::read_file(const std::string& file_path,
                            std::string& content) const
{
    std::ifstream file(file_path, std::ios::binary);
    if (!file) return false;

    file.seekg(0, std::ios::end);
    size_t size = static_cast<size_t>(file.tellg());
    file.seekg(0, std::ios::beg);

    content.resize(size);
    file.read(&content[0], static_cast<std::streamsize>(size));
    return file.good() || file.eof();
}

/**
 * @brief 生成目录索引的 HTML 页面
 * @param dir_path 本地目录路径
 * @param uri_path 对应的 URI 路径（用于生成链接）
 * @return 完整的 HTML 页面字符串，目录打开失败返回空字符串
 *
 * 页面包括 ".." 父目录链接、子目录（粗体）和文件，按名称排序，
 * 每项显示大小和最后修改时间。
 */
std::string FileServer::render_directory_listing(
    const std::string& dir_path,
    const std::string& uri_path) const
{
    DIR* dir = ::opendir(dir_path.c_str());
    if (!dir) return "";

    std::ostringstream html;
    html << "<!DOCTYPE html>\n<html><head>\n"
         << "<meta charset=\"utf-8\">\n"
         << "<title>Index of " << uri_path << "</title>\n"
         << "<style>\n"
         << "body { font-family: sans-serif; margin: 20px; }\n"
         << "h1 { border-bottom: 1px solid #ddd; padding-bottom: 8px; }\n"
         << "table { border-collapse: collapse; width: 100%; }\n"
         << "th, td { text-align: left; padding: 6px 12px; }\n"
         << "tr:nth-child(even) { background: #f5f5f5; }\n"
         << "a { text-decoration: none; color: #0366d6; }\n"
         << "a:hover { text-decoration: underline; }\n"
         << ".dir { font-weight: bold; }\n"
         << ".size, .date { color: #555; font-size: 0.9em; }\n"
         << "</style>\n</head><body>\n"
         << "<h1>Index of " << uri_path << "</h1>\n"
         << "<table>\n<tr><th>Name</th><th>Size</th><th>Modified</th></tr>\n";

    if (uri_path != "/") {
        std::string parent = uri_path;
        if (parent.back() == '/') parent.pop_back();
        size_t slash = parent.rfind('/');
        if (slash != std::string::npos)
            parent = parent.substr(0, slash + 1);
        html << "<tr><td class=\"dir\"><a href=\"" << parent
             << "\">..</a></td><td></td><td></td></tr>\n";
    }

    struct dirent* entry;
    std::vector<std::string> files, dirs;

    while ((entry = ::readdir(dir)) != nullptr) {
        std::string name(entry->d_name);
        if (name == "." || name == "..") continue;
        std::string full_path = dir_path + "/" + name;
        struct stat st;
        if (::stat(full_path.c_str(), &st) < 0) continue;
        if (S_ISDIR(st.st_mode))
            dirs.push_back(name);
        else
            files.push_back(name);
    }
    ::closedir(dir);

    std::sort(dirs.begin(), dirs.end());
    std::sort(files.begin(), files.end());

    auto fmt_size = [](off_t sz) -> std::string {
        if (sz < 1024) return std::to_string(sz) + " B";
        if (sz < 1024*1024) return std::to_string(sz/1024) + " KB";
        return std::to_string(sz/(1024*1024)) + " MB";
    };
    auto fmt_time = [](time_t t) -> std::string {
        char buf[32]; struct tm tm;
        ::localtime_r(&t, &tm);
        ::strftime(buf, sizeof(buf), "%Y-%m-%d %H:%M", &tm);
        return buf;
    };

    std::string uri_str = uri_path;
    if (uri_str.back() != '/') uri_str.push_back('/');

    for (const auto& d : dirs) {
        std::string fp = dir_path + "/" + d;
        struct stat st; ::stat(fp.c_str(), &st);
        html << "<tr><td class=\"dir\"><a href=\"" << uri_str << d
             << "/\">" << d << "/</a></td>"
             << "<td class=\"size\">-</td>"
             << "<td class=\"date\">" << fmt_time(st.st_mtime) << "</td></tr>\n";
    }
    for (const auto& f : files) {
        std::string fp = dir_path + "/" + f;
        struct stat st; ::stat(fp.c_str(), &st);
        html << "<tr><td><a href=\"" << uri_str << f << "\">" << f
             << "</a></td>"
             << "<td class=\"size\">" << fmt_size(st.st_size) << "</td>"
             << "<td class=\"date\">" << fmt_time(st.st_mtime) << "</td></tr>\n";
    }

    html << "</table>\n</body></html>\n";
    return html.str();
}

/**
 * @brief 处理 HTTP 文件请求
 * @param req 已解析的 HTTP 请求
 * @return HTTP 响应
 *
 * 处理逻辑：
 *   1. 路径安全检查
 *   2. 解析为本地路径
 *   3. 若为目录 → 生成目录索引页面
 *   4. 若为文件 → 读取文件内容并设置 MIME 类型
 *   5. 不存在 → 404
 */
HttpResponse FileServer::handle(const HttpRequest& req) const {
    if (!is_path_safe(req.path)) {
        return HttpResponse::not_found("Invalid path");
    }

    std::string fs_path = resolve_path(req.path);
    struct stat st;
    if (::stat(fs_path.c_str(), &st) < 0) {
        return HttpResponse::not_found(req.path);
    }

    if (S_ISDIR(st.st_mode)) {
        std::string dir_path = fs_path;
        if (dir_path.back() == '/') dir_path.pop_back();
        std::string uri_path = req.path;
        if (uri_path.empty()) uri_path = "/";
        if (uri_path.back() != '/') uri_path.push_back('/');

        std::string listing = render_directory_listing(dir_path, uri_path);

        HttpResponse resp;
        resp.status_code = 200;
        resp.status_text = "OK";
        resp.headers["Content-Type"] = "text/html; charset=utf-8";
        resp.body = listing;
        return resp;

    } else if (S_ISREG(st.st_mode)) {
        HttpResponse resp;
        resp.status_code = 200;
        resp.status_text = "OK";
        resp.headers["Content-Type"] = mime_type(get_file_extension(req.path));

        if (!read_file(fs_path, resp.body))
            resp = HttpResponse::server_error("Failed to read file");
        return resp;

    } else {
        return HttpResponse::not_found(req.path);
    }
}
