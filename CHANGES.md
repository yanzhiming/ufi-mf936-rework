# CHANGES - 设备端修复（MF936 云端×设备端交叉审查 P0/P1）

## 2026-11-05 前端资源缓存与 ss-api 清理

- `ss-api` 对 `/assets/*` 返回 `Cache-Control: public, max-age=31536000, immutable`（Vite 文件名含内容哈希），`index.html` 与 favicon 保持 `no-cache`。此前所有静态文件均为 `no-cache` 且无 ETag/Last-Modified，手机每次打开后台都重下约 1.1 MB。
- 移除 ss-api 中已废弃的 MiniProxy/VMess 控制面：`MP_*` 常量、`proxy_settings_t`、配置读写/校验/进程查找/启停端点及 `/api/proxy*` 三个路由（约 148 行）。`proxy_goform`/`proxy_login` 是原厂 goahead 转发，保留。ARM 二进制 143,360 → 132,000 B。
- 未接线的 `NetworkProxy.vue`（未注册路由、`api.js` 无对应方法、未进入 dist）归档到 `docs/history/2026-11-05-removed-NetworkProxy.vue` 后从源码树删除。
- 删除设备 `/zfota/mf936-agent/tls-proxy`（3,490,948 B）与 `tls.log`，二者为旧 TLS 转发实验遗留、无脚本引用；`/mnt/userdata/proxy` 下 `logs`、`releases`、`staging` 等目录权限由 0777 收紧为 0700。
- 已部署 `release_20261105_43`（保留 42 供回滚）：ss-api 二进制 143,360 → 132,000 B；实机 VmRSS 220 → 192 kB、VmHWM 240 → 196 kB；`/zfota` 占用 3,832 → 1,920 KB（14% → 7%）。8080/8081 均正常，`/assets/*` 缓存头已在设备验证。

## 2026-11-05 agent 改用 mbedTLS 与 HTTPS 持久连接

- `src/device-agent/http.c` 的 TLS 实现由 OpenSSL 3.5 换为 mbedTLS 3.6.2，配置裁剪为 TLS 1.2 客户端最小集（ECDHE-RSA + AES-GCM + SHA-256/384，P-256，无 TLS 1.3/PSA），见 `vendor/mbedtls_config_mf936.h`。
- 新增 `scripts/deploy/build-mbedtls.sh`：校验并解压 mbedTLS 源码，生成 host 与 ARMv6 软浮点 musl 静态库到 `build-artifacts/deps/mbedtls/`；`Makefile` 的 host/ARM/test 目标改用 mbedTLS，移除 OpenSSL 头与链接依赖（`vendor/openssl_mini.h` 删除）。
- HTTPS 改为持久连接：请求使用 `Connection: keep-alive`，复用同一 host:port 的 TCP+TLS 会话；空闲 45 秒、服务端 `Connection: close` 或 EOF 时关闭；复用的旧连接失效时自动重连并重试一次。响应读取改为正确的 chunked 状态扫描（含 trailer），不再依赖字符串猜测结束位置。
- 宿主验证：`make test` 全部通过；对 `ufi-sms.atour.life` 实测 TLSv1.2 `ECDHE-RSA-AES128-GCM-SHA256`，3 次请求仅 1 次握手；本地 TLS 桩覆盖 keep-alive、chunked、24 KB 响应、10 KB 请求体分片、`Connection: close`、服务端静默断开重连、错误 CA 拒绝。
- 已部署到设备：agent 二进制 3,555,968 B → 334,244 B（约缩小 3.2 MB）；CA 包 223,752 B → 1,294 B（仅 DigiCert Global Root G2）。实机 VmRSS 2,168 → 468 kB、VmHWM 3,344 → 536–556 kB；30–60 秒轮询下 TLS socket inode 保持不变（连接复用生效），云端快照 29 条正常刷新。旧二进制/CA 与回滚脚本保存在宿主 `build-artifacts/device-backups/2026-11-05/`。

## 2026-11-04 移除 MiniProxy

- 停止并卸载设备上的 MiniProxy Lite，包括二进制、VMess 配置、证书、路由数据和日志；透明代理临时规则已清除，后台前端页面隐藏。
- 从 Vue 路由、侧栏和前端 API 客户端移除代理入口。设备端兼容代码已于 2026-11-05 从 `ss-api` 删除。

日期：2026-11-03
范围：仅修复审查清单所列缺陷，未做清单之外的重构。云端配套改动见
`MF936 Cloud/mf936-cloud/CHANGES.md`。

## 2026-11-04 SCTS 时区与 agent 日志时区修复

