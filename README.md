# libtools

`libtools` 是一个面向嵌入式 Linux daemon 开发的 C99 工具库。第一版目标是把常见后台服务里的事件循环、定时器、信号、日志、配置、命令行参数、pidfile 和 daemonize 逻辑做成可组合的小积木。

## 特点

- 零必选第三方依赖，只依赖 libc 和 Linux/POSIX 系统调用。
- 公共 API 使用 `lt_` 前缀，资源对象使用不透明句柄。
- 错误返回统一为 `0` 或负 `errno`。
- 事件循环基于 `epoll + timerfd + signalfd`，主打单线程 daemon。
- 同时构建静态库和动态库，支持 CMake package 和 pkg-config。

## 构建

```sh
cmake -S . -B build
cmake --build build
ctest --test-dir build
```

可选开启 sanitizer：

```sh
cmake -S . -B build-asan -DLT_ENABLE_ASAN=ON
cmake --build build-asan
ctest --test-dir build-asan
```

### 平台支持

`libtools` 面向嵌入式 Linux，同时在 macOS / BSD 上可编译运行，便于在工作站上开发与测试 daemon 类应用。

- **事件循环** `lt_loop` 在 Linux 使用 `epoll + timerfd + signalfd`，在 macOS / BSD 自动切换到 `kqueue` 后端，`lt_loop_t` / `lt_fd_t` / `lt_timer_t` / `lt_signal_t` 的公共 ABI 两个平台一致。
- **socket 辅助** `lt_tcp` / `lt_connect` / `lt_dns` / `lt_http_client` 通过内部兼容层封装 `SOCK_CLOEXEC` / `SOCK_NONBLOCK` / `accept4`：Linux 走原子 flag，其它平台回退到 `socket() + fcntl()`。
- **Linux 内核观测模块**（`lt_host` / `lt_net` / `lt_proc` / `lt_packet` 采样器 / `lt_nflog` / `lt_nft`）在非 Linux 平台编译为返回 `-ENOTSUP` 的桩实现，`netdashd` / `sysdashd` / `netaudit` / `adfilterd` / `netprobe` 仍可启动，对应视图标记 `unavailable`，与权限不足时的降级行为一致。
- `lt_icmp_echo_once` 依赖 Linux RAW socket 头布局，非 Linux 返回 `-ENOTSUP`；`netprobe` 可改用 `--method tcp` 探测。
- 串口 `lt_serial` / `lt_tty` 基于 POSIX `termios`，已用 `#ifdef` 处理 `CMSPAR` / `TIOCM_*` / RS485 等 Linux 专属字段。

## 使用

```c
#include <tools/tools.h>
```

安装后可通过 CMake：

```cmake
find_package(libtools CONFIG REQUIRED)
target_link_libraries(app PRIVATE libtools::shared)
```

也可通过 pkg-config：

```sh
cc app.c $(pkg-config --cflags --libs libtools)
```

## 配置文件格式

支持简单 `key=value` 和 section：

```ini
root = base

[daemon]
interval_ms = 1000
foreground = true
pidfile = /tmp/minid.pid
```

## 示例

`examples/minid.c` 展示了配置加载、参数解析、日志、pidfile、信号退出和定时器事件循环的组合方式。

## musicroomd

`musicroomd` 是基于 `libtools` 的 Web 音乐室 daemon，提供静态浏览器 UI、REST API、WebSocket 房间同步、本地音乐目录扫描、M3U/URL 源和媒体 Range 服务。

```sh
cmake -S . -B build
cmake --build build
./build/musicroomd --music-dir /path/to/music --port 8080
```

浏览器访问 `http://127.0.0.1:8080/`。公网 HTTPS 建议由 Caddy/nginx 反向代理终止 TLS。

## serialtool

`serialtool` 是基于 `libtools` 的串口调试工具，提供 CLI 直连模式和 Web daemon 模式，支持多会话、文本/HEX、日志捕获、回放、控制线、RS485 和基础协议解码。

```sh
./build/serialtool list
./build/serialtool connect /dev/ttyUSB0 --baud 115200 --timestamp --hex
./build/serialtool serve --bind 127.0.0.1 --port 8082
```

## filexfer

`filexfer` 是基于 `libtools` 的文件传输 daemon + CLI + Web UI，面向 LAN/NAS/嵌入式 Linux 临时传输。它默认绑定 loopback，使用 token 和共享根目录隔离访问，不内置 TLS，公网访问建议放在 SSH tunnel、WireGuard、Caddy 或 nginx 后面。

```sh
./build/filexfer serve --root /data/share --bind 127.0.0.1 --port 8090 --tcp-port 8091 --token auto
./build/filexfer list http://host:8090/ --token TOKEN --path firmware/
./build/filexfer push ./image.bin http://host:8090/inbox/ --token TOKEN
./build/filexfer push ./image.bin http://host:8090/inbox/ --token TOKEN --resume
./build/filexfer pull http://host:8090/files/inbox/image.bin --output ./image.bin --token TOKEN --resume
```

