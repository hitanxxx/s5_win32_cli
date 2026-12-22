# s5

**一个极简的 SOCKS5-over-TLS 隧道 —— Windows 客户端。**

> A tiny Windows client that turns a local TCP listener into an encrypted
> tunnel to a remote SOCKS5 server. One process, one JSON file. No driver,
> no virtual network adapter, no installer, no service.
> ~2.5k lines of C, statically linked, single `.exe`.

---

## 这是什么

`s5` 在本机开一个 TCP 端口，把进来的每条连接原样塞进一条到服务器的 TLS 连接里。
服务器的另一头终结 SOCKS5、做 DNS 解析、再出网。

```
  Firefox / 任意程序
        │  SOCKS5 (明文，仅本机)
        ▼
  127.0.0.1:49988
        │
   ┌────┴─────┐
   │  s5.exe  │   ← 本仓库
   │  (TLS)   │
   └────┬─────┘
        │  TLS 1.2 / 1.3  +  预共享密钥认证  +  裸字节转发
        ▼
  你的服务器:33524
        │
        │  终结 SOCKS5，解析 DNS，出网
        ▼
     目标站点
```

**关键点：客户端不解析 SOCKS5，只做字节搬运。**
所有协议逻辑都在服务器端，这正是客户端能这么小的原因。

## 它不是什么

| 不是 | 说明 |
|---|---|
| ❌ **不是 VPN** | 不建虚拟网卡、不改路由表、不接管全局流量 |
| ❌ **不是 OpenVPN / L2TP 的替代品** | 那类方案解决"整个网络接口"，这里只解决"给某些程序一条加密出口" |
| ❌ **不含服务端** | 本仓库只有 Windows 客户端；协议在下面写清楚了，可以自己实现服务端 |
| ❌ **不支持 UDP** | SOCKS5 的 `UDP ASSOCIATE` 未实现，QUIC/HTTP3 不会走这条隧道 |

## 特性

