# 经验总结 - MF936 Cloud C11 后台（2026-11-02）

> 历史原始记录，反映当时的状态，可能已被后续验证或代码变更修正；请以 [设备记录](../device.md)、[验证记录](../verification.md) 和当前源码为准。不要直接照搬历史恢复命令。

> 一天的完整链路：方案 → C11 实现 → 内存压降 → 设备部署 → 云端联调。
> 记录踩过的坑和可复用的打法，供后续同类改造直接抄。

---

## 一、C11 嵌入式程序开发

### 1. 免开发头文件对接系统库（最可复用）
- 本机/设备没有 libcurl/OpenSSL 开发包、apt 又被禁时：**自声明 ABI 直接链运行时库**。
  - `vendor/curl_mini.h`：12 个函数 + 常量值抄官方头，链 `-l:libcurl.so.4`。
  - `vendor/openssl_mini.h`：同理链 `-l:libssl.so.3 -l:libcrypto.so.3`。
  - 关键常量值（CURLOPT_*/CURLINFO_RESPONSE_CODE/SSL_*）必须从官方头核对，写错即静默错乱。
- 这套打法让 agent 的宿主依赖降到"只要运行时库存在"。

### 2. zig 交叉编译 arm-linux-musleabi 的四个坑
1. **time64 符号缺失**：zig musl 对 32 位 ARM 把 `clock_gettime/gettimeofday/nanosleep/select/time/localtime_r/fstat` 全部重定向到 `__xxx_time64`，但链接时又不提供——需自写 `time64_shim.c` 补符号。
   - 直接用 ARM EABI 32 位 syscall 号（兼容设备老内核）：clock_gettime=263、gettimeofday=78、nanosleep=166、_newselect=142。
   - **fd_set 必须是 128 字节（32 个 long）**，写小了栈越界随机崩。
   - `struct tm.tm_year` 是"距 1900 的年数"，自实现时别忘减 1900。
   - `fstat` 也在重定向列表里：改用增长式 read 代替 fstat 取文件大小。
2. **`-target arm-linux-musleabi -mcpu=arm1136j_s -static` 三个参数缺一不可**（设备是 ARM1136J-S，ARMv6、无 VFP、软浮点）。
   - 目标名必须是 **musleabi**（软浮点），musleabihf 是硬浮点 ABI，混用会算错浮点参数。
   - **绝对不能去掉 `-mcpu=arm1136j_s`**：zig 默认按 ARMv7 出码并可能用 VFPv3，设备上直接 Illegal instruction（release_20261102_21 的实机教训，不是性能问题）。
   - 若遇到 musl 库内 asm 报错（如 sqrtf 的 `=t` 约束），应改代码规避或换函数，而不是删 `-mcpu`。
   - **烧机前必须验证**：`readelf -A` 应显示 `Tag_CPU_arch: v6`、`Tag_CPU_name: "arm1136j-s"`，且**没有** `Tag_FP_arch` / `Tag_ABI_VFP_args`。
3. **混链两套 musl 必崩**：zig 链接的动态二进制配 alpine 的 libssl → 启动即 SIGSEGV。正确姿势是**全静态**：alpine 官方 CDN 拉 `musl-dev + openssl-dev + openssl-libs-static` 三个 apk 解包做 sysroot，`zig cc -static -nostdinc -isystem <sysroot>/usr/include ... .a 文件`，加 `-s` strip 后 3.5MB 单文件零依赖。
4. zig 本体丢失可从 ziglang.org 断点续传下载（`curl -C -`），约 45MB。

### 3. 内存压降三板斧（实测 2.3MB → 1.0MB）
- **换掉重型 HTTP 库**：libcurl 在 x86 上连带 libcrypto/libssh/krb5，RSS 2.3MB；自研 100 行 HTTPS 客户端（OpenSSL 直连）+ 64KB 响应上限 → 1.05MB。
- **响应缓冲硬上限**：防异常响应（CDN 拦截页、错误页）撑大堆。
- **去重表环形上限**（500 条）：内存/文件体积恒定。
- 测量方法：`/usr/bin/time -v` 峰值 RSS、`pmap -x` 看构成（共享库占大头，独占匿名内存才是真实成本）。

---

## 二、MF936 设备运维