- 云端接收短信时间固定早 24 小时：`parse_scts_ms` 把 `+CMGL` 日期里的 2 位时区 `+32` 当成 32 小时，而 3GPP SCTS 的 `±zz` 以 15 分钟为单位（`+32` = UTC+8）。现 2 位按 15 分钟解析（范围 0–56），4 位仍按 `hhmm`；单元测试改用真实设备格式 `+32`。
- 实机日志时间早 8 小时：厂商 `date` 通过 uClibc 读取 `/etc/TZ`，而 agent 是 musl 静态程序，`TZ` 为空时按 UTC 输出。agent 日志初始化现在会在 `TZ` 为空时读取 `/etc/TZ` 并设置本地时区。
- 设备系统时钟本身正确（`date` 与 RTC 均为 2026-11-04 晚间 CST），无需校时。
- 云端已有快照中 28 条接收短信仍早 24 小时；设备端短信已按 `delete_after_upload` 删除，无法重传，需在云端数据侧修正。

## 2026-11-04 短信 AT 状态重校准与错误日志

- 短信列表每次读取前，在实际服务串口 `/dev/rpm1` 上重新设置 `CMGF=1`、`CSCS="UCS2"` 和短信存储，避免 AT 通道状态变化后 `CMGL` 返回 `+CMS ERROR`。
- Agent 轮询失败时记录本机 SMS API 的 JSON `error` 字段，不再把 503 的 AT 错误原因折叠成通用“请求失败”；只记录错误字段，不记录短信内容。
- ARMv6 两个二进制构建成功。设备激活 `release_20261104_35`、更新 agent 并保留旧 agent 备份；重启后 agent 正常运行。实机 GET `/api/sms/list?stat=all` 返回 HTTP 200、`ok=true`、`count=0`，agent 后续轮询日志未再出现列表请求失败。当前所选 `SM` 存储区返回 0 条；本次未验证真实短信上传/发送，也未确认 `ME` 存储区是否有短信。

## 2026-11-04 zram 扩容至 20 MiB

- 设备将 8 MiB 程序加入计划后，把 zram 容量从厂商 `/etc/rc` 的 12 MiB 调整为 20 MiB。通过 userdata 的开机钩子在后台服务启动前执行，rootfs 与 `/etc/rc` 保持不变；迁移或扩容失败时保留/尝试恢复厂商 12 MiB 设置。
- 发布并激活 `release_20261104_36`，实机运行新启动钩子成功；`/proc/swaps` 显示 20,476 KiB，已用约 1.4 MiB、剩余约 18.6 MiB。后台 API 与 SMS agent 均运行。
- 该调整只提高压缩交换区上限，不增加物理 RAM；目标程序尚未安装，峰值 RSS 与 OOM 表现待安装后观察。

## 2026-11-03 系统诊断与按需图标

- 设备后台新增“设备管理 → 系统诊断”，以页内标签展示内存/交换空间、根分区与 userdata 使用量、运行时负载、服务状态和 RSS 排序的进程列表。
- 增加受控诊断终端，提供内存、存储、进程、服务、网络与运行时间六项只读预设。服务端只接受固定命令 ID，输出最多 5 KB，执行约 3.5 秒后结束；网页不能提交任意 shell 字符串。
- 菜单与诊断页图标使用 `@vicons/ionicons5` 按名称导入，继续由 Vite 按引用打包。
- ARMv6 后端和前端构建成功；诊断 API 与 uptime 指令返回 HTTP 200。新版发布为 `release_20261103_24` 并已激活到设备 `current`。
- 为释放部署空间，将设备上的 18、19、20 版先备份至本机 `/tmp/mf936-device-backups/` 并核对各自清单后移除；清理时保留当时的当前版与回滚版。

## 2026-11-03 设备内存诊断优化

- MF936 内核未导出 `MemAvailable`；诊断页过去把缺失值解释成 0，显示内存 100% 占用。现用 `MemFree + Buffers + Cached` 做可回收内存估算并标注“估算”。
- `/proc` 进程缓存从 192 项减至 128 项，诊断 JSON 缓冲从 14 KB 减至 8 KB；诊断页自动刷新从 15 秒改为 60 秒。
- 发布 `release_20261103_25`，已激活；诊断 API HTTP 200，实测显示总内存 23.6 MB、估算可用 4.9 MB、空闲页 1.7 MB、zram 剩余约 10 MB。云端 agent 保持运行。

## 2026-11-03 完整分区展示与旧版本归档

