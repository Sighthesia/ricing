# 启动器独立运行 · M2 / AC-04、05

不动日常桌面、锁屏、登录、快捷键配置或宿主历史。仅使用私有 HOME / D-Bus / Niri、合成配置、无害标记和真实表面日志，不写或运行自动化测试。电源只观察意图、取消和焦点，绝不执行。独立版不虚构会话服务；托管版保留兼容回退。

- [x] AC-O1 独立启动器读取 Quick 的 launch-counts.json，叠加独立启动次数并按较新时间排序。成功启动才加一次，重启保持。托管版只读主机快照、单次上报，不写私有计数；损坏文件不覆盖，不因旧历史损坏丢掉有效来源。
- [x] AC-O2 按 Quick 激活快捷键，保留复制组合键的明确入口。只执行当前真实已加载条目，不解释用户查询为命令；临时标记与私有剪贴板回读。失败有反馈，不重试双发。
- [x] AC-O3 托管原生确认界面：对照原有 PowerConfirmOverlay，阻止按键重复、穿透、双发，取消保留输入和分类，敏感会话操作仍由现有主机裁决；无对应能力保留旧交接。只验证隔离意图、取消及恢复。
- [x] AC-O4 集成构建、私有会话实拍和日志、发行清单、证据与边界，不声称完成 M8。

## Neon 数据层接口

仅 native/launch_history.h、native/launch_history.cpp。class LaunchHistory，公开静态 std::string snapshot() 返回 AppIndex::setRanks 接收的 JSON 对象文本（id → [count,ms]）；static bool record(const std::string &id, long long nowMs) 输入已去掉 .desktop 的 ID，成功为 true。调用方保证仅在独立模式、后台线程串行调用，负责调度、激活和 UI。读取路径：g_get_user_cache_dir()/quickshell/by-shell/<与 native/config_snapshot.cpp 一致的注册入口 MD5>/launch-counts.json，绝不修改。独立版只保存增量到 g_get_user_state_dir()/afloat/native/launch-history.json（AFLOAT_STATE_DIR 明确设置时直接取该目录下 launch-history.json）。兼容 launchCounts/lastLaunches 字典，保留未知字段，非负整数计数（合并到 int 饱和），毫秒保留 64 位。原子替换、权限 0600、坏历史不得静默覆盖；不写其他文件或新增依赖。不记录条目名。

[发行与实拍证据](../docs/native-launcher/ownership/README.md) · 9f6fe263。仅验证隔离环境；会话执行仍归 Quick，动作确认仅向临时替身提交。
