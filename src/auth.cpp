#include "auth.hpp"
#include "http.hpp"

#include <cstring>
#include <fstream>
#include <random>
#include <ctime>
#include <unistd.h>
#include <fcntl.h>

Auth::Auth(int max_age_sec)
    : username_("admin")
    , password_("admin123")
    , max_age_sec_(max_age_sec)
{}

void Auth::set_credentials(const std::string& username,
                            const std::string& password)
{
    username_ = username;
    password_ = password;
}

std::string Auth::generate_token() const {
    const char charset[] =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZ"
        "abcdefghijklmnopqrstuvwxyz"
        "0123456789";
    const size_t charset_size = sizeof(charset) - 1;

    std::string token(TOKEN_LEN, ' ');

    // 从 /dev/urandom 读取随机字节
    int fd = ::open("/dev/urandom", O_RDONLY);
    if (fd < 0) {
        // fallback: 使用时间+pid
        static std::mt19937 rng(static_cast<unsigned>(
            std::time(nullptr) ^ ::getpid()));
        for (size_t i = 0; i < TOKEN_LEN; ++i)
            token[i] = charset[rng() % charset_size];
        return token;
    }

    unsigned char buf[128];
    ssize_t r = ::read(fd, buf, sizeof(buf));
    ::close(fd);

    // 使用随机字节（如果读不够，填充种子随机数）
    for (size_t i = 0; i < TOKEN_LEN; ++i) {
        unsigned char byte;
        if (i < static_cast<size_t>(r)) {
            byte = buf[i];
        } else {
            static std::mt19937 fallback_rng(static_cast<unsigned>(
                std::time(nullptr) ^ ::getpid() ^ (i << 16)));
            byte = static_cast<unsigned char>(fallback_rng() & 0xFF);
        }
        token[i] = charset[byte % charset_size];
    }

    return token;
}

std::string Auth::try_login(const std::string& username,
                             const std::string& password)
{
    if (username != username_ || password != password_)
        return {};

    std::string token = generate_token();
    Session sess;
    sess.username   = username;
    sess.created_at = std::time(nullptr);
    sess.last_access = sess.created_at;
    sessions_[token] = sess;
    return token;
}

bool Auth::is_authenticated(const HttpRequest& req) {
    // /login 路径不需要认证
    if (req.path == "/login") return true;

    std::string token = get_session_token(req);
    if (token.empty()) return false;

    auto it = sessions_.find(token);
    if (it == sessions_.end()) return false;

    // 检查过期
    time_t now = std::time(nullptr);
    if (now - it->second.last_access > max_age_sec_) {
        sessions_.erase(it);
        return false;
    }

    // 刷新最后访问时间
    it->second.last_access = now;
    return true;
}

std::string Auth::get_session_token(const HttpRequest& req) const {
    return req.cookie("session");
}

const Auth::Session* Auth::get_session(const std::string& token) const {
    auto it = sessions_.find(token);
    if (it == sessions_.end()) return nullptr;
    return &it->second;
}

void Auth::logout(const std::string& token) {
    sessions_.erase(token);
}

void Auth::cleanup_expired() {
    time_t now = std::time(nullptr);
    for (auto it = sessions_.begin(); it != sessions_.end(); ) {
        if (now - it->second.last_access > max_age_sec_)
            it = sessions_.erase(it);
        else
            ++it;
    }
}
