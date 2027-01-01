# 无线地区 · TB710FU

WiFiRegion 2.0 在 TB710FU 的 macOS 上显示 WCN7850 实际使用的地区和信道。启动应用只读取状态，不会自行切换地区。

## 使用方法

1. 默认使用**自动识别**。驱动优先等待原生 802.11d。若地区仍是全球默认 `00`，会参考当前已建立连接的热点，或 15 秒内来自不同频率和不同 BSSID 的一致地区信息。信息冲突时不自动提交。
2. 要手动选择，按名称或两位地区代码搜索实际所在地，点**应用并保存**并完成系统授权。当前用户最近保存的五个手动地区会出现在**最近使用**。点代码可直接发起切换，重复选择会移到最前。
3. 点**自动**并授权可取消手动偏好。系统会重新识别所在地。取得新信息前，固件可能保留之前的规则。恢复自动不清空最近使用。
4. 查看**实际生效地区**和 5 GHz 信道。热点标注、固件上报、驱动目标和已保存设置各自独立。地区为 `00` 表示仍在用全球默认规则。未知值显示为“尚未识别”。切换可能使当前 Wi-Fi 或 SSH 断开。
5. 手动模式优先于自动识别。它通过 ath12k 的标准地区接口提交请求。固件可拒绝地区，仍然决定允许的信道和功率。仅在固件返回匹配的有效信道表且驱动实际采用该地区后，才确认一次新请求。已与目标一致时无需再次发送。不会取消雷达避让或禁止主动探测的限制。

## 版本与存储

- pl534 需要匹配的 16 KiB 内核和 Wi-Fi 服务。支持手动设置的测试版本需要在构建时显式启用 `TB710FU_WIFI_USER_COUNTRY=1`，仅用于适用的测试环境。普通构建默认关闭手动接口，离线时也不会接收旧的手动偏好。支持手动模式的构建可以在离线时排队，实际地区仍需等无线设备上线后确认。
- pl533 可以查看状态、一次性请求核对和提前保存开机设置。只有点“仅本次断开并识别”并授权，应用才可能主动断开当前连接。pl532 仅支持查看和预存。旧内核本身不能应用新偏好。
- 全机设置在 `/Library/Preferences/org.unixnu.tb710fu.wifi-region`。文件归 root 所有，内容为两位大写地区代码加换行，自动为 `00` 加换行。没有文件时默认自动。现有 Wi-Fi 服务在开机时读取，驱动在无线开关、睡眠和唤醒期间保留偏好。无需新建登录项。
- 最近使用保存在当前用户的应用偏好。应用不存储网络密码，不修改已保存的网络，不向外部服务发送位置。

## 构建及验证

在配有 Xcode 的 Apple Silicon Mac 上运行 `bash build.sh`。加 `--render` 会额外检查五种模拟界面。临时签名用于本地测试，未做 Apple 公证。解压 `out/WiFiRegion.zip` 后将应用放入“应用程序”。

使用以下命令只读查询无线状态。

```sh
/Applications/WiFiRegion.app/Contents/MacOS/WiFiRegion --status
```

## Driver interface

`kern.tb710fu_wifi_region_status` starts with the version. The next nine
decimal fields are applied domain, last 11d detection, request, phase,
active and passive 5 GHz counts, active bitmap for channels 149 through
165, cooldown seconds and link state. Version 2 appends preference,
observed country, target, source, rejection, most recent valid firmware
table and capabilities. Countries use the two ASCII bytes in big-endian
order. Missing values are zero. World is 0x3030. Capabilities are current
country (1), user selection (2) and native 11d (4).

`kern.tb710fu_wifi_region` is a privileged comparison request only.
`kern.tb710fu_wifi_region_preference` accepts a privileged ISO code or
zero for automatic mode. Bit 16 marks a one-time startup replay so a
restarted service cannot overwrite a newer interactive choice.
