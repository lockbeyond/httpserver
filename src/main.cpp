#include "sched.hpp"
#include "http.hpp"
#include "file_server.hpp"
#include "auth.hpp"
#include "logger.hpp"

#include <csignal>
#include <cstring>
#include <iostream>
#include <string>
#include <sstream>
#include <memory>
#include <unordered_map>
#include <vector>

#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#include <fcntl.h>

// ============= 全局状态 =============
static volatile bool g_running = true;
static Logger*       g_logger  = nullptr;
static int           g_listen_fd = -1;

static void handle_signal(int) {
    g_running = false;
    if (g_listen_fd >= 0) ::close(g_listen_fd);
    g_listen_fd = -1;
    if (g_logger) g_logger->info("Received signal, shutting down...");
}

static void setup_signal_handlers() {
    struct sigaction sa;
    std::memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_signal;
    ::sigaction(SIGINT,  &sa, nullptr);
    ::sigaction(SIGTERM, &sa, nullptr);
    ::signal(SIGPIPE, SIG_IGN);
}

// ============= 配置 =============
struct ServerConfig {
    int         port      = 8080;
    std::string root_dir  = "./webroot";
    std::string log_file  = "server.log";
    std::string username  = "admin";
    std::string password  = "admin123";
    std::string bind_addr = "0.0.0.0";
};

static ServerConfig parse_args(int argc, char* argv[]) {
    ServerConfig cfg;
    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        auto next = [&]() -> std::string {
            if (i + 1 < argc) return argv[++i];
            return "";
        };
        if (arg == "--port" || arg == "-p")       cfg.port = std::stoi(next());
        else if (arg == "--root" || arg == "-r")  cfg.root_dir = next();
        else if (arg == "--log" || arg == "-l")   cfg.log_file = next();
        else if (arg == "--user" || arg == "-u")  cfg.username = next();
        else if (arg == "--password" || arg == "-P") cfg.password = next();
        else if (arg == "--bind" || arg == "-b")  cfg.bind_addr = next();
        else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: " << argv[0] << " [options]\n"
                      << "  --port, -p    <port>   Server port (default: 8080)\n"
                      << "  --root, -r    <path>   Web root directory (default: ./webroot)\n"
                      << "  --log, -l     <file>   Log file path (default: server.log)\n"
                      << "  --user, -u    <name>   Login username (default: admin)\n"
                      << "  --password, -P <pass>  Login password (default: admin123)\n"
                      << "  --bind, -b    <addr>   Bind address (default: 0.0.0.0)\n"
                      << "  --help, -h             Show this help\n";
            std::exit(0);
        }
    }
    return cfg;
}

static std::string get_client_ip(int fd) {
    struct sockaddr_in addr;
    socklen_t addrlen = sizeof(addr);
    if (::getpeername(fd, (struct sockaddr*)&addr, &addrlen) == 0) {
        char ip[INET_ADDRSTRLEN];
        ::inet_ntop(AF_INET, &addr.sin_addr, ip, sizeof(ip));
        return ip;
    }
    return "unknown";
}

