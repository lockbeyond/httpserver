#pragma once

#include <string>
#include <unordered_map>

struct HttpRequest;

/**
 * @brief 简单的登录认证 + Session 管理
 *
 * Session 存储在内存中，使用随机 token 和过期时间。
 */
class Auth {
public:
    struct Session {
        std::string username;
        time_t      created_at;
        time_t      last_access;
    };

    /**
     * @param max_age_sec  Session 过期时间（秒）
     */
    explicit Auth(int max_age_sec = 3600);

    /// 设置用户凭据
    void set_credentials(const std::string& username,
                         const std::string& password);

    /// 尝试验证登录，成功返回 session token，失败返回空
    std::string try_login(const std::string& username,
                          const std::string& password);

    /// 检查请求是否已认证
    bool is_authenticated(const HttpRequest& req);

    /// 根据请求获取 session token
    std::string get_session_token(const HttpRequest& req) const;

    /// 获取 session 信息（token 不存在或已过期返回 nullptr）
    const Session* get_session(const std::string& token) const;

    /// 主动登出，删除 session
    void logout(const std::string& token);

    /// 清理过期 session
    void cleanup_expired();

private:
    /// 生成随机 token
    std::string generate_token() const;

    static constexpr size_t TOKEN_LEN = 32;

    std::string username_;
    std::string password_;
    int max_age_sec_;
    std::unordered_map<std::string, Session> sessions_;
};