- 诊断页完整列出 `/`、`/mnt/imagefs`、`/mnt/resource`、`/mnt/yaffs`、`/mnt/userdata`、`/mnt/nvrofs`、`/zfota` 和 `/tmp`，显示文件系统、只读/可写、容量和剩余空间；`/tmp` 标为内存盘，FOTA 分区标出升级用途。
- 旧发布包 `01–04`、`06–08` 先备份到本机 `/tmp/mf936-device-backups/`，复制至 `/zfota/mf936-archive/releases/` 并逐文件校验 MD5 后，再从 userdata 移除。更新程序可能清理 FOTA 分区内容，本机备份保留。
- `/mnt/userdata` 可用空间由约 1.9 MB 提高至 5.8 MB；`/zfota` 保留约 21.5 MB 可用空间。发布 `release_20261103_27` 并激活，诊断 API 返回 HTTP 200，后台服务运行中。

## 2026-11-03 中文短信发送编码修复

- 原发送路径把正文转为 UCS2 hex 并设置 `CSCS="UCS2"`，却未同步设置文本模式 DCS，基带可能仍按 GSM 7-bit 发送，导致 iPhone 收到乱码。
- 初始化及每次发送前现在都设定 `CMGF=1`、`CSCS="UCS2"`、`CSMP=17,167,0,8`；配置被基带拒绝时会中止发送并返回错误，避免再发送乱码。
- 发布 `release_20261103_28` 并激活。设备短信列表接口 HTTP 200、返回 4 条短信，确认初始化和新 AT 参数设置成功；真实中文短信投递显示仍需用户端到端确认。

## 2026-11-03 后台可用功能收敛

- 首次配置不再出现在常规菜单；仅设备尚未确认隐私说明时由路由强制进入，完成后再次访问会返回总览。
- 扩展功能页只保留已实现可用的短信与防火墙入口；隐藏 USSD、电话簿、SIM 工具及固件关闭/未验证的硬件和存储能力。短信页同样只显示可用的短信标签。
- 系统设置移除在线更新状态轮询、更新状态与操作控件；同时隐藏固件不支持的自动省电提示。
- 新前端已构建为 `release_20261103_13`，清单校验通过，并已激活到设备 `current`；重启后由现有开机钩子拉起后台。救援脚本恢复 ADB 后确认 `ss-api` 正在运行、`192.168.0.1:8080` 正在监听，已从该发布目录拉取并核对前端文件。

## 2026-11-03 云端绑定与本地模式

- `:8080` 增加“云端绑定”页面，可填写云端 HTTPS 域名和后台签发的设备令牌；令牌通过已认证 API 写入设备受限配置，读取接口不回传令牌。
- 绑定后启动短信 agent；解绑时停止 agent 并清除云端令牌。启动脚本只在显式绑定后于设备重启时拉起 agent，未绑定时使用本地模式。
- 自动删除设备原短信默认为关闭，需在绑定页明确启用。
- 兼容设备精简 BusyBox `sh`（关闭算术扩展）：agent 停止检查不再使用 `$((...))`，避免绑定后启动管理脚本被 shell 在执行前拒绝。

## 2026-11-03 后续修复：混合 UCS2 发件号码

设备实测发现号码格式为字面量 `+` 加 UCS2 十六进制数字（例如
`+00380036...`），旧解码器把整串当 UCS2 解析失败后原样展示。`at_sms.c`
现保留 `+` 并解码其后数字；`test_sms_api.py` 增加 `+8619951355003`
回归用例。伪基带短信 API 测试通过，ARMv6 软浮点二进制已重建。

---

## P0-1 统一 HMAC 签名协议

**改动文件**
- `src/device-agent/cloud.c`（`add_sign_header`）

**行为差异**
1. 时间戳改为**秒级**（`now_ms() / 1000`），与云端 ±300s 窗口比较一致（云端同时做了毫秒自适应）。
2. HMAC 密钥维持设备令牌（云端由 `APP_SECRET` 改为设备令牌对齐本端）。
3. 签名原文不变：`METHOD\nPATH+QUERY\nTIMESTAMP\nBODY`。
4. **修复审查遗漏的第四根因**：`add_sign_header` 此前只发送 `X-Signature`，**从不发送 `X-Timestamp` 请求头**——即使密钥/单位都一致，云端也会因「缺少 X-Timestamp」返回 403，`REQUIRE_SIGN=1` 下设备完全不可用。现随请求头发送秒级 `X-Timestamp`（qemu 联调中发现并确认）。

