#pragma once

#include <sys/epoll.h>
#include <functional>
#include <unordered_map>
#include <memory>
#include <cstdint>

/**
 * @brief 基于 epoll 的事件循环（替代之前的协程调度器）
 *
 * 核心机制：
 * - epoll_wait 等待事件
 * - 每个 fd 关联一个回调函数
 * - 事件到达时调用对应的回调
 */
class EventLoop {
public:
    using EventCb = std::function<void(uint32_t events)>;

    EventLoop();
    ~EventLoop();

    EventLoop(const EventLoop&) = delete;
    EventLoop& operator=(const EventLoop&) = delete;

    /// 启动事件循环（除非 stop() 否则不返回）
    void run();

    /// 停止事件循环
    void stop() { running_ = false; }

    /// 注册 fd 的事件监听
    void watch(int fd, uint32_t events, EventCb cb);

    /// 移除 fd 的监听
    void unwatch(int fd);

    /// 修改 fd 监听的事件类型
    void set_events(int fd, uint32_t events);

    /// 设置每次 epoll 轮询后的回调（用于清理等定时任务）
    using TickCb = std::function<void()>;
    void set_tick_cb(TickCb cb) { tick_cb_ = std::move(cb); }

    /// 当前 EventLoop 实例
    static EventLoop* cur() { return current_; }

private:
    static constexpr int MAX_EVENTS = 1024;
    static thread_local EventLoop* current_;

    int    epoll_fd_;
    bool   running_{true};
    std::unordered_map<int, EventCb> callbacks_;
    TickCb tick_cb_;
};
