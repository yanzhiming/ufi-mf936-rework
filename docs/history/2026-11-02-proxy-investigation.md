# 2026-11-02 代理启动调查

> 历史调查记录，描述已移除的代理线；路径与代码状态可能已经改变。当前管理后台不包含代理程序。

## 结论与证据

设备进程的默认栈软限制为 128 KiB（硬限制 unlimited）。修正后的 `ptrace_arm_v3` 先在 TLS 探针上验证：`set_tls`（983045）成功返回，探针正常退出；随后追踪原 `ss-local-test --version`，同样看到 `set_tls` 成功，之后在 `pc=0x42ebc` 收到 SIGSEGV，栈指针由 exec 时的 `0xbef8de60` 降到 `0xbef66260`。对应未剥离构建定位到 `local.cpp` 的 main，`Relays` 局部对象大小为 158,664 字节。设备随后复位；信号到复位的具体内核机制尚未确定。

对照试验中，原始三件套在 `ulimit -s 1024` 后均能执行 `--version`，设备保持在线。将大对象移出栈的候选三件套在默认 128 KiB 栈下均通过 `--version`。补丁、候选文件、构建方法和注意事项见 `stack-fix/README.md`。

另一个独立问题是容量：原始 `ss-local` 用默认 1024 并发启动时，在成功 bind/listen 后尝试分配约 36 MiB，`mmap` 返回 ENOMEM，最终报告 `failed to set up the TCP relay`。设置 `--max-connections 8 --max-udp-sessions 8 --max-dns-queries 8` 后能正常启动并监听。8 是初步测试值，不是长期容量结论。

## 实机测试

- `tlsprobe`：`TLS_OK`，退出码 0；`cppprobe`：`CPP_OK`，退出码 0。
- `test_heap_guard_cpp`：安装分配器后退出码 0，但高文件描述符测试因硬上限 4096 跳过；不代表该部分通过。
- `test_event_cpp`：六项事件测试通过。
- 栈修复候选 `ss-local`：默认栈，限制三个并发参数为 8；PC 运行临时 Shadowsocks 服务与 HTTP 服务，通过设备的 SOCKS 端口请求 HTTP，返回 200 和预期内容。测试进程均已停止。
- `ss-redir`、`ss-tunnel` 目前只验证了 `--version`，未验证数据转发。真实节点、UDP、长期负载、透明代理、UI、CGI、开机启动和移动网络尚未验收。

证据日志：`本轮日志/ptrace3-tls.log`、`本轮日志/ptrace3-ss.log`、`本轮日志/ptrace3-代理启动.log`、`本轮日志/ss-local-端到端.log`。最初诊断版的持久标记文件不存在，只表明标记没有落盘，不能单独证明 main 完全未运行。

## 后续注意

- musl 即使在没有 PT_TLS 段时也初始化线程指针；不能根据有无 PT_TLS 判断是否调用 `set_tls`。
- 测试候选使用缩小的库堆预算。真实流量下的回退与内存余量尚需测量；不要把候选覆盖原始内核当作完整验收。
- 工作区 `部署包/control.sh` 已调整为 userdata 内核路径、1 MiB 栈和保守并发上限，并增加启动检查；仅经过宿主机隔离假进程测试，尚未部署或在设备上验证。前端与 CGI 路径不一致，CGI 的配置处理与鉴权仍未验证。启用 redir 也不等于已配置透明代理规则；不要直接运行旧的整套部署脚本。
- 本轮未写 rootfs、imagefs 或 NV。设备已恢复 0581、ADB 可用；userdata 有测试二进制和日志。
