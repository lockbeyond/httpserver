#include "sched.hpp"
#include "http.hpp"
#include "file_server.hpp"

#include "logger.hpp"

#include <csignal>
#include <cstring>
#include <iostream>
#include <string>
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

/**
 * @brief 信号处理函数：设置退出标志并关闭监听 socket
 * @param signum 信号编号（未使用）
 */
static void handle_signal(int) {
    g_running = false;
    if (g_listen_fd >= 0) ::close(g_listen_fd);
    g_listen_fd = -1;
    if (g_logger) g_logger->info("Received signal, shutting down...");
}

/**
 * @brief 注册信号处理器：SIGINT/SIGTERM 优雅退出，忽略 SIGPIPE
 */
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
    int         port      = 8080;   ///< 监听端口
    std::string root_dir  = "./webroot";  ///< 文件根目录
    std::string log_file  = "server.log"; ///< 日志文件路径
    std::string bind_addr = "0.0.0.0";    ///< 绑定地址
};

/**
 * @brief 解析命令行参数，构造服务器配置
 * @param argc 参数个数
 * @param argv 参数数组
 * @return 解析后的 ServerConfig 结构体
 */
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
        else if (arg == "--bind" || arg == "-b")  cfg.bind_addr = next();
        else if (arg == "--help" || arg == "-h") {
            std::cout << "Usage: " << argv[0] << " [options]\n"
                      << "  --port, -p    <port>   Server port (default: 8080)\n"
                      << "  --root, -r    <path>   Web root directory (default: ./webroot)\n"
                      << "  --log, -l     <file>   Log file path (default: server.log)\n"
                      << "  --bind, -b    <addr>   Bind address (default: 0.0.0.0)\n"
                      << "  --help, -h             Show this help\n";
            std::exit(0);
        }
    }
    return cfg;
}

/**
 * @brief 通过 socket fd 获取客户端 IP 地址
 * @param fd 客户端 socket 文件描述符
 * @return IP 字符串，获取失败返回 "unknown"
 */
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

// ============= Connection 状态机 =============
/**
 * @brief 客户端连接状态机
 *
 * 管理单个 HTTP 连接的完整生命周期：
 *   READING  →  读取请求  →  handle_request()
 *   WRITING  →  发送响应  →  完成或 EPOLLOUT
 *   DONE     →  由 tick 回调清理
 */
class Connection {
public:
    enum State { READING, WRITING, DONE };  ///< 连接状态

    EventLoop*   loop;          ///< 所属事件循环
    FileServer*  file_server;   ///< 文件服务
    Logger*      logger;        ///< 日志系统

    int          fd;            ///< 客户端 socket fd
    std::string  client_ip;     ///< 客户端 IP 地址
    State        state = READING;  ///< 当前状态

    /// 接收缓冲区
    std::string  read_buf;

    /// 发送缓冲区
    std::string  resp_str;
    size_t       write_off = 0; ///< 已写入字节数

    /**
     * @brief 构造 Connection 对象
     * @param l  事件循环指针
     * @param f  文件服务器指针
     * @param lg 日志器指针
     * @param fd 客户端 socket
     * @param ip 客户端 IP
     */
    Connection(EventLoop* l, FileServer* f, Logger* lg,
               int fd, std::string ip)
        : loop(l), file_server(f), logger(lg),
          fd(fd), client_ip(std::move(ip)) {}

    /**
     * @brief 开始读取 HTTP 请求（注册 EPOLLIN 事件）
     */
    void start_read() {
        state = READING;
        loop->watch(fd, EPOLLIN,
            [this](uint32_t events) { on_readable(events); });
    }

    /**
     * @brief 切换到写入模式，发送 HTTP 响应
     * @param response 完整的 HTTP 响应字符串
     *
     * 优先尝试一次性写入；若内核缓冲区满则注册 EPOLLOUT 分批发送。
     */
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
    /**
     * @brief EPOLLIN 回调：逐步读取 HTTP 请求数据
     * @param events epoll 事件掩码
     *
     * 循环读取直到收到 \r\n\r\n 头部结束标记，然后调用 handle_request()。
     */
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

    /**
     * @brief EPOLLOUT 回调：分批发送响应数据
     * @param events epoll 事件掩码
     *
     * 循环写入直到所有数据发送完毕或写缓冲区满。
     */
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

    /**
     * @brief 解析接收缓冲区并处理 HTTP 请求
     *
     * 调用 parse_http_request() 解析请求，然后交由 FileServer 处理。
     */
    void handle_request() {
        HttpRequest req = parse_http_request(
            read_buf.data(), read_buf.size());
        if (!req.valid()) {
            auto resp = HttpResponse::server_error("Bad request");
            start_write(resp.to_string());
            return;
        }

        // --- 文件服务 ---
        HttpResponse resp = file_server->handle(req);
        logger->log(client_ip, req.method, req.path, resp.status_code);
        start_write(resp.to_string());
    }
};

// ============= 主函数 =============
/**
 * @brief 程序入口
 * @param argc 参数个数
 * @param argv 参数数组
 * @return 0 正常退出，1 异常退出
 *
 * 启动流程：
 *   1. 解析命令行参数
 *   2. 注册信号处理器
 *   3. 创建 Logger、FileServer 实例
 *   4. 创建并绑定监听 socket
 *   5. 进入 epoll 事件循环，接受连接并处理请求
 *   6. 收到信号后优雅关闭
 */
int main(int argc, char* argv[]) {
    auto cfg = parse_args(argc, argv);
    setup_signal_handlers();

    Logger logger(cfg.log_file);
    g_logger = &logger;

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

                    auto conn = std::unique_ptr<Connection>(new Connection(
                        &loop, &file_server, &logger,
                        fd, get_client_ip(fd)));
                    conn->start_read();
                    conns[fd] = std::move(conn);
                }
            });

        // tick 回调：清理已完成的连接
        std::vector<int> to_remove;
        loop.set_tick_cb([&]() {
            to_remove.clear();
            for (const auto& pair : conns) {
                if (pair.second->state == Connection::DONE) to_remove.push_back(pair.first);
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
        for (auto& pair : conns) {
            pair.second->loop->unwatch(pair.first);
            ::close(pair.first);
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
