# 审查报告修复记录（2026-11-03）

对应 [审查报告](review-2026-11-03.md) 的全部 P1/P2/P3 项。修复后的验证全部在宿主/模拟环境完成（单元与桩测试、伪串口、socket 慢连接、qemu ARM 冒烟），**没有任何一项已在真实设备或真实云端验收**。仍需真机确认的项在每条末尾标注。

## P1

| # | 问题 | 处理方式 | 回归验证 | 待真机确认 |
| --- | --- | --- | --- | --- |
| 1 | 云端拒绝上报仍删除设备短信 | `cloud.c` 重写请求判定：仅 HTTP 2xx 且业务 `ok=true` 才算成功（`cloud_verdict`）；4xx/`ok=false`/解析失败为永久失败（保留记录与原件），网络/5xx/429 重试，401 单独告警。`upload_internal` 只在成功时返回 0 | `test_cloud.c` 桩覆盖 400/`ok=false`/200 无 JSON/500/429/401/重复标记；`test_selftest` 云端判定 | 云端真实 4xx 行为与去重接口 |
| 2 | 上传当前消息却删除队列头另一条；重试先 pop 丢记录 | `store.c` 队列改为稳定 id + 按 id 原子确认（`store_pending_confirm`）；上传前不移除唯一持久副本；`main.c` 重写为逐条"持久化→上传→确认→身份校验删除"；同内容记录不重复入队；旧 `executed_cmds.json` 导入为 DONE，缺 id 旧记录补 id 迁移 | `test_selftest`：确认一条不删另一条、幂等确认、迁移 | SIM 槽复用现场行为 |
| 3 | 发送失败/中断缺可靠结果状态 | `cmd_state.json` 指令状态机：claim 先持久化 `PENDING`（崩溃恢复继续执行），结果为 `EXEC_OK`/`EXEC_FAIL`/`EXEC_UNKNOWN`（超时不判失败）→ 补报 out 记录与结果 → `DONE` 保留去重；重复认领回报 `DUPLICATE_LOCAL`。**不承诺恰好一次投递**，结果未知上报 `RESULT_UNKNOWN` 供云端对账 | `test_selftest` 状态机转换/迁移；`test_cloud` 回报成功判定 | 真机崩溃-恢复场景 |
| 4 | 云端 TLS 不校验证书与主机名 | `http.c`：默认 `SSL_VERIFY_PEER` + `SSL_set1_host` 主机名 + SNI；`ca_file` 配置 CA 链（默认系统路径），无可用 CA 拒绝连接而非降级；证书有效期依赖系统时间（失败时提示检查 NTP）；仅显式 `tls_insecure=1` 才跳过并告警 | 编译链接；宿主单测不访问网络。**未做真实 TLS 握手验证** | 目标站点证书链兼容性、设备时间与 CA 包部署 |
| 5 | 收件轮询把已发/草稿当收件 | agent 两个后端只接受 `REC UNREAD`/`REC READ`；AT 直连后端补齐 stat 解析（此前完全不筛）；ss-api 列表保留 stat 供界面 | `test_sms_api.py`：草稿/已发不进入收件上报路径（agent 侧筛选逻辑在 agent 后端内，stub 覆盖 ss-api 列表语义） | 真机 CMGL 各 stat 输出格式 |
| 6 | 发送 JSON 转义未解码 | `ss-api.c` 新增 `json_field`：完整反转义（`\" \\ \/ \b \f \n \r \t \uXXXX` 及代理对），拒绝原始控制字符与非法转义（400） | `test_sms_api.py`：换行/引号/反斜杠/中文往返一致；非法 `\q` 返回 400 | — |
| 7 | UCS2 响应下号码未解码 | `at_sms.c`（ss-api）与 agent AT 后端按设备响应规则解码号码：UCS2 hex 且解码结果为电话号码字符集才使用，否则保留原样（兼容 IRA 输出与异常编码） | `test_sms_api.py`：`+8613800138000` 的 UCS2 hex 正确解码 | 真机号码字段实际编码 |
| 8 | APN 稀疏槽位错位 | 新模块 `apn-slots.js`：保留设备原始槽号（不再用数组下标覆盖）；新增 APN 用 `firstFreeSlot` 显式选空槽（跳过预设槽 0，IPv6-only 槽也算占用），无空槽报错 | `network.test.js`：槽 0/2 稀疏保持原号、空槽查找、源码断言 | 稀疏槽位是否在该固件出现 |
| 9 | 改 LAN 地址后新后台无法启动 | 在完整支持动态迁移前禁止通过页面改管理地址：`managementIpChangeBlocked`（同址放行）+ 输入禁用 + 警示说明；boot.sh 与 ss-api 默认绑定保持 192.168.0.1 一致 | `lan-validation.test.js` + 源码断言 | 未来若实现迁移，需验证 ss-api 监听/Host/Origin/boot 就绪联动 |
| 10 | 两个后端发送等待时间不匹配 | agent HTTP 后端按操作分配总预算（发送 70s，覆盖 ss-api 提示符 5s + 确认 45s + 余量），连接与读取都在预算内；发送超时返回 `SMS_SEND_UNKNOWN`，不自动重发 | `test_sms_api.py` 发送超时→503 "unknown"；agent `sms_send` UNKNOWN 分支 | 实际运营商延迟分布 |
| 11 | 直连 AT 后端不识别发送提示符 | `sms_backend.c` `at_command` 支持 prompt 终态（`>`）；终态按完整行匹配（同时修复正文含 "OK" 提前截断的问题） | 与 ss-api 共用流程在 `test_sms_api.py` 间接覆盖（提示符阶段）；agent AT 直连路径需真机 | 真机 rpm1 直连发送 |
| 12 | ARM 调用链超设备栈限制 | 大缓冲全部改静态/堆（http.c 响应缓冲、agent 收件缓冲、指令/收件数组）；CMGL 逐行解析替代 2048/4096 项指针数组（ss-api 与 agent 同步修）；删除未用局部大数组 | 宿主 `-fstack-usage`：最深链 main(10.5K)+request_retry(1.5K)+http_request(4.6K) ≈ 17KB；`ss-api-arm` 与 `test_sms_api` 在 qemu + 128KiB 栈限制下全部通过 | 设备实际 RLIMIT_STACK 与峰值栈测量 |

