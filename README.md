# httpserver — 基于 epoll 的 HTTP 文件服务器

计网设计作业：一个从零实现的 **C++11 HTTP 静态文件服务器**，采用 **epoll 事件驱动** 架构，支持目录浏览和静态资源托管。

---

## 功能特性

| 特性 | 说明 |
|------|------|
| ⚡ **事件驱动** | 基于 Linux epoll 的 I/O 多路复用，单线程高效处理并发连接 |
| 📂 **目录浏览** | 自动为目录生成美观的索引页面，支持排序显示 |
| 📄 **静态文件** | 托管 HTML、CSS、JS、图片、PDF 等常见文件，自动识别 MIME 类型 |
| 🛡️ **路径安全** | 拦截 `..` 路径穿越攻击 |
| 📝 **日志系统** | 同时输出到文件和控制台（访问日志、INFO、ERROR） |
| ⚙️ **可配置** | 端口、绑定地址、根目录、日志路径可通过命令行参数设置 |

---

## 快速开始

### 构建

```bash
make
```

编译产物为 `httpserver` 可执行文件。

### 运行

```bash
# 默认配置（端口 8080，根目录 ./webroot）
./httpserver

# 自定义配置
./httpserver --port 8080 --root ./webroot --bind 0.0.0.0 --log server.log
```

### 访问

打开浏览器访问 `http://localhost:8080`。

---

## 配置

支持命令行参数和配置文件（`server.conf.example` 为示例参考）。

### 命令行参数

| 参数 | 简写 | 默认值 | 说明 |
|------|------|--------|------|
| `--port` | `-p` | `8080` | 监听端口 |
| `--root` | `-r` | `./webroot` | 文件根目录 |
| `--log` | `-l` | `server.log` | 日志文件路径 |
| `--bind` | `-b` | `0.0.0.0` | 绑定地址 |
| `--help` | `-h` | — | 显示帮助 |

### 配置文件示例

参考 `server.conf.example`：

```ini
port = 8080
bind = 0.0.0.0
root = ./webroot
log = server.log
```

> **注意**：当前版本仅通过命令行参数解析配置，配置文件的读取需自行扩展。

---

## 项目结构

```
httpserver/
├── src/                    # 源代码
│   ├── main.cpp           # 主函数、配置解析、Connection 状态机
│   ├── http.cpp / .hpp    # HTTP 请求/响应解析与构建、URL 解码、MIME 类型
│   ├── sched.cpp / .hpp   # epoll 事件循环（EventLoop）
│   ├── file_server.cpp/.hpp # 文件服务（目录列表、文件读取）
│   └── logger.cpp / .hpp  # 日志系统
├── webroot/                # 默认静态文件根目录
│   ├── index.html         # 首页
│   ├── hello.txt          # 测试文件
│   └── subdir/
│       └── test.html      # 子目录测试
├── obj/                    # 编译目标文件
├── Makefile                # 构建配置
├── server.conf.example     # 配置文件示例
└── README.md               # 本文件
```

---

## 架构设计

### 总体架构

```
┌────────────────────────────────────────────┐
│                main.cpp                     │
│  ┌──────────┐  ┌────────────────────────┐  │
│  │ FileServer│  │    Logger             │  │
│  │ (文件服务)  │  │  (日志系统)          │  │
│  └────┬─────┘  └───────┬────────────────┘  │
│       │                │                    │
│  ┌────▼────────────────▼────────────────┐   │
│  │         Connection 状态机             │   │
│  │     READING → WRITING → DONE         │   │
│  └────────────────┬─────────────────────┘   │
│                   │                         │
│  ┌────────────────▼─────────────────────┐   │
│  │              EventLoop                │   │
│  │     epoll_wait → 事件回调 → tick 清理│   │
│  └──────────────────────────────────────┘   │
└──────────────────────────────────────────────┘
```

### 事件循环（EventLoop）

- 基于 `epoll_create1 + epoll_wait` 实现单线程 I/O 多路复用
- 每个 fd 关联一个回调函数，事件到达时调用
- 支持 `watch`（注册）、`unwatch`（移除）、`set_events`（修改监听事件类型）
- 每次 `epoll_wait` 返回后调用 tick 回调用于清理已完成连接

### Connection 状态机

每个客户端连接通过有限状态机管理生命周期：

1. **READING** — 注册 `EPOLLIN`，逐步读取数据直到收到完整 HTTP 请求（以 `\r\n\r\n` 为标志）
2. **WRITING** — 构建 HTTP 响应，优先尝试一次写入完成；如果数据未写完，注册 `EPOLLOUT` 继续写入
3. **DONE** — 读写完成，由 tick 回调统一清理资源

### HTTP 请求处理流程

```
客户端请求
    │
    ▼
parse_http_request() 解析原始字节流
    │
    └── FileServer::handle() 处理
            ├── 目录 → 自动生成目录索引页面
            ├── 文件 → 读取并返回（自动识别 MIME）
            └── 不存在 → 404
```

### 日志系统（Logger）

- 同时输出到文件和终端
- 支持三种日志级别：`INFO`（信息）、`ERROR`（错误）、`ACCESS`（访问日志）
- 访问日志格式：`[时间] [ACCESS] 客户端IP "METHOD /path" 状态码`
- 线程安全（使用 `std::mutex` 保护文件写入）

---

## API 路由

| 路由 | 方法 | 说明 |
|------|------|------|
| `/` | GET | 文件列表首页 |
| `/*` | GET | 静态文件或目录浏览 |

---

## 分支说明

- **main** — 初始提交版本
- **client** — 当前开发分支，包含 epoll 事件驱动架构的完整实现

---

## 已支持的 MIME 类型

HTML／CSS／JavaScript／JSON／XML／纯文本／Markdown／PNG／JPG／GIF／SVG／ICO／WebP／BMP／PDF／ZIP／TAR／GZ／MP3／MP4／WOFF／WOFF2／TTF

未识别的扩展名默认返回 `application/octet-stream`。

---

## 清理

```bash
make clean
```

删除编译产物和日志文件。

---

## 许可

本项目为课程作业，仅供参考学习。