- **单文件、零依赖**：静态链接 OpenSSL，`s5.exe` 拷过去就能跑
- **配置只有一个 JSON**：5 个字段（含本地监听地址），没有配置文件格式、没有安装器
- **事件驱动、单线程**：Windows 上用 [`wepoll`](https://github.com/piscisaureus/wepoll) 把 IOCP 包装成 `epoll`，核心网络代码与 Linux 版共用
- **自带 GUI 外壳**（可选）：`s5ui.exe` 启动/停止内核、编辑配置、查看会话数与 CPU、实时看日志
- **可量化**：连接数、缓冲、超时、事件表全是编译期常量，性能可以算出来

## 快速开始

### 1. 准备工具链

MSYS2 的 **UCRT64** 或 **MINGW64** 环境：

```bash
gcc --version     # x86_64-w64-mingw32, GCC 13+
make --version
```

### 2. 准备 OpenSSL 静态库

仓库里 `openssl_lib/` 应包含 `include/openssl/` 与 `lib64/libssl.a`、`lib64/libcrypto.a`。

自己编一份（约 20~30 分钟，一次性）：

```bash
tar xf openssl-3.*.tar.gz && cd openssl-3.*
./Configure mingw64 no-shared no-tests --prefix=/d/s5/openssl_lib
make -j8 && make install_sw
```

> ⚠️ `mingw64` 目标带 `multilib=64`，库会落到 `lib64/` 而不是 `lib/`。

### 3. 编译

```bash
make          # 产出 s5.exe 和 s5ui.exe
```

单独构建：

```bash
make s5       # 只有控制台内核
make s5ui     # 只有 GUI 外壳
```

### 4. 写配置

```bash
cp cfg.example.json cfg.json
# 编辑 cfg.json，见下方"配置"
```

### 5. 运行

```bash
./s5.exe            # 控制台模式
./s5ui.exe          # 图形界面（会自己拉起 s5.exe）
```

### 6. 让浏览器走它

Firefox 或任意支持 SOCKS5 的程序，指向 `127.0.0.1:49988`（`SOCKS v5`）。

**Firefox 特别注意**：在代理设置里勾上 **“使用 SOCKS v5 时代理 DNS”**——
这样域名会以 `ATYP=0x03` 交给服务器解析，本机不产生 DNS 查询，也就没有 DNS 泄漏。

## 配置

`cfg.json`，**必须存在且必须是合法 JSON**，否则程序启动即退出。

```json
{
    "server_addr":  "203.0.113.10",
    "server_port":  33524,
    "local_addr":   "127.0.0.1",
    "local_port":   49988,
    "auth_key":     "change-me"
}
```

| 字段 | 约束 | 说明 |
|---|---|---|
| `server_addr` | **IPv4 字面量** | 用 `inet_addr()` 解析，**不支持域名**，也不支持 IPv6 |
| `server_port` | 1 ~ 65535 | 服务器监听端口 |
| `local_addr` | IPv4 字面量，默认 `127.0.0.1` | 本地绑定地址；填 `0.0.0.0` 才会对局域网开放 |
| `local_port` | 1 ~ 65535，且 ≠ `server_port` | 本地监听端口 |
| `auth_key` | ≤ 127 字节 | 预共享密钥，握手时发给服务器 |

字段全部可选（缺失时取内置默认值），但**文件本身不能缺**（GUI 与内核的配置读取都按此规则）。

## GUI 外壳（`s5ui.exe`）

`s5_ui.c` 是可选外壳：它把 `s5.exe` 当作子进程管理，读写同目录下的 `cfg.json`。
外壳通过系统 API 获取运行状态，不需要内核暴露控制接口。

![s5 GUI 外壳（下图为展开日志后的界面，默认折叠）](docs/s5ui.png)

| 区域 | 内容 |
|---|---|
| **配置（左上）** | 本地地址/端口、服务器地址/端口、预共享密钥 5 个输入框；运行状态灯（已停止/启动中/运行中/异常退出）；`保存配置`、`重启内核` 按钮。保存前校验（IPv4 字面量、端口 1~65535、两端口不能相同、密钥 1~127 字节）；写入是原子的（临时文件 + `MoveFileEx` 替换） |
| **运行指标（右上）** | **本地会话数**、**远端会话数**、**CPU 占用率**三块大数字；下方显示内核 PID/运行时长、本地监听是否就绪、实际生效的服务器地址。全部每 1 秒刷新 |
| **运行日志（下方）** | 实时显示内核 stdout + stderr；错误行标红；自动滚动 / 复制 / 清空；**默认折叠**成一条标题栏（显示行数与错误数），点“展开日志”或 `Ctrl+L` 展开，再点“收起日志”收起 |

**行为说明**

- 只有点“启动”才会拉起 `s5.exe`；“停止”是强制结束子进程（内核没有优雅退出的控制通道）；“重启内核”= 停止后重新启动（未运行时直接启动），始终使用磁盘上的 `cfg.json`
- 配置编辑器的修改在点击“保存配置”后写入 `cfg.json`；有未保存修改时标题带 `*`。保存时如果内核正在运行，会询问是否重启内核使新配置生效
- “重启内核”遇到未保存的修改会先询问：保存后重启 / 丢弃修改用磁盘配置重启 / 取消
- 右侧指标全部来自操作系统，内核无需上报数据：
  - **本地会话**：内核 PID 名下、本地端口等于 `local_port` 且处于 ESTABLISHED 的 TCP 连接（`GetExtendedTcpTable`）
  - **远端会话**：内核 PID 名下、连接到 `server_addr:server_port` 且处于 ESTABLISHED 的 TCP 连接
  - **CPU 占用率**：`s5.exe` 子进程的 CPU 时间增量 ÷ 墙钟增量 ÷ 逻辑 CPU 数（0~100%，与任务管理器的进程 CPU 口径一致），每秒采样
  - 右下角的“监听地址”通过 TCP 表确认内核是否真的在所配置地址上监听；端口被其他进程占用时会显示占用 PID
- 日志卡片按内容收缩/展开：折叠时窗口高度贴合内容；展开时多出来的高度全部给日志；折叠状态下只能改变窗口宽度
- 状态里的监听地址 / 远端服务器显示**内核实际生效**的配置；保存后没重启时会提示“重启内核后生效”
- 内核异常退出时状态变为“异常退出”并显示退出码，错误进入日志
- 记住窗口位置、自动滚动（`HKCU\Software\s5ui`），不写入 `cfg.json`；日志每次启动默认折叠，不记忆上次展开状态
- 单实例：再次启动会把已有窗口带到前台
- `s5ui.exe` 必须与 `s5.exe` 放在同一目录；配置固定为该目录下的 `cfg.json`

**快捷键**：`Ctrl+S` 保存，`Ctrl+L` 展开/收起日志。

**Firefox 配置手册**：见 [`docs/s5-firefox-guide.pdf`](docs/s5-firefox-guide.pdf)，
包含浏览器配置步骤、验证方法、注意事项，以及“为什么只有 Firefox 开箱即用、其他程序默认不生效”。

## 工作原理

每条本地连接的生命周期：

```
1. accept(本地连接)                       cdown
2. connect(server_addr:server_port)        cup
3. net_ssl_create(cup, L_SSL_CLIENT)
   → TLS 1.2 / 1.3 握手，不校验证书（见"安全模型"）
4. 发送认证帧：
      0xAE  0x86  <len>  <auth_key>
      ^^^^^ ^^^^^  ^^^^^
      MG1   MG2    1 字节长度
5. 进入裸字节转发模式，双向 splice：
      cdown.recv → cup.send
      cup.recv  → cdown.send
6. 任一侧出错或空闲超时 → 两侧一起关掉
```

| 常量 | 值 | 含义 |
|---|---|---|
| `TLS_METAN` | 4096 × 3 = **12 KB** | 每个方向每连接的转发缓冲 |
| `TLS_TMOUT` | **12 s** | 单连接空闲超时，有流量就刷新 |
| `NET_EV_MAX` | **768** | 事件表上限；每条代理连接占 2 个 socket，约 **380 并发** |
| `NET_TMOUT` | 5 s | 连接建立超时 |

**没有多路复用**：每条本地连接对应一条独立的 TLS 连接。
好处是逻辑极简、互不阻塞；代价是并发高时服务器要接受同样数量的 TLS 会话。

## 已知限制

| 限制 | 原因 / 影响 |
|---|---|
| **仅 TCP** | 没有 `UDP ASSOCIATE`；QUIC / HTTP3 / 游戏 UDP 无法通过 |
| **仅 IPv4** | `AF_INET` + `inet_addr()`；`server_addr` 不能写域名 |
| **不校验服务端证书** | 见下一节 |
| **本地监听默认只绑 `127.0.0.1`** | 由 `local_addr` 控制；改成 `0.0.0.0` 会对局域网开放，⚠️ 同网段其他机器也能用你的代理 |
| **无多路复用** | 每连接一条 TLS 会话 |
| **Windows only** | 核心网络代码是跨平台的（`epoll` 语义），但构建脚本与 GUI 是 Windows 的 |
| **需要配套服务端** | 本仓库不含服务端，协议见"工作原理" |

## 安全模型

**请先读懂这一节再用。**

| 项 | 实际情况 |
|---|---|
| 传输加密 | ✅ TLS 1.2 / TLS 1.3，服务端套件限定 ECDHE + AES-GCM / ChaCha20 |
| 客户端认证 | ✅ 预共享密钥（`auth_key`），在 TLS 内发送 |
| **服务端认证** | ❌ **不做证书校验**（`SSL_VERIFY_NONE`），任何证书都会被接受 |

**这意味着**：传输是加密的，但客户端**无法确认对面是不是真的服务器**。
如果攻击者能劫持你对 `server_addr` 的 TCP 连接（DNS 污染、ARP 欺骗、BGP 劫持）并出示任意证书，
握手仍会成功，随后你的 `auth_key` 就交给了对方。

**适合的场景**：自己可控的网络路径 + 自己控制的服务器。

**不适合的场景**：需要抗主动 MITM 的场合。要补的话，最小改动是在
`src/net_ssl.c` 的 client ctx 上加 `SSL_CTX_load_verify_locations()` +
`SSL_CTX_set_verify(ctx, SSL_VERIFY_PEER, NULL)`，并固定一张自签 CA。

## 目录结构

```
s5_win/
├── src/
│   ├── main.c               入口：WSAStartup → 配置 → 事件循环
│   ├── tls_tunnel_c.c       ★ 连接生命周期与隧道转发（本项目的核心）
│   ├── net_ssl.c            OpenSSL 封装（握手、收发、错误映射）
│   ├── net_con.c            连接对象、监听、连接建立
│   ├── net_event.c          事件循环（epoll API，Windows 上由 wepoll 提供）
│   ├── net_event_timer.c    定时器（二叉堆）
│   ├── ezcfg.c              cfg.json 读取
│   ├── meta.c               收发缓冲
│   ├── mem.c                内存池
│   ├── log.c                日志
│   ├── bheap.c / queue.c    数据结构
│   └── wepoll.c             vendored：IOCP → epoll 兼容层
├── inc/                     对应头文件
├── openssl_lib/             OpenSSL 头文件与静态库（体积较大，见下）
├── s5_ui.c                  Win32 GUI 外壳（可选）
├── s5_ui.rc                 GUI 资源：manifest + 图标 + 版本信息
├── s5_ui.manifest           visual styles / per-monitor DPI 清单
├── s5_ui.ico                应用图标
├── docs/
│   ├── s5ui.png             GUI 截图（README 用）
│   └── s5-firefox-guide.pdf Firefox 配置手册
├── cfg.json                 运行时配置
└── Makefile
```

**代码规模**（不含 vendored 依赖）：

| 部分 | 行数 |
|---|---|
| 自有 C 代码 | **约 2,500** |
| `wepoll.c`（vendored） | 2,253 |
| `cJSON.c`（vendored） | 约 3,000 |
| `s5_ui.c`（GUI 外壳） | 约 2,600 |

## 构建细节

**用到的系统库**：

```
-lws2_32 -lcrypt32 -lbcrypt -lgdi32 -ladvapi32 -luser32
```

`bcrypt` 是 OpenSSL 3.x/4.x 的 `BCryptGenRandom` 需要的；漏了会报 `undefined reference`。

**GUI 外壳额外需要**：

```
-luser32 -lgdi32 -lcomctl32 -liphlpapi -ladvapi32 -lole32 -lws2_32   # 以及 -mwindows
```

`s5ui` 目标先用 `windres` 把 `s5_ui.rc`（manifest + 图标 + 版本信息）编成
`s5_ui_res.o` 再链接；MSYS2 的 UCRT64/MINGW64 都自带 `windres`。
缺少它时先 `pacman -S mingw-w64-ucrt-x86_64-binutils`（或删掉 Makefile 里的资源依赖）。

**`-march=native` 的警告**：Makefile 现在用的是 `-march=x86-64 -mtune=generic`，产物可以在较老的 CPU 上跑。
如果你为了性能改成 `-march=native -mtune=native`，编译机的指令集会写进 exe，
换到不支持这些指令的机器上会直接 `illegal instruction` 崩溃。**要分发就别用 `native`。**

## 日志

- `pdbg()` / `perr()` → 写 **stderr**，带 `[pDBG]-func:line` 前缀并立即 flush
- `dbg()` / `err()` → 走 `log_print()`，**目前只有 error 级别真正输出**（写 stdout）
- GUI 外壳把子进程的 **stdout 和 stderr 合并到一个管道**，所以两路日志都会出现在日志面板；
  带 `[pERR]` / `[err]` 的行标红，带 `[pDBG]` / `[dbg]` 的行显示为灰色

控制台模式下的输出形如：

```
[pDBG]-main:36 s5 buildts <Oct 26 2026 09:32:26>. OpenSSL ver: OpenSSL 4.1.0
[pDBG]-ezcfg_init:55 server info: <203.0.113.10:33524>
[pDBG]-ezcfg_init:56 local info: <127.0.0.1:49988>
```

## 写在最后

这个项目想解决的事情很小：

> **让浏览器的 SOCKS5 走一条加密隧道，顺带把 DNS 也带上。**

现成的答案是 OpenVPN / L2TP——驱动、虚拟网卡、服务、安装器、一套配置语言。
对这个问题来说，那是几十 MB 的方案在解决几十 KB 的问题。

所以换成：**一个本地监听 + 一条 TLS + 一个预共享密钥，然后搬字节。**

## 许可

本项目代码建议采用 MIT（请作者确认后补 `LICENSE` 文件）。

**注意**：静态链接的 OpenSSL 采用 **Apache-2.0**，分发二进制时需随附其许可证与 NOTICE。
`wepoll` 为 BSD-2-Clause，`cJSON` 为 MIT，二者的版权声明也需保留。