### 4. adb "失踪"的根因与救援（本次最大的坑）
- **现象**：断电重启后 adb 消失，USB 只剩虚拟光驱（`19d2:0548` = NV `PID_TSP_CDROM`）。
- **根因**：`adbd` 仅在 `nv usb_modetype != "user"` 时启动（`/etc/rc` 290 行）；`usb_modetype` 若未被持久化，重启即回 user 模式（纯光驱）。telnetd 也不可用（`telnetd_enable=n`）。
- **修复**：`nv set usb_modetype=debug`（让 rc 走 `usb_devices_debug=diag,adb,serial,mass_storage` 组合）。
- **难点**：修复窗口只有 adb 在线的几秒。解法：
  1. 当时使用的一次性救援脚本（已清理）：usb_modeswitch 弹光驱 → 解绑存储接口 → 等 adb；当前工具见 `scripts/device/README.md`。
  2. 抢不到就用轮询脚本（`build/grab_window.sh` 思路：1 秒轮询 `adb devices`，一上线立刻在**同一条 adb shell**里完成 nv 持久化 + 验证）。
- **教训**：改设备 NV 后立即验证持久化（重启一次确认）；任何"临时 nv set"都会在下一次断电归零。

### 5. 设备验证要"单条会话一次完成"
- adb 窗口不稳定时，把写配置、跑程序、抓 RSS、看日志**全部拼进一条 `adb shell '...'`**，避免多条调用中途掉线。
- 长命令的中间文件不要放 /tmp（本环境会清），放工作区或 /mnt/userdata。

### 6. 设备内存摸排标准动作
```sh
for f in /proc/[0-9]*/status; do r=$(grep VmRSS $f|awk '{print $2}'); n=$(grep ^Name $f|awk '{print $2}');
  [ -n "$r" ] && echo "$r $n"; done | sort -rn | head -12
```
- 24MB 机器的家底：zte_mifi 2.1M、hostapd 1M、goahead 1M 为不可动大盘；云控三件套（zte_mqtt_sdk/ztedm_timer/zte_dm）停掉后无水可挤。
- swap 几乎未用 = 无内存压力的可靠信号，比 free 数字更有意义。

---

## 三、云端对接

### 7. 凭据体系（mf936-cloud）
- 后台默认账号：`admin` / `mf936admin`（`_lib/auth.js` 的 env 默认值，**生产必须改**）。
- 设备令牌：**后台显示的 64 位串是 SHA256 哈希**（存库形式），真实令牌只在签发时可见；代码里的引导令牌 `mf936-device-0000` 即默认设备的有效令牌。
- 快速验证手法：`curl -sk -H "X-Api-Token: <token>" https://<域名>/api/stats`，看返回是标准 JSON 还是拦截页。

### 8. EdgeOne 预览域名的坑
- `*.edgeone.cool` 预览域名对所有 API 路径返回 HTTP 页（带 token 参才行），设备端必须用**正式域名**（本次为 `ufi-sms.atour.life`）。
- 腾讯 CDN 域名证书未部署时 TLS 握手直接失败（HTTP=000）；agent 用 `SSL_VERIFY_NONE` 可正常工作，但浏览器访问后台会报证书错——记得在 CDN 补证书。

### 9. 联调顺序的最佳实践
1. 先用 curl 验证域名+令牌（10 秒定位是网络/证书/鉴权哪层的问题）；
2. POST 一条测试短信验证写路径 + 去重（响应含 `duplicate` 字段）；
3. 再上设备跑 `-t` 单轮（MOCK 短信后端，不碰串口）；
4. 最后接 AT 口实测真短信。

---

## 四、遗留事项（下次接手）

- [ ] 设备端：**不要跑 `build/oneshot.sh` / `acceptance_21.sh`**（内置的是硬浮点 agent，跑即 Illegal instruction）；agent 必须先用上面第 2 条的 musleabi+arm1136j_s 参数重编。
- [x] AT 口短信：本固件**没有 /dev/ttyAT0**；真实可用的本机 AT 通道是 `/dev/rpm1`、`/dev/rpm2`（zte_mifi 只占 rpm3–8）。ss-api 已改为独占 `/dev/rpm1`，CMGW/CMGL/CMGD 存储链路已实测通过。注意：`AT+CMGL=<0..4>` 返回 `+CME ERROR: 6004`，**必须用 `AT+CMGL="ALL"`**；rpm 通道独占打开（被占时 EPERM）。
- [ ] 云端改默认密码/引导令牌；CDN 补 `ufi-sms.atour.life` 证书
- [ ] 部署常驻：`/mnt/userdata/agent/mf936-agent -c agent.conf`（rc 加一行拉起）
- [ ] `localtime64_r` 目前实现为 UTC，如需本地时区（日志/时间戳）再扩展