**验证结果**
- ✅ `make test`：test_cloud 新增回归场景——require_sign=1 时请求头必须含 10 位秒级 `X-Timestamp` 与 64 位 `X-Signature`
- ✅ 云端集成测试：秒级签名 200、毫秒自适应 200、±400s 拒绝、APP_SECRET 密钥 403（两端协议一致）
- ✅ qemu 全链路联调（见下文「qemu 受限栈冒烟」）：REQUIRE_SIGN=1 下签名请求全部通过桩端 HMAC 验证

## P1-3 短信 timestamp 改用真实到达时间（SCTS）

**改动文件**
- `src/device-agent/scts.c`（**新增**，`parse_scts_ms` 共用函数）
- `src/device-agent/include/agent.h`（声明）
- `src/device-agent/sms_backend_http.c`（HTTP 后端 `sms_poll_inbox`）
- `src/device-agent/sms_backend.c`（AT 后端 `sms_at_poll_inbox`）
- `src/device-agent/Makefile`（test_selftest 链接 scts.c）

**行为差异**
1. 新增共用 `parse_scts_ms("yy/MM/dd,hh:mm:ss±zz") → epoch 毫秒`：时区支持 2 位（小时）与 4 位（hhmm）、负时区；两位年份 70-99→19xx、00-69→20xx；解析失败返回 -1。
2. HTTP 后端：解析 `items[].date`（ss-api `emit_json` 的 AT 格式字段），失败回退 `now_ms()` 并 `LOG_W`。不再用本机时间充当到达时间。
3. AT 后端：`parse_cmgl_entry` 已提取的 `pending_ts` 送入 `parse_scts_ms`，替换 `m->timestamp = now_ms()`；字段缺失时静默回退，格式损坏时告警。

**验证结果**
- ✅ 单元（test_selftest）：`26/11/02,15:30:00+08` → 1793604600000（与 `date -u` 核对一致）；`+0800` 同值；`-0530` → 1793653200000；空串/缺时区/骨架错/字段越界/1 位时区/NULL → -1
- ✅ 端到端桩（假 ss-api + 真实 socket 调用链）：`date="26/11/02,15:30:00+08"` → ts=1793604600000；`date="not-a-date"` → 回退当前时间且打出 `LOG_W "SCTS 解析失败"`

## P1-4 删除身份校验字段名修复

**改动文件**
- `src/device-agent/sms_backend_http.c`（`sms_delete` 请求体）
- `src/control-service/ss-api.c`（`json_field` 支持整数字面量、`/api/sms/delete` 的 index 提取）

**行为差异**
1. 删除请求体 `"number"` → **`"addr"`**（ss-api 只读 `addr`，原先号码一致性校验被静默跳过）。
2. ss-api 的 `index` 由手写 `strstr` 改为 `json_field` 提取（修复误定位到正文/其他字符串中的 `"index"` 字样）；`json_field` 扩展支持整数字面量（数字/负数按十进制文本提取，浮点/指数返回解析错误），并校验提取结果为纯数字。前端 `frontend-vite` 发送的数字 `index` 与字符串形式均兼容。

**验证结果**
- ✅ ss-api 全量编译通过（`make`）
- ✅ json_field 抽取单测：`{"index":5}`/`"5"`/`-1` 提取正确；`5.5`/`1e3` 拒绝；正文含 `index` 字样/转义引号不再误定位；`addr` 字段提取正确；字段缺失=1、损坏 JSON=-1
- ✅ 端到端桩：`sms_delete(3, "13800138000", "hello")` 实际发出的请求体为 `{"index":3,"addr":"13800138000","text":"hello"}`，旧字段名 `"number"` 不再出现
- ✅ 身份不符时 ss-api 返回 `identity mismatch: addr changed` 的路径由 at_sms.c 既有逻辑（`expect_addr` 现在必非 NULL）承接

## P1-5 指令长度两端对齐，禁止截断发送（设备端侧）

**改动文件**
- `src/device-agent/cloud.c`（`cloud_fetch_commands`）

**行为差异**：认领到 `content` 长度超过 `sizeof(cloud_cmd_t.content)-1`（1023 字节）的指令时，**不截断、不执行**，直接 `POST /api/commands/:id/result` 回报 `{"success":false,"error":"CONTENT_TOO_LONG"}` 并跳过该条（云端侧同时把创建上限收到 1000 字节，见云端 CHANGES.md）。

**验证结果**
- ✅ test_cloud 新增场景：1199 字节 content → fetch 返回 0 条（不入执行列表），且产生 1 次回报调用
- ✅ 云端集成：300 汉字指令设备可认领且 content 完整（900B < 1023B）

## P1-6 pending 队列死信机制（4xx 卡死队头）

