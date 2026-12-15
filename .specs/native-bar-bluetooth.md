# M3 托管顶栏蓝牙
保持日用启动入口原状，不修改宿主蓝牙，不在宿主映射；仅私有 Niri 实拍。Quick 仍是设备和面板权威。
- [x] B1 Native 声明识别 bluetooth，保留 system-monitor 扩展；旧宿主无能力不得抢占含蓝牙布局。
- [x] B2 托管桌面按需订阅 bluetooth:1，接收 bt:<state>:<signal>:<charge>，state 0/1/2 不可用/关闭/开启，后两项为整数百分比，缺电量 -1。不上送名称和地址。bluetooth 点击打开 Quick 对应分区；bt-toggle 中键仅可用时处理。
- [x] B3 私有桌面真实注册配置，核对新旧布局、手势、可用与不可用表现、日志、清单。单列真机未验项，不宣称 M3 完成。

证据：[状态和回退](../docs/native-launcher/shell/bluetooth.md)。设备后端和蓝牙页面仍在 Quick。未验收物理设备、悬停面板、多屏和布局热重载，AC-06/07 不关闭。