HTTP 提供浏览器 UI、目录浏览、Range 下载和 tus-like offset 上传；自有 TCP 通道用于 CLI 高速 `push/pull`。上传先写入 `.filexfer/tmp/*.part`，提交时校验 SHA-256 后原子 rename，并在 `.filexfer/state.jsonl` 记录上传状态轨迹。

## cligw

`cligw` 是基于 `libtools` 的 Telnet CLI 网关，面向嵌入式 Linux、产测和自动化测试场景。它连接上游设备 Telnet CLI，例如路由器 `host:23`，同时提供浏览器页面、下游 Telnet gateway 和 REST `send/expect` 自动化接口。v1 不暴露本机 shell，也不保存上游用户名或密码。

```sh
./build/cligw serve --bind 127.0.0.1 --http-port 8084 --telnet-port 2323 --token off \
  --profile router=192.168.1.1:23 --prompt "# "
./build/cligw sessions --server http://127.0.0.1:8084
./build/cligw expect --server http://127.0.0.1:8084 --session dut1 \
  --send "show version" --expect "# " --timeout 3000
```

浏览器访问 `http://127.0.0.1:8084/`。普通 Telnet 客户端可连接 `127.0.0.1:2323`，在 prelude 中使用 `open PROFILE SESSION`、`attach SESSION`、`list`、`quit`。token 默认关闭以方便测试网使用；启用 `--token auto|TOKEN` 后，Web/REST/WS/Telnet prelude 都需要 token。

## dotsroomd

`dotsroomd` 是基于 `libtools` 的 Web 双人点格棋服务，支持创建房间、复制加入链接、两人对战和观战。服务端权威校验落边、得分、额外回合和终局，前端使用原生 Canvas + WebSocket。

```sh
./build/dotsroomd serve --bind 127.0.0.1 --port 8085
./build/dotsroomd serve --bind 0.0.0.0 --port 8085 --room-ttl 3600
```

浏览器访问 `http://127.0.0.1:8085/`。默认棋盘为 `4x4` boxes，可在创建房间时选择 `2..8`。v1 不做账号、AI、排行榜、持久化或内置 TLS。

## trailroomd

`trailroomd` 是基于 `libtools` 的 Web 多人光迹竞技场，支持创建房间、链接加入、2-8 人实时对战和观战。服务端以固定 tick 权威模拟移动、轨迹、碰撞、回合和积分，前端使用原生 Canvas + WebSocket。

```sh
./build/trailroomd serve --bind 127.0.0.1 --port 8086
./build/trailroomd serve --bind 0.0.0.0 --port 8086 --room-ttl 3600
```

浏览器访问 `http://127.0.0.1:8086/`。玩家使用 ←/→ 或 A/D 转向，移动端可用页面按钮；v1 不做 AI、聊天、排行榜、持久化或内置 TLS。

## dashroomd

`dashroomd` 是基于 `libtools` 的 Web 多人动作乱斗竞技场，支持创建房间、链接加入、2-8 人对战和观战。服务端权威模拟移动、冲刺、射击、拾取物、击倒和多轮积分，前端使用原生 Canvas + WebSocket。

```sh
./build/dashroomd serve --bind 127.0.0.1 --port 8087
./build/dashroomd serve --bind 0.0.0.0 --port 8087 --room-ttl 3600
```

浏览器访问 `http://127.0.0.1:8087/`。玩家使用 WASD/方向键移动，鼠标或触摸瞄准，空格/点击射击，Shift/双击冲刺；v1 不做 AI、聊天、排行榜、持久化或内置 TLS。

## netdashd

`netdashd` 是基于 `libtools` 的 Linux 网络监控仪表盘，面向嵌入式 Linux、网关、NAS、工控设备和现场运维。它采集本机接口、链路、速率、协议栈、socket/process、conntrack、softnet，并可选用 AF_PACKET 做包头采样聚合；权限或内核能力不足时对应视图会标记 unavailable。

```sh
./build/netdashd serve --bind 127.0.0.1 --port 8088
./build/netdashd serve --bind 0.0.0.0 --port 8088 --sample-ms 1000 --history 300 --packet-sample on
./build/netdashd serve --config ./netdashd.conf
```

浏览器访问 `http://127.0.0.1:8088/`。默认忽略 `lo`，包头采样默认关闭且只解析 header，不保存 payload。v1 不内置 TLS、远程多设备采集、长期数据库或 Prometheus scrape endpoint。

## netprobe