## P2

| # | 问题 | 处理方式 | 回归验证 |
| --- | --- | --- | --- |
| 13 | 示例配置不能连通 + 行内注释并入值 | 解析器剥离"空白+#"行内注释；示例改为 `http://192.168.0.1:8080`（与 ss-api 默认监听及 Host 校验一致）并去关键值行注释；`sms_charset_ucs2=1` 与引擎一致；新增 `ca_file`/`tls_insecure` 说明 | `test_selftest` 配置解析用例 |
| 14 | 单个慢连接阻塞整个服务 | 头部读取 10s、正文 10s、响应发送 60s 总预算（poll 计算剩余）；超时回 408。认证前同样受限 | `test_sms_api.py` slowloris：第二个连接 ≤16s 内被服务，慢连接被预算终结 |
| 15 | 未读/全部复用同一缓存 | `at_sms.c` 缓存解析后的全量列表，按请求过滤输出；`count` 与数组长度一致；`unread` 单独计数；TTL 可经 `SS_API_SMS_CACHE_TTL` 覆盖 | `test_sms_api.py`：全量/未读 count 一致、unread 只含未读 |
| 16 | 短信错误被包装成成功 | `at_sms_*` 统一：显式 AT 错误（+CMS/CME ERROR）返回 -1 + `ok:false`（HTTP 503），不再是空列表/删除成功；agent `sms_delete` 校验业务 `ok`；发送超时返回 "send result unknown" | `test_sms_api.py`：CMS ERROR→503、空列表→200、发送超时→503、删除失败非 200 |
| 17 | 删除只凭可复用索引 | ss-api `/api/sms/delete` 支持附 `addr`/`text`，服务端刷新列表后与槽位内容比对，不匹配或槽不存在拒绝 CMGD；agent 删除也携带身份；前端删除传号码+正文 | `test_sms_api.py`：号码不匹配/正文不匹配/索引不存在均拒绝且不下发 CMGD，匹配才删除 |
| 18 | 黑名单旧快照覆盖新改动 | `aclSnapshotChanged` 比较器 + Wifi.vue 保存前重读 `ACL_mode,wifi_mac_black_list,wifi_hostname_black_list` 与加载时快照比对，变化即中止要求刷新；名字映射改用设备当前名单 | `wifi-validation.test.js` + 源码断言 |
| 19 | 未知流量显示为零 | `traffic.js`：缺失/空/非数字保留 null；未知时暂停用量判断并提示，不再按低用量展示 | `traffic.test.js` |
| 20 | 暂存/备份暴露风险 | store 目录 0700、队列与命令文件 0600（含历史文件 chmod），daemon umask 077；`.gitignore` 增加 `assets/backups/`、`reference/device-snapshots/` | `test_selftest` 权限断言 |

## P3

聊天顺序：`chat.js` 新增 `atDateToMs`（AT 时间含 1/4 小时偏移 → 绝对毫秒），会话内消息按可信时间稳定排序（无日期设备消息保持存储序在最前），本地气泡携带真实时间戳；发送失败的气泡保留并标注"结果未知"。`chat.test.js` 覆盖时区、排序与源码断言。

## 报告勘误与说明

- 报告 #2 中"重试分支在上传前先 pop"与主循环"无条件弹出队列头"两个问题确认属实；修复采用整体替换队列协议（id + confirm），旧 `store_pending_pop` API 移除，pending 文件含旧格式记录时自动迁移补 id。
- 报告 #16 提到 `err_json` 返回 0 使接口以 200 返回 `ok=false`：属实，且影响比报告描述更广（"at unavailable" 也以 200 返回）。现统一为非 2xx（503）+ `ok:false`，前端 `api.smsRequest` 对两种形态均兼容，无需前端配合改动即可识别错误。
- 报告 #18 的"回读仍显示保存成功"现象源于保存后重读的是**本次写入后**的设备值（旧改动已被覆盖，回读自然"一致"）；修复重点放在写入前的最新快照比对。
- 未发现报告有误需要推翻的条目；所有 20 项均在源码中复现核实后才修改。

## 验证汇总（模拟环境）

- 前端：`node --test tests/*.test.js` 60 项通过；`npm run build` 成功。
- 控制服务：4 组 Python 测试通过（含新增 `test_sms_api.py`）；宿主与 ARM（qemu，128KiB 栈限制）均通过。
- agent：`make test` 两组测试通过；宿主与 ARM 构建成功。
- 发布包：`build-release.py` 组装 + `md5sum -c` 校验通过，二进制为 ARMv6 软浮点。
- **以上均为模拟/隔离环境结果，不构成实机验收。** 实机验收至少需要覆盖：真实 CMGL/CMGS/CMGD 行为与 stat 格式、UCS2 号码字段实际编码、真实云端证书链与业务响应、进程崩溃-恢复、SIM 槽复用与并发删除、设备实际栈限制与峰值、LAN/黑名单并发修改现场。
