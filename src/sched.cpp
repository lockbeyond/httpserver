#include "sched.hpp"

#include <cerrno>
#include <cstring>
#include <system_error>
#include <unistd.h>

thread_local EventLoop* EventLoop::current_ = nullptr;

/**
 * @brief 构造 EventLoop，创建 epoll 实例
 * @throw std::system_error epoll_create1 失败时抛出
 */
EventLoop::EventLoop() {
    epoll_fd_ = ::epoll_create1(0);
    if (epoll_fd_ < 0) {
        throw std::system_error(errno, std::generic_category(),
                                "epoll_create1 failed");
    }
}

/**
 * @brief 析构，关闭 epoll 文件描述符
 */
EventLoop::~EventLoop() {
    ::close(epoll_fd_);
}

/**
 * @brief 启动事件循环
 *
 * 循环调用 epoll_wait（超时 100ms），处理就绪事件，
 * 每轮结束后调用 tick 回调。调用 stop() 可退出循环。
 */
void EventLoop::run() {
    current_ = this;

    struct epoll_event events[MAX_EVENTS];

    while (running_) {
        int nfds = ::epoll_wait(epoll_fd_, events, MAX_EVENTS, 100 /* ms */);
        if (nfds < 0) {
            if (errno == EINTR) continue;
            throw std::system_error(errno, std::generic_category(),
                                    "epoll_wait failed");
        }

        for (int i = 0; i < nfds; ++i) {
            auto* cb = static_cast<EventCb*>(events[i].data.ptr);
            if (cb && *cb) {
                (*cb)(events[i].events);
            }
        }

        // 每次事件处理后调用 tick 回调（用于清理等）
        if (tick_cb_) tick_cb_();
    }
}

/**
 * @brief 注册 fd 的事件监听
 * @param fd     目标文件描述符
 * @param events epoll 事件掩码（EPOLLIN / EPOLLOUT 等）
 * @param cb     事件到达时的回调函数
 */
void EventLoop::watch(int fd, uint32_t events, EventCb cb) {
    if (!cb) return; // 不允许空回调

    auto it = callbacks_.find(fd);
    bool exists = (it != callbacks_.end());

    // 在堆上分配回调，epoll data.ptr 指向它
    auto* cb_ptr = exists ? &it->second : &callbacks_.emplace(fd, std::move(cb)).first->second;

    struct epoll_event ev;
    ev.events   = events;
    ev.data.ptr = cb_ptr;

    int op = exists ? EPOLL_CTL_MOD : EPOLL_CTL_ADD;
    if (::epoll_ctl(epoll_fd_, op, fd, &ev) < 0) {
        if (errno == EEXIST) {
            ::epoll_ctl(epoll_fd_, EPOLL_CTL_MOD, fd, &ev);
        }
    }
}

/**
 * @brief 移除 fd 的事件监听
 * @param fd 目标文件描述符
 */
void EventLoop::unwatch(int fd) {
    callbacks_.erase(fd);
    // 即使 fd 已关闭，epoll 也会自动清理
    ::epoll_ctl(epoll_fd_, EPOLL_CTL_DEL, fd, nullptr);
}

/**
 * @brief 修改 fd 监听的事件类型
 * @param fd     目标文件描述符
 * @param events 新的事件掩码
 */
void EventLoop::set_events(int fd, uint32_t events) {
    auto it = callbacks_.find(fd);
    if (it == callbacks_.end()) return;

    struct epoll_event ev;
    ev.events   = events;
    ev.data.ptr = &it->second;
    ::epoll_ctl(epoll_fd_, EPOLL_CTL_MOD, fd, &ev);
}