`netprobe` 是基于 `libtools` 的主动网络探测工具盒，提供 CLI、Web 工作台和 WebSocket 实时结果入口。v1 覆盖 TCP/UDP 连通性、DNS、HTTP timing、可选 HTTPS/TLS、connect 扫描、RDNS/WHOIS、ICMP ping 降级、PMTU/trace 能力标记和协作式 perf CLI。默认绑定 loopback，不自动启动服务；raw ICMP/trace/PMTU 权限不足或能力未启用时会明确返回 unavailable。

```sh
./build/netprobe ping example.com --method tcp --port 443 --count 3 --json
./build/netprobe dns example.com --type A --server 1.1.1.1 --json
./build/netprobe tcp 127.0.0.1:80 --timeout 1000 --json
./build/netprobe http http://example.com/ --method GET --json
./build/netprobe scan 192.168.1.1 --ports 22,80,443 --json
./build/netprobe whois example.com --server whois.iana.org --json
./build/netprobe serve --bind 127.0.0.1 --port 8089 --token off
```

浏览器访问 `http://127.0.0.1:8089/`。默认构建保持零必选第三方依赖；如需 HTTPS timing 和 TLS 证书探测，使用：

```sh
cmake -S . -B build-tls -DNETPROBE_ENABLE_OPENSSL=ON
cmake --build build-tls
```

## netaudit

`netaudit` 是基于 `libtools` 的 INPUT/FORWARD 流量审计工具箱，提供 CLI 和 Web 实时看板。v1 默认使用 AF_PACKET 做旁路包头采样；启用 `--capture both --audit-hook auto` 时会安装托管 nftables/NFLOG 审计钩子，从而更准确地区分 `input`、`forward` 以及 `pre/post` 阶段。它只保存头部、flow、DNS/HTTP/TLS ClientHello 元信息和风险事件，不保存完整 payload，不导出 PCAP，也不改变防火墙 verdict。

```sh
./build/netaudit serve --bind 127.0.0.1 --port 8092
./build/netaudit serve --bind 127.0.0.1 --port 8092 --capture both --audit-hook auto
./build/netaudit watch --iface eth0 --json
./build/netaudit hook status
./build/netaudit hook install --group-base 240 --snaplen 192
./build/netaudit hook remove
./build/netaudit report --format html --output audit.html
```

浏览器访问 `http://127.0.0.1:8092/`。绑定 `0.0.0.0` 或 `::` 且未显式配置 token 时会自动生成 admin token；启用 token 后 REST/WS 可使用 `X-Netaudit-Token` 头或 `?token=` 查询参数。AF_PACKET 需要 `CAP_NET_RAW`，NFLOG/nft hook 需要 root 或 `CAP_NET_ADMIN`；缺权限时对应能力会降级或显示 unavailable。托管 hook 固定使用 `inet netaudit` 表和非终止 `log group ... snaplen ...` 规则，退出时会尝试清理，崩溃后可用 `netaudit hook remove` 清理。

## adfilterd

`adfilterd` 是基于 `libtools` 的路由器/网关广告过滤应用，采用 DNS sinkhole 模型提供全网广告/跟踪域名过滤。v1 支持 UDP/TCP DNS、hosts/AdGuard/ABP DNS 子集规则、allowlist 优先、blocklist 更新、查询日志、Web 管理页面和托管 nftables DNS 重定向脚本。

```sh
./build/adfilterd serve --dns-bind 127.0.0.1 --dns-port 5353 --web-bind 127.0.0.1 --web-port 8093
./build/adfilterd serve --mode gateway --dns-bind 0.0.0.0 --dns-port 53 --web-bind 127.0.0.1 --web-port 8093
./build/adfilterd test ads.example.com --rule '||example.com^'
./build/adfilterd update-lists --list http://host/blocklist.txt
./build/adfilterd nft status --lan-if br-lan --redirect-port 53
./build/adfilterd nft install --lan-if br-lan --redirect-port 53 --block-dot
./build/adfilterd nft remove --lan-if br-lan
```

浏览器访问 `http://127.0.0.1:8093/`。默认开发模式不会占用 53 端口；网关部署需要显式使用 `--mode gateway` 或配置 DNS 监听地址。绑定 Web 到 `0.0.0.0` 或 `::` 且未配置 token 时会自动生成 admin token。DNS 过滤无法处理 DoH/DoT 绕过、同域名承载广告或网页元素隐藏；v1 不做 TLS MITM、HTTP 代理、浏览器扩展或公网账号系统。

## smscodec

`smscodec` 是基于 `libtools` 的短信 PDU 编解码工具，提供 CLI 和 Web 工作台。v1 聚焦离线编解码：SMS-DELIVER/SMS-SUBMIT PDU、GSM 7-bit、UCS2/UTF-16BE、8-bit 用户数据、UDH 分段信息、分段估算和 `AT+CMGS` 辅助输出；不直接打开串口或发送短信。