// ============= 内置登录页面 fallback =============
static std::string builtin_login_page() {
    return R"(<!DOCTYPE html>
<html lang="zh-CN">
<head><meta charset="utf-8"><meta name="viewport" content="width=device-width,initial-scale=1.0">
<title>登录</title><style>
*{margin:0;padding:0;box-sizing:border-box}
body{font-family:-apple-system,BlinkMacSystemFont,"Segoe UI",Roboto,sans-serif;
background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);height:100vh;
display:flex;align-items:center;justify-content:center}
.login-card{background:#fff;border-radius:12px;padding:40px;width:360px;
box-shadow:0 20px 60px rgba(0,0,0,0.3)}
.login-card h1{text-align:center;color:#333;margin-bottom:8px;font-size:24px}
.login-card .subtitle{text-align:center;color:#888;margin-bottom:30px;font-size:14px}
.form-group{margin-bottom:20px}
.form-group label{display:block;margin-bottom:6px;color:#555;font-size:14px;font-weight:500}
.form-group input{width:100%;padding:12px 16px;border:2px solid #e1e1e1;
border-radius:8px;font-size:15px;transition:border-color .2s;outline:none}
.form-group input:focus{border-color:#667eea}
.btn-login{width:100%;padding:12px;background:linear-gradient(135deg,#667eea 0%,#764ba2 100%);
color:#fff;border:none;border-radius:8px;font-size:16px;cursor:pointer;transition:opacity .2s}
.btn-login:hover{opacity:0.9}
.error-msg{background:#fff0f0;color:#d32f2f;padding:10px;border-radius:6px;
margin-bottom:20px;text-align:center;font-size:14px;border:1px solid #ffcdd2;display:none}
</style></head><body>
<div class="login-card"><h1>文件服务器</h1><p class="subtitle">请输入用户名和密码登录</p>
<div class="error-msg" id="error"></div>
<form method="post" action="/login">
<div class="form-group"><label for="username">用户名</label>
<input type="text" id="username" name="username" placeholder="请输入用户名" required autofocus></div>
<div class="form-group"><label for="password">密码</label>
<input type="password" id="password" name="password" placeholder="请输入密码" required></div>
<button type="submit" class="btn-login">登 录</button>
</form><p style="margin-top:20px;font-size:12px;color:#999;text-align:center">HTTP 文件服务器</p>
</div><script>
(function(){var p=new URLSearchParams(window.location.search);
if(p.get('error')){document.getElementById('error').textContent='用户名或密码错误';
document.getElementById('error').style.display='block'}})();
</script></body></html>)";
}

// ============= 读取文件内容 =============
static std::string read_file_content(const std::string& path) {
    std::ifstream file(path, std::ios::binary);
    if (!file) return "";
    std::ostringstream ss;
    ss << file.rdbuf();
    return ss.str();
}

// ============= Connection 状态机 =============
class Connection {
public:
    enum State { READING, WRITING, DONE };

    EventLoop*   loop;
    Auth*        auth;
    FileServer*  file_server;
    Logger*      logger;

    int          fd;
    std::string  client_ip;
    State        state = READING;

    // 读
    std::string  read_buf;

    // 写
    std::string  resp_str;
    size_t       write_off = 0;

    Connection(EventLoop* l, Auth* a, FileServer* f, Logger* lg,
               int fd, std::string ip)
        : loop(l), auth(a), file_server(f), logger(lg),
          fd(fd), client_ip(std::move(ip)) {}

    /// 开始读取 HTTP 请求
    void start_read() {
        state = READING;
        loop->watch(fd, EPOLLIN,
            [this](uint32_t events) { on_readable(events); });
    }

    /// 切换到写入模式
    void start_write(std::string response) {
        state = WRITING;
        resp_str = std::move(response);
        write_off = 0;

        if (resp_str.empty()) { state = DONE; return; }

        // 尝试一次性写完
        ssize_t n = ::write(fd, resp_str.data(), resp_str.size());
        if (n > 0) write_off = static_cast<size_t>(n);

        if (write_off >= resp_str.size()) { state = DONE; return; }

        if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
            state = DONE;
            return;
        }

        // 没写完，注册 EPOLLOUT
        loop->watch(fd, EPOLLOUT,
            [this](uint32_t events) { on_writable(events); });
    }

private:
    void on_readable(uint32_t events) {
        if (events & (EPOLLERR | EPOLLHUP)) { state = DONE; return; }

        char buf[4096];
        while (true) {
            ssize_t n = ::read(fd, buf, sizeof(buf));
            if (n > 0) {
                read_buf.append(buf, static_cast<size_t>(n));

                // HTTP 头部以 \r\n\r\n 结束
                if (read_buf.find("\r\n\r\n") != std::string::npos) {
                    handle_request();
                    return;
                }
                continue;
            }
            if (n == 0) { state = DONE; return; }
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                // 数据还没到齐，等下一次 EPOLLIN
                return;
            }
            state = DONE;
            return;
        }
    }

    void on_writable(uint32_t events) {
        if (events & (EPOLLERR | EPOLLHUP)) { state = DONE; return; }

        while (write_off < resp_str.size()) {
            ssize_t n = ::write(fd,
                resp_str.data() + write_off,
                resp_str.size() - write_off);
            if (n > 0) {
                write_off += static_cast<size_t>(n);
            } else if (n < 0) {
                if (errno == EAGAIN || errno == EWOULDBLOCK) return;
                state = DONE;
                return;
            }
        }
        state = DONE;
    }

    void handle_request() {
        HttpRequest req = parse_http_request(
            read_buf.data(), read_buf.size());
        if (!req.valid()) {
            auto resp = HttpResponse::server_error("Bad request");
            start_write(resp.to_string());
            return;
        }

        // --- POST /login ---
        if (req.path == "/login" && req.method == "POST") {
            auto form = req.parse_form();
            std::string token = auth->try_login(
                form["username"], form["password"]);
            if (token.empty()) {
                auto resp = HttpResponse::redirect("/login?error=1");
                logger->log(client_ip, "LOGIN_FAIL", "/login", 302);
                start_write(resp.to_string());
            } else {
                auto resp = HttpResponse::redirect("/");
                resp.set_cookie("session", token, 3600);
                logger->log(client_ip, "LOGIN_OK",
                            "user=" + form["username"], 302);
                start_write(resp.to_string());
            }
            return;
        }

        // --- GET /logout ---
        if (req.path == "/logout") {
            std::string token = req.cookie("session");
            if (!token.empty()) auth->logout(token);
            auto resp = HttpResponse::redirect("/login");
            resp.set_cookie("session", "", 0, "/");
            logger->log(client_ip, "LOGOUT", "/logout", 302);
            start_write(resp.to_string());
            return;
        }

        // --- GET /login ---
        if (req.path == "/login") {
            std::string page = read_file_content("webroot/login.html");
            if (page.empty()) page = builtin_login_page();
            HttpResponse resp;
            resp.status_code = 200;
            resp.status_text = "OK";
            resp.headers["Content-Type"] = "text/html; charset=utf-8";
            resp.body = std::move(page);
            logger->log(client_ip, req.method, req.path, 200);
            start_write(resp.to_string());
            return;
        }

        // --- 其他路径：检查认证 ---
        if (!auth->is_authenticated(req)) {
            auto resp = HttpResponse::redirect("/login");
            logger->log(client_ip, req.method, req.path, 302);
            start_write(resp.to_string());
            return;
        }

        // --- 已认证：文件服务 ---
        HttpResponse resp = file_server->handle(req);
        logger->log(client_ip, req.method, req.path, resp.status_code);
        start_write(resp.to_string());
    }
};

// ============= 主函数 =============
int main(int argc, char* argv[]) {
    auto cfg = parse_args(argc, argv);
    setup_signal_handlers();

    Logger logger(cfg.log_file);
    g_logger = &logger;

    Auth auth(3600);
    auth.set_credentials(cfg.username, cfg.password);

    FileServer file_server(cfg.root_dir);

    // 创建监听 socket
    g_listen_fd = ::socket(AF_INET, SOCK_STREAM | SOCK_NONBLOCK | SOCK_CLOEXEC, 0);
    if (g_listen_fd < 0) {
        logger.error("socket: " + std::string(std::strerror(errno)));
        return 1;
    }
    int optval = 1;
    ::setsockopt(g_listen_fd, SOL_SOCKET, SO_REUSEADDR, &optval, sizeof(optval));

    struct sockaddr_in addr;
    std::memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_port   = ::htons(static_cast<uint16_t>(cfg.port));
    if (::inet_pton(AF_INET, cfg.bind_addr.c_str(), &addr.sin_addr) <= 0) {
        logger.error("Invalid bind: " + cfg.bind_addr);
        ::close(g_listen_fd);
        return 1;
    }
    if (::bind(g_listen_fd, (struct sockaddr*)&addr, sizeof(addr)) < 0) {
        logger.error("bind: " + std::string(std::strerror(errno)));
        ::close(g_listen_fd);
        return 1;
    }
    if (::listen(g_listen_fd, 128) < 0) {
        logger.error("listen: " + std::string(std::strerror(errno)));
        ::close(g_listen_fd);
        return 1;
    }

    logger.info("Server started on " + cfg.bind_addr + ":" + std::to_string(cfg.port));
    logger.info("Web root: " + cfg.root_dir);
    logger.info("Login: " + cfg.username + " / " + cfg.password);

    // ========== 事件循环 ==========
    try {
        EventLoop loop;
        std::unordered_map<int, std::unique_ptr<Connection>> conns;

        // accept 回调
        loop.watch(g_listen_fd, EPOLLIN,
            [&](uint32_t events) {
                if (!g_running) return;
                if (events & (EPOLLERR | EPOLLHUP)) { loop.stop(); return; }

                while (g_running) {
                    struct sockaddr_in cli_addr;
                    socklen_t cli_len = sizeof(cli_addr);
                    int fd = ::accept4(g_listen_fd,
                        (struct sockaddr*)&cli_addr, &cli_len,
                        SOCK_NONBLOCK | SOCK_CLOEXEC);
                    if (fd < 0) {
                        if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                        if (errno == EINTR) continue;
                        break;
                    }

                    auto conn = std::make_unique<Connection>(
                        &loop, &auth, &file_server, &logger,
                        fd, get_client_ip(fd));
                    conn->start_read();
                    conns[fd] = std::move(conn);
                }
            });

        // tick 回调：清理已完成的连接
        std::vector<int> to_remove;
        loop.set_tick_cb([&]() {
            to_remove.clear();
            for (const auto& [fd, c] : conns) {
                if (c->state == Connection::DONE) to_remove.push_back(fd);
            }
            for (int fd : to_remove) {
                conns[fd]->loop->unwatch(fd);
                ::close(fd);
                conns.erase(fd);
            }
            if (!g_running) loop.stop();
        });

        logger.info("Entering event loop...");
        loop.run();

        // 清理
        for (auto& [fd, c] : conns) {
            c->loop->unwatch(fd);
            ::close(fd);
        }
        conns.clear();

    } catch (const std::exception& e) {
        logger.error("Fatal: " + std::string(e.what()));
        return 1;
    }

    if (g_listen_fd >= 0) ::close(g_listen_fd);
    logger.info("Server shut down gracefully.");
    return 0;
}
