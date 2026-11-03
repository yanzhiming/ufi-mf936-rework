# MF936 控制服务

`ss-api` 提供管理前端静态文件、受限的原厂 goform 代理和 AT 短信接口。默认监听 `192.168.0.1:8080`，静态文件来自 `$SS_API_ROOT/current/www`；默认根目录为 `/mnt/userdata/proxy`。设置 `SS_API_SMS_PORT=8081` 后，同一进程还提供短信专页端口，并在该端口启用短信 API 白名单；两个端口共享 AT 短信状态与缓存。可用 `SS_API_ROOT`、`SS_API_BIND`、`SS_API_PORT` 配置，AT 串口默认 `/dev/rpm1`，可用 `SS_API_AT_PORT` 覆盖。

## 认证与边界

服务启动前必须存在 `$SS_API_ROOT/api.token`：64 位十六进制字符，普通文件，属主为运行用户，组及其他用户无权限，不能是符号链接。服务不会自动生成令牌。`/api/*` 和除登录挑战等公开查询外的 goform 请求需要 `Authorization: Bearer <token>`；原厂写入还需符合服务白名单，并由原厂服务处理会话和 AD。Host 必须匹配监听地址与端口，携带 Origin 时也必须匹配允许的 Origin。浏览器中的控制令牌存于当前标签页的 sessionStorage。

**令牌自动下发（2026-11-03）**：登录页不再手工输入控制令牌。客户端通过本服务完成原厂 `LOGIN` 且原厂确认成功（HTTP 200 且 `result` 为 `0`/`4`）时，本服务在响应头附带 `X-Control-Token` 下发令牌；密码校验仍完全由原厂 goahead 完成，未通过登录的请求者拿不到令牌，`/api` 与敏感读取的令牌闸门保持不变。令牌本就随每个已认证请求经局域网明文 HTTP 传输，该响应头不新增暴露面；部署中旧版控制服务不含此响应头，届时令牌保护的接口会以 401 提示更新部署。

## 云端短信绑定

`:8080` 的“云端绑定”页通过 `GET/POST /api/cloud-binding` 管理实验性短信 agent。该 API 仅接受现有 Bearer 控制令牌；云端令牌不会通过读取接口返回，设备配置保持 0600。绑定时仅接受 HTTPS 域名，agent 随绑定启动；解绑会停止 agent 并清除设备令牌。开机 hook 只在 `cloud_enabled=1` 时启动 agent。设备短信上传后的原件删除默认关闭，可由用户在页面明确选择。

服务使用 HTTP，局域网传输的令牌及密码不加密；原厂 80 端口的访问策略不受本服务保护。一次实机记录中原厂代理读路径不要求原厂会话，所以不要把原厂登录当作控制令牌的替代。

## 请求时限与串行模型（2026-11-03 审查修复）

服务是单线程串行 accept 循环。为保证单个慢连接不长期阻塞整个服务：头部读取预算 10 秒、正文读取预算 10 秒、响应发送预算 60 秒（`ss-api.c` 内 `*_BUDGET_MS`），超时返回 408 或中断发送。长耗时的 AT 操作（发送最长约 50 秒）发生在请求完整读入之后，仍受响应预算覆盖；更多并发隔离（多进程/事件模型）未实现，属于已知限制。

## 接口与能力

- `GET /api/auth-check`、`GET /api/client-ip`：令牌检查及直连对端地址。
- `GET /api/sms/list`、`GET /api/sms/unread`、`POST /api/sms/send`、`POST /api/sms/delete`：通过 AT 引擎操作短信；引擎无法使用或 AT 返回显式错误（如 `+CMS ERROR`）时以 503 返回 `ok:false`。发送 JSON 为 `number`、`text`；成功发送会另存到权限为 `0600` 的本地 outbox（`agent/local-outbox`），以便页面刷新后仍可显示并由 agent 补传云端；若发送成功但落盘失败，响应含 `history_saved:false`。`GET /api/sms/outbox` 返回本地已发送记录，`?pending=1` 仅返回待上传记录；agent 在云端确认后以 `POST /api/sms/outbox` 携带 `id` 标记完成，记录仍留作设备端历史。删除 JSON 为 `index`，建议附 `addr`、`text` 供服务端与设备当前槽位内容比对，不匹配或槽已不存在时拒绝删除（防索引复用误删）。发送正文按完整 JSON 反转义处理（含 `\n`、`\"`、`\uXXXX` 与代理对）。
- 短信列表缓存解析后的全量数据（TTL 10s，`SS_API_SMS_CACHE_TTL` 可覆盖，0=每次刷新）；`stat=all/unread` 按请求过滤输出，`count` 与数组长度一致，草稿与已发条目保留 `stat` 供界面使用。UCS2 号码按设备响应规则解码，解码结果不是电话号码字符集时保留原样。
- `/goform/`：只转发允许的原厂读命令和写动作。`SS_API_L2_MESSAGING`、`SS_API_L2_STORAGE`、`SS_API_L2_HARDWARE` 是默认关闭的编译期能力开关；开启并不证明对应固件支持。AT 短信接口不依赖这些开关。
- 存储能力开启时提供受限的 SD 上传、下载和短时单次票据接口；实际硬件支持和原厂并发行为须单独验证。
- 旧代理的状态、配置、启动和停止接口已从源码移除；管理服务不控制代理程序。

## 构建和测试

从项目根目录运行：

```sh
make -C src/control-service       # 宿主程序 ss-api
make -C src/control-service arm   # 设备程序 ss-api-arm，需项目内 Zig 工具链
python3 src/control-service/tests/test_ss_api.py
python3 src/control-service/tests/test_l2_policy.py
python3 src/control-service/tests/test_sd_stream.py
python3 src/control-service/tests/test_sms_api.py
```

前三个测试使用宿主临时目录、回环网络和模拟上游；`test_sms_api.py` 在 PTY 伪串口上模拟基带（含 CMGL/CMS ERROR/发送提示符等脚本），覆盖列表缓存、UCS2 号码、JSON 反转义、发送结果状态与删除身份校验。所有测试均不代表实机验收。`SS_API_TEST_ARM=1` 时用 `qemu-arm-static` 在 128 KiB 栈限制下运行 ARM 产物。ARM 构建必须使用 ARMv6 软浮点目标。发布脚本默认使用 `src/control-service/ss-api-arm`；打包前应重新构建并核验该 ARM 产物。其他构建和测试说明见[开发文档](../../docs/development.md)。