```sh
./build/smscodec decode-pdu 07919761989900F0040B919761556321F600009190917173140005E8329BFD06 --json
./build/smscodec encode-submit --to +1234567890 --text "你好" --alphabet auto --json
./build/smscodec encode-text --text "hello ^{}[]\\~|€" --alphabet auto --json
./build/smscodec segment --text "你好" --alphabet auto --json
./build/smscodec at-cmgs --to +1234567890 --text "hello"
./build/smscodec serve --bind 127.0.0.1 --port 8094 --token off
```

浏览器访问 `http://127.0.0.1:8094/`。Web API 默认本地可用；启用 token 后 REST 请求可使用 `X-Smscodec-Token` 头或 `?token=` 查询参数。v1 不做 modem 发送、收件箱管理、SMPP、RCS、MMS、完整 CBS/WAP Push/EMS 解析。

## sysdashd

`sysdashd` 是基于 `libtools` 的 Linux 系统资源监控工具，提供 CLI、Web 仪表盘、REST/WebSocket 和 Prometheus 文本指标入口。v1 采集本机 CPU/load、内存/swap、PSI、磁盘 IO、文件系统、进程、cgroup v2 路径聚合、温度传感器、fd/entropy 和网络概要；深度网络观测继续由 `netdashd` 承担。

```sh
./build/sysdashd serve --bind 127.0.0.1 --port 8095 --sample-ms 1000 --history 600 --token off
./build/sysdashd snapshot --json
./build/sysdashd top --sort cpu --limit 20 --interval 1000
./build/sysdashd ps --pid 1 --json
./build/sysdashd metrics
```

浏览器访问 `http://127.0.0.1:8095/`。`/metrics` 输出 Prometheus text exposition；启用 token 后 REST、WebSocket 和 `/metrics` 可使用 `X-Sysdashd-Token` 头或 `?token=` 查询参数。绑定非 loopback 且未显式设置 token 时会自动生成 admin token。v1 只读采集，不修改 sysctl、不 kill 进程、不清理磁盘，也不做远程多节点 agent、长期数据库、eBPF/perf、SMART 或 GPU 厂商私有指标。

## ntfyd

`ntfyd` 是基于 `libtools` 的 HTTP pub/sub 通知中继，参考 [ntfy.sh](https://ntfy.sh) 的核心语义用 C 极简重写。脚本用一行 `curl` 发布消息到 topic，手机 App 或浏览器通过 WebSocket 长连接订阅即可实时收到推送；本地设备无需推送证书或联网，手机只要能访问设备端口即可。它面向嵌入式 Linux / NAS / 路由器 / 工控现场的告警与事件分发。

```sh
./build/ntfyd serve --bind 127.0.0.1 --port 8096 --auth off
./build/ntfyd serve --bind 0.0.0.0 --port 8096 --auth token
./build/ntfyd serve --bind 127.0.0.1 --port 8096 --upstream https://ntfy.sh/my-prefix
```

发布与订阅：

```sh
# 脚本发布（任意 HTTP 客户端）
curl -d "磁盘使用率 95%" -H "Title: DiskAlert" -H "Priority: high" \
  http://127.0.0.1:8096/alerts?token=$PUB_TOKEN

# CLI 发布（stdin 或位置参数）
echo "backup done" | ./build/ntfyd publish alerts --server http://host:8096 --token $PUB_TOKEN
./build/ntfyd publish alerts --server http://host:8096 --title "Boot" "system started"

# 浏览器或手机 ntfy App 订阅 ws://host:8096/ws/alerts?token=$SUB_TOKEN
# 一次性拉取历史
curl http://127.0.0.1:8096/alerts.json?token=$SUB_TOKEN
```

鉴权使用发布 / 订阅双 token：每个 topic 拥有独立的 `publish_token`（脚本持有）和 `subscribe_token`（手机 App / 浏览器持有），两者互不通用，泄露订阅 token 不能注入消息。`--auth off` 用于纯内网测试；`--auth token` 强制双向校验；绑定非 loopback 且未显式配置 token 时会自动生成 admin token 管理 `/api/*`。

上游转发 `--upstream URL` 把本地 topic 的消息异步 POST 一份到公共 ntfy.sh 或另一台 ntfyd，便于设备在内网、手机订阅公共服务器的场景；转发在 fork 子进程里执行，不阻塞发布主路径。消息在内存按 topic 缓存最近 N 条（默认 64），订阅上线先补发 backlog 再续传实时帧。

浏览器访问 `http://127.0.0.1:8096/` 打开 Web 订阅页（原生 JS，可选调用浏览器 Notification API 弹桌面通知）。`ntfyd publish/subscribe/topic` 是配套 CLI 子命令。v1 不做账号系统、ACL、消息持久化到磁盘、Email/短信/Webhook 转发、附件上传或内置 TLS（公网 TLS 由 Caddy/nginx 反向代理终止）。
