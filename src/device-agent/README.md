# mf936-agent

`mf936-agent` 是设备端短信云接口客户端的实验性实现。它从短信后端读取消息、调用云接口上传，并轮询云端指令以发送短信和回报结果。它与管理前端及 `ss-api` 是独立程序，不能根据源码存在推断当前设备正在运行它。

2026-11-03 审查中的短信丢失与安全问题已按报告修复（云端确认、按 id 队列、指令状态机、TLS 校验、收件状态筛选、超时语义、身份删除等，逐项见 [修复记录](../../docs/review-2026-11-03-fixes.md)）。**这些修复只经过宿主/伪串口/桩服务验证，未在真实设备与真实云端完成验收；在实机验证前仍不应依赖它处理重要短信。**

## 可靠性模型

- **上传确认**：只有云端 HTTP 2xx 且业务 `ok=true` 才算上报成功；4xx/`ok=false`/解析失败保留 pending 记录与设备原件；网络错误、5xx、429 自动重试，401 停止并告警。
- **pending 队列**：每条记录有稳定 id；上传前不移除，成功后按 id 原子确认，队列头与其他记录互不影响；同内容记录不重复入队。删除设备短信前，后端先做号码+正文身份一致性检查。
- **指令状态机**（`cmd_state.json`）：`PENDING`（已认领待执行，崩溃后恢复执行）→ `EXEC_OK` / `EXEC_FAIL`（明确结果）→ `EXEC_UNKNOWN`（超时/中断，结果未知）→ `DONE`（回报成功，保留用于去重）。结果未知不自动重发；重复认领回报 `DUPLICATE_LOCAL`。`direction=out` 记录与结果回报失败都会在后续轮次补报。
- **发送结果**：`sms_send` 返回 OK / FAIL（明确拒绝，如未得到 `>` 提示符、`+CMS ERROR`、服务不可达）/ UNKNOWN（超时或 IO 异常）。UNKNOWN 不当作失败重试，也不承诺恰好一次投递。
- **收件筛选**：仅 `REC UNREAD`/`REC READ` 作为收件上报；已发（STO SENT）与草稿（STO UNSENT）不作为收件，不会被误报或删除。
- 局域网本机 HTTP 后端仍不加密；云端 HTTPS 使用 mbedTLS（TLS 1.2，ECDHE-RSA + AES-GCM），默认校验证书链与主机名（`ca_file` 可配 CA 路径，证书有效期依赖设备系统时间正确）。同一云端主机的 TCP+TLS 连接会复用（空闲 45 秒或服务端关闭后重连；复用失效时自动重连重试一次）。`tls_insecure=1` 只应用于隔离调试。无可用 CA 时 agent 拒绝连接，不会静默降级。

## 短信后端

配置中的 `ss_api_url` 非空时，经 `ss-api` 的 HTTP 短信接口操作，读取 `ss_api_token_file` 中的控制令牌。地址必须与 ss-api 实际监听及 Host 校验一致（默认 `http://192.168.0.1:8080`，本机访问也用该地址）。否则使用 `sms_at_port` 直连 AT；两项均为空时使用 MOCK。已有 `ss-api` 占用 AT 串口时应通过 HTTP 后端。

配置模板是 [mf936-agent.conf.example](mf936-agent.conf.example)。解析器剥离整行注释及值后的"空白+#"行内注释；含 `#` 的值不要在同行写注释。`api_token` 至少 16 字符。数据目录与队列文件权限为 0700/0600（含号码与正文，其他本地用户不可读），daemon 运行时 umask 077。`batch_limit` 现已用于限制单轮认领数量（上限 32）。

## 构建与执行

```sh
./scripts/deploy/build-mbedtls.sh # 构建 mbedTLS 3.6.2 静态库（host + ARMv6），产物在 build-artifacts/deps/mbedtls/
make -C src/device-agent          # 宿主程序，静态链接 mbedTLS
make -C src/device-agent test     # 单元与桩测试（独立临时目录，不触碰 /tmp 固定路径）
make -C src/device-agent arm      # ARMv6 软浮点静态构建（需项目内 Zig 与已构建的 ARM mbedTLS）
```

mbedTLS 配置为 TLS 1.2 客户端最小集（[vendor/mbedtls_config_mf936.h](vendor/mbedtls_config_mf936.h)），库与 agent 必须使用同一份配置。云端根证书可只部署 `scripts/device/certs/digicert-global-root-g2.pem`（约 1.3 KB），避免解析整包系统 CA。

`make test` 运行两组测试：`test_selftest`（JSON/HMAC/store 状态机/配置解析/云端判定）与 `test_cloud`（用桩模拟云端 4xx/业务失败、网络超时、重试与 401，验证只有 2xx+`ok=true` 才确认上报）。测试使用 `mkdtemp` 独立临时目录。栈预算：大缓冲为静态分配，主调用链最深约 17 KB（`-fstack-usage` 宿主上界），远低于设备历史记录的 128 KiB 软限制；实测峰值仍应在目标机确认。

运行方式为 `mf936-agent -c 配置文件`；`-f` 前台运行，`-t` 执行一轮后退出。即使是 MOCK 短信后端，一轮执行仍可能访问配置的云端接口。

源码按功能分为 `main.c` 主循环、`cloud.c` 云接口、`http.c` TLS、`store.c` 本地存储、`sms_backend.c` AT/MOCK 和 `sms_backend_http.c` HTTP 后端。更多构建信息见[开发文档](../../docs/development.md)。