**改动文件**
- `src/device-agent/cloud.c`（`request_retry` 增加 out_class、`upload_internal`/`cloud_upload_message` 增加 `permfail` 出参）
- `src/device-agent/include/agent.h`（`cloud_upload_message` 签名、`store_pending_move_to_dead` 声明）
- `src/device-agent/store.c`（`g_dead_file`、`store_pending_move_to_dead`）
- `src/device-agent/main.c`（`note_permfail` 计数、`upload_and_confirm` 返回分类、retry 循环）

**行为差异**
1. `cloud_upload_message(&m, &dup, &permfail)`：`permfail=true` 表示 4xx/业务拒绝（`CLOUD_PERMFAIL`）；网络/5xx/429（`CLOUD_RETRY`）与 401（`CLOUD_AUTH`，需人工换令牌）不算，避免令牌过期时误清队列。
2. 同一 pending id **连续 3 次** PERMFAIL（如云端 `normalizePhone` 拒绝的 `number="12"`）→ `store_pending_move_to_dead(id)`：移入 `<db_path>/dead_letter.json`（沿用 JSON 数组格式与 0600 权限，超 500 条丢最旧），`LOG_E` 告警，队头前进。上传成功会清除该 id 的连续失败计数（「连续」语义）。
3. 写入顺序保证不丢数据：先落死信、成功后才收缩 pending；两步之间任何失败记录要么在 pending、要么两处各一份（云端指纹去重兜底），绝不凭空消失。
4. `main.c` retry 循环：队头刚移入死信（UPLOAD_DEAD）→ `continue` 尝试下一条，本轮 20 条上限不变；其余失败仍立即结束本轮。

**验证结果**
- ✅ test_selftest 新增：move_to_dead 后 pending 队头前进、其后记录原样保留、dead_letter.json 权限 0600 且内容含原记录（`"number":"12"` 与 id）、不存在的 id 不动队列
- ✅ test_cloud：400/200+ok=false → permfail=true；200 不可解析/5xx/401 → permfail=false（不会误入死信）
- ✅ `make all` 全量编译通过

## 通用要求

- 测试同步：`test_selftest.c`（死信 + SCTS 用例）、`test_cloud.c`（三参调用点 + permfail 分类 + 超长指令 + 签名头回归）、`Makefile`（test 链接 scts.c）。
- 代码风格：云端无框架、ApiError 抛错、_lib 模块化不变；设备端 C11、静态大缓冲、0600/0700 权限约定不变。

## qemu 受限栈冒烟（ARM 产物，2026-11-03）

按 [开发文档](docs/development.md) 以 `qemu-arm-static` + 128 KiB 栈限制（设备软限制）冒烟：

| 产物 | 场景 | 结果 |
| --- | --- | --- |
| `ss-api-arm` | `SS_API_TEST_ARM=1`：test_ss_api（静态页/令牌/Host-Origin/白名单）+ test_sms_api（伪串口基带：列表缓存/CMS/UCS2/JSON 反转义/发送状态/删除身份校验/slowloris） | ✅ 全部通过 |
| `mf936-agent-arm` | 自签 CA + 强制证书链/主机名校验 + `REQUIRE_SIGN=1` + MOCK 短信后端：指令认领→MOCK 发送→结果回报→out 记录上报全链路；预置 number="12" 的 pending 跑 daemon 多轮 | ✅ 签名全通过桩端 HMAC 验证；连续 3 次 4xx 移入死信（`dead_letter.json`）、队头前进、其后合法记录同轮正常上报、pending 清空 |

期间发现并修复 P0-1 第四根因（缺发 X-Timestamp，见上）。冒烟为模拟环境结果，实机验收项仍以 [验证记录](docs/verification.md) 为准。

## 验证命令与结果汇总

| 项目 | 命令 | 结果 |
|---|---|---|
| 单元+回归 | `cd src/device-agent && make test` | test_selftest、test_cloud 全部通过 |
| 主程序 | `cd src/device-agent && make all` | 编译通过（-Wall -Wextra 无警告） |
| ss-api | `cd src/control-service && make` | 编译通过 |
| json_field | 抽取单测（/tmp 沙箱） | 全部断言通过 |
| HTTP 后端端到端 | 假 ss-api 桩（/tmp 沙箱，真实 socket） | P1-3/P1-4 验收项通过 |

## 已知边界（不在本清单范围，如实记录）

- 死信化后，若设备原件短信仍在（`delete_after_upload=1` 且删除前云端持续拒绝），下轮 poll 会以新 id 重新入队并再次走向死信；死信文件有 500 条上限兜底，需人工删除设备上该短信以终止循环。原实现该场景为队头永久卡死（后续所有记录无法上报），本修复已消除阻断。
