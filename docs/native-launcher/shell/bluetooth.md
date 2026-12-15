# 托管蓝牙入口

Native 启动时读取具名配置桶的 layout.json → layoutModel。启用 bluetooth 的桌面先协商扩展握手；旧宿主拒绝时整条栏留给 Quick。无该组件时走原协议。启动器模式不请求蓝牙。Quick 是唯一设备控制方，不传设备名、地址或对象路径。左键进入既有蓝牙页，中键只在有适配器时发出切换请求。

![私有桌面的 Native 顶栏](managed-bar.png)

![从上到下：不可用、开启、关闭](bluetooth.png)

私有 KWin/Xwayland/Niri，1280×800，48 px 顶栏。第一行是真实无系统总线的宿主：中键没有发出切换，左键请求对应分区。后两行是单独的私有数据夹具（替代蓝牙服务数据与切换接收端），信号 55%、电量 68%，真实指针中键后收到关闭状态。没有测试物理适配器、配对或连接。

![左键打开 Quick 蓝牙页](bluetooth-panel.png)

[会话日志摘录](bluetooth.txt)含无蓝牙布局、带蓝牙布局、旧宿主回退与数据夹具。组件名称差集用 python3 scripts/native-inventory.py 复查，不代表完整功能对等。
