# 设备维护工具

这些脚本面向项目记录中的 MF936 固件，不会自动识别适用于其他设备的操作。先确认设备、供电、连接及备份；如连接多个 ADB 设备，显式设置 `ADB_SERIAL`。`recover0581.sh` 是例外：它会为唯一匹配的 MF936 重试存储 LUN 扫描，并重启调用用户的 ADB 服务；不会重启设备或写设备配置。

| 工具 | 用途 | 示例 |
| --- | --- | --- |
| `backup_mtd.sh` | 通过 ADB 分块读取一个 MTD 分区，逐块与整分区校验；输出文件不能已存在 | `./scripts/device/backup_mtd.sh 5 /安全目录/mtd5-新备份.bin` |
| `recover0581.sh` | 切换唯一的 MF936 USB 模式、清理接口占用并恢复 ADB | `sudo ./scripts/device/recover0581.sh` |
| `at_probe.py` | 向指定主机串口发送一次 AT 命令，默认 `AT`，并恢复串口设置 | `python3 scripts/device/at_probe.py /dev/ttyUSB2` |

各工具支持 `--help`。备份脚本需 ADB root、设备端 `dd`、`md5sum` 和约 5 MiB `/tmp` 空间；会在设备 `/tmp` 创建临时目录，成功或中断时尽力清理。备份可能包含设备标识和个人数据，妥善保管。MD5 用于检测传输错误，不证明备份来源或可恢复性。

USB 模式切换需要 `lsusb`、`usb_modeswitch`、`adb` 和 root 或交互式 sudo。通常直接运行 `sudo ./scripts/device/recover0581.sh` 即可；脚本会自动定位唯一设备与 Mass Storage 接口。若出现多个存储接口候选，脚本会列出目标设备的全部接口（编号、class/subclass/protocol、驱动），提示在终端选择；只接受 class `08` 的存储接口。非交互运行可传 `--interface <接口名>`。切换后，脚本按 USB 描述符识别 ADB（class `ff`/subclass `42`/protocol `01`）和 Mass Storage（class `08`）接口，只解绑被 `usbserial_generic` 抢占的这两类接口，保留调制解调器串口，然后以调用 sudo 的原用户重启 ADB 服务，并等待目标 USB 设备上线。脚本支持已处于 `19d2:0581` 的设备，可直接用于修复接口占用。

部分内核没有 `usbserial_generic/remove_id` 节点，无法删除旧的动态 `new_id`。脚本会解绑当前被 generic 占用的目标接口；之后设备若再次枚举，仍会自动清理 ADB 与存储接口。若切换失败，脚本会停止并提示检查内核日志，不会重启设备或改写 `usb_modetype`。

AT 工具的命令参数会真实发往设备；传入写命令可改变设备状态。它可能需要串口访问权限，不能和其他程序同时占用同一串口。该固件曾对 `ATI` 返回 CME 6003，检查连接时应使用默认 `AT`。不要在命令参数或终端记录中暴露凭据。
