# 迁移基线清单

由 scripts/native-inventory.py 读取工作树中已跟踪文件生成。注册不等于实际挂载，文件数和名称相同也不代表功能等价。阶段与验收见 [迁移计划](native-migration.md)。

|目录（含子目录）|QML|JS|qmldir 中 singleton|
|---|---:|---:|---:|
|services|50|27|43|
|modules/bar|48|18|0|
|modules/lazerbar|98|18|5|
|modules/lock|10|5|0|

## 单例主责交接表

按职责分配，不要求逐文件翻译。只读适配可以前置，写入权和显示权仍按计划分别交接。

|工作包|原单例|
|---|---|
|M1 通用控件|`Motion`、`Color`、`FontService`、`TextSize`、`Tr`、`LazerTheme`、`MotionTokens`、`PopupInputArbitration`|
|M2 启动器|`LauncherService`、`LaunchCountService`、`ClipboardService`、`NiriShortcutService`、`NiriKeybindService`|
|M3 顶栏与窗口|`BarLayoutService`、`IslandService`、`NiriService`、`BarDebugState`、`BarSeamState`、`WindowHintService`、`WindowHintTriggerService`|
|M4 设备|`BatteryService`、`LidService`、`BrightnessService`、`DesktopStandby`、`VolumeService`、`BluetoothService`、`NetworkService`、`SystemMonitorService`|
|M5 通知与信息|`NotificationService`、`NotificationCenterBridge`、`TransientMessageService`、`CalendarService`、`LocationService`、`WeatherService`|
|M5 媒体|`MediaService`、`MediaControlService`、`NeteaseWebLyricsService`、`SpectrumService`、`RipplePulseService`|
|M6 设置与个性化|`SettingsService`、`SettingsOverlayBridge`、`ColorSchemeService`、`AppThemeService`、`ColorService`、`WallpaperService`、`ClockPlacementService`|
|M7 宿主交接|`NativeBridge`|
|M8 会话|`SessionService`|

- 已注册但未分配：—
- 已分配但注册表中未找到：—

## 顶栏布局 ID

- Quick（14）：`clock`、`tray`、`active-window`、`workspaces`、`brightness`、`volume`、`media`、`notifications`、`settings`、`launcher`、`battery`、`bluetooth`、`network`、`divider`
- Native 声明（15）：`launcher`、`active-window`、`workspaces`、`clock`、`divider`、`tray`、`volume`、`network`、`brightness`、`battery`、`bluetooth`、`system-monitor`、`notifications`、`media`、`settings`
- 仅 Quick：—
- 仅 Native：`system-monitor`

## 静态 IPC：10 个目标，41 个方法

|目标|声明文件|源签名（省略返回类型记为 void；运行期以具名实例 show 为准）|
|---|---|---|
|BrightnessService|services/BrightnessService.qml|`setBrightness(delta: real): void`、`stepBrightnessUp(): void`、`stepBrightnessDown(): void`|
|LidService|services/LidService.qml|`setLidScreenOff(enabled: bool): void`、`lidScreenOff(): bool`|
|MediaService|services/MediaService.qml|`playPause(): void`、`previous(): void`、`next(): void`、`debugState(): string`|
|VolumeService|services/VolumeService.qml|`setSinkVolume(volume: real): void`、`stepVolumeUp(): void`、`stepVolumeDown(): void`、`toggleSinkMute(): void`、`toggleSourceMute(): void`|
|debugFullscreenBar|shell.qml|`state(): void`|
|island|services/IslandService.qml|`toggle(): void`、`open(): void`、`close(): void`、`openClipboard(): void`、`openShortcuts(): void`|
|launcher|services/LauncherService.qml|`classic(): void`、`toggle(): void`、`openClipboard(): void`、`openShortcuts(): void`、`chrome(): void`、`iconStats(): void`|
|lock|modules/lock/Lock.qml|`lock(): void`、`unlock(): void`、`isLocked(): bool`|
|native|services/NativeBridge.qml|`preferences(): void`、`stop(): void`、`start(): void`、`status(): string`|
|settings|services/SettingsService.qml|`toggle(): void`、`debugHover(enabled: string): void`、`lastHover(): void`、`snapshotHover(): void`、`debugSurface(mode: string): void`、`openHoverDebug(screenName: string): void`、`debugCategory(category: string): void`、`maskOverride(mode: string): void`|

## 逐目录核对索引

### .

- .qml：`shell`

### modules/bar

- .qml：`BarAudioDeviceList`、`BarAudioMixer`、`BarCalendarPopup`、`BarContent`、`BarContextMenu`、`BarContextPopupActions`、`BarIcon`、`BarMediaPopup`、`BarNotificationsPopup`、`BarOverflowMark`、`BarPill`、`BarPopupActions`、`BarPopupFrame`、`BarPopupHost`、`BarPopupIdentity`、`BarPopupSlider`、`BarSliderPopup`、`BarTrayDrawerContent`、`BarTrayMenu`、`BarTrayMenuContent`、`BarWindowHintContent`、`BarWindowHintEmpty`、`BarWindowHintLabel`、`BarWindowHintStrip`、`ContextMenuRow`、`DockzoneSpectrum`、`MarqueeLabel`、`QsMenuOpenerBridge`、`TopBar`、`WidgetHoverPopup`
- .js：`BarArrivalLogic`、`BarHoverLogic`、`BarPopupMotion`、`BarTrayMenuLogic`、`ContextMenuLogic`、`FullscreenBarLogic`、`HintTitle`、`ListModelSync`、`ShippedWidgets`、`WidgetIcons`、`WindowHintMenuLogic`

### modules/bar/widgets

- .qml：`ActiveWindow`、`Battery`、`Bluetooth`、`Brightness`、`Clock`、`ClockPopupContent`、`Divider`、`LauncherButton`、`Media`、`Network`、`Notifications`、`RollingClockTime`、`RollingDigit`、`SettingsButton`、`Tray`、`Volume`、`Workspaces`、`_mce_harness`
- .js：`BatteryLevel`、`BatteryMetrics`、`ClockCalendar`、`ContextSettings`、`TraySlotLogic`、`WorkspacesElide`、`WorkspacesWheel`

### modules/lazerbar

- .qml：`BarBackground`、`BarBoundaryStrip`、`BarSeamFillets`、`ChargeLimitRow`、`ClickFlash`、`ClockWidget`、`ContextMenu`、`DropdownMenu`、`FullscreenHeader`、`FullscreenSidebar`、`FullscreenWave`、`GlowBleed`、`IconButton`、`LauncherCategoryBar`、`LauncherExitCard`、`LauncherListFooter`、`LauncherPage`、`LauncherResultRow`、`LauncherSurface`、`LauncherThumbScheduler`、`LazerLoadingRing`、`LazerNotificationPopup`、`LazerNotificationStack`、`LazerRailSidebar`、`LazerSelectableRow`、`LazerSettingsActionButton`、`LazerSettingsAppearance`、`LazerSettingsBar`、`LazerSettingsChoice`、`LazerSettingsContent`、`LazerSettingsNavItem`、`LazerSettingsNotifications`、`LazerSettingsNub`、`LazerSettingsOverlay`、`LazerSettingsPanel`、`LazerSettingsPasswordField`、`LazerSettingsRow`、`LazerSettingsSection`、`LazerSettingsSections`、`LazerSettingsSidebar`、`LazerSettingsSlider`、`LazerSettingsSwatch`、`LazerSettingsTextField`、`LazerSettingsToggle`、`LazerSplitSurface`、`LazerTheme`、`LeftZone`、`LidPolicyRow`、`MenuItem`、`ModalOverlay`、`ModeSelector`、`MotionTokens`、`MusicControlButton`、`NotificationCenterBridge`、`NotificationCenterContent`、`NotificationCenterOverlay`、`NotificationCenterPanel`、`NotificationCenterSidebar`、`NotificationHost`、`OsuMusicOverlay`、`OsuPasswordField`、`OsuTextCaret`、`OsuTextField`、`OsuTopBarButton`、`OverlayCoordinator`、`OverlayPageBand`、`OverlaySectionTab`、`OverviewBackgroundWindow`、`PopupInputArbitration`、`PowerConfirmOverlay`、`PowerKeyHint`、`PresetSchemePicker`、`RailActionButton`、`RippleGlow`、`ScreenCornerMask`、`ScreenRoundedCorners`、`SegmentedTabBar`、`SettingsDropdownMenu`、`SettingsOverlayBridge`、`SidebarCollapsibleSection`、`SidebarSectionHost`、`StatusZone`、`SystemSidebarAudio`、`SystemSidebarBattery`、`SystemSidebarBluetooth`、`SystemSidebarCalendar`、`SystemSidebarNetwork`、`ThemeSchemePicker`、`TopBar`、`TrailIndicator`、`TwoLayerPopup`、`UptimeReader`、`UserProfile`、`UtilityZone`、`WallpaperBackground`、`WallpaperReveal`、`WaveRevealLayers`、`WaveSurfaceHost`
- .js：`BarSeamArc`、`GlowBleedSvg`、`LauncherSurfaceLogic`、`LazerBarLogic`、`LazerLoadingRingLogic`、`LazerSettingsLogic`、`NotificationCenterLogic`、`OverlayCoordinatorLogic`、`RippleGlowLogic`、`ScreenCornerMask`、`SeamOcclusion`、`StartupRevealLogic`、`WallpaperBootLogic`、`WallpaperMotionLogic`、`WallpaperReveal`、`WallpaperSlotLogic`、`WaveSurfaceLogic`、`textdiff`

### modules/lock

- .qml：`Lock`、`LockActionBar`、`LockActionButton`、`LockBackdrop`、`LockContext`、`LockGrimCapture`、`LockSnapshot`、`LockSurface`、`OsuPasswordDot`、`WallpaperClockLayout`
- .js：`LockActionBarLogic`、`LockController`、`LockLogic`、`LockSurfaceLogic`、`StartupLockLogic`

### services

- .qml：`AnimatedIconSwitch`、`AnimatedTextSwitch`、`AppThemeService`、`BarDebugState`、`BarLayoutService`、`BarPopupService`、`BarSeamState`、`BatteryService`、`BluetoothService`、`BrightnessService`、`CalendarService`、`ClipboardService`、`ClockPlacementService`、`Color`、`ColorSchemeService`、`ColorService`、`DesktopStandby`、`FluidText`、`FontService`、`IslandService`、`LaunchCountService`、`LauncherService`、`LidService`、`LocationService`、`MediaControlService`、`MediaService`、`Motion`、`NativeBridge`、`NeteaseWebLyricsService`、`NetworkService`、`NiriKeybindService`、`NiriService`、`NiriShortcutService`、`NotificationService`、`RipplePulseService`、`SessionService`、`SettingsService`、`SpectrumService`、`SystemMonitorService`、`TextSize`、`Tr`、`TransientMessageService`、`TrayMenuService`、`VolumeService`、`WallpaperService`、`WeatherService`、`WindowHintService`、`WindowHintTriggerService`
- .js：`CapsuleMetrics`、`ColorSchemeLogic`、`FullscreenDetect`、`LauncherLogic`、`NativePreferences`、`SessionServiceLogic`、`SettingsSearchEntries`、`SolarCalc`、`WidgetSettingsRegistry`

### services/barlayout

- .js：`BarLayoutDrag`、`BarLayoutLayoutModel`、`BarLayoutPersistence`、`BarLayoutSections`

### services/battery

- .js：`BatteryLogic`

### services/calendar

- .js：`CalendarLogic`

### services/i18n

- .js：`I18nLogic`、`Strings`

### services/launcher

- .qml：`LauncherSession`
- .js：`LauncherAdapters`、`LauncherCategories`

### services/network

- .js：`NetworkLogic`

### services/nirishortcuts

- .js：`NiriActionLabel`、`NiriKeybindMatch`、`NiriShortcutParser`、`XkbKeycodes`

### services/spectrum

- .qml：`BeatTrackerCpp`

### services/volume

- .js：`VolumeLogic`

### services/weather

- .js：`WeatherLogic`、`WeatherSeams`

## 外部进程与构建边界

以下包含开发工具与隔离夹具，不等于发行依赖。按实际调用链区分随包交付、仅开发、替换与退役。

`Assets/ColorScheme/README.md`、`assets/pam.d/passwd`、`plugin/CMakeLists.txt`、`plugin/src/beattracker.cpp`、`plugin/src/beattracker.hpp`、`scripts/afloat-ipc`、`scripts/afloat-native-session`、`scripts/afloat-session`、`scripts/beat_tracker_bridge.py`、`scripts/build-beat-plugin.sh`、`scripts/check-motion.py`、`scripts/check-shell.sh`、`scripts/check-theme-parity.py`、`scripts/check-theme-tokens.sh`、`scripts/gen_xkb_keycodes.py`、`scripts/isolated-niri-run.sh`、`scripts/isolated-session.sh`、`scripts/native-inventory.py`、`scripts/native-lab/Launcher.qml`、`scripts/native-lab/capture.py`、`scripts/native-lab/compare.py`、`scripts/native-lab/controls-session.sh`、`scripts/native-lab/desktop-session.sh`、`scripts/native-lab/report.py`、`scripts/native-lab/resident.py`、`scripts/native-lab/sample.py`、`scripts/native-lab/virtual.py`、`scripts/netease_web_lyrics_bridge.py`、`scripts/niri_config_dump.py`、`scripts/private-session-bus.xml`、`scripts/semantic_blank_region.py`、`scripts/tampermonkey/netease-web-lyrics.user.js`、`scripts/test-private-niri.sh`、`scripts/theme-parity-dump.qml`、`scripts/theming/apply_app_themes.py`、`scripts/theming/lib/__init__.py`、`scripts/theming/lib/color.py`、`scripts/theming/lib/contrast.py`、`scripts/theming/lib/hct.py`、`scripts/theming/lib/image.py`、`scripts/theming/lib/material.py`、`scripts/theming/lib/palette.py`、`scripts/theming/lib/quantizer.py`、`scripts/theming/lib/renderer.py`、`scripts/theming/lib/scheme.py`、`scripts/theming/lib/theme.py`、`scripts/theming/merge_previews.py`、`scripts/theming/template-processor.py`、`scripts/tray-dbus-fixture.py`、`scripts/tray-fixture-probe.qml`、`scripts/tray-fixture-register-probe.qml`、`scripts/wallpaper_clock_layout.py`、`scripts/window_hint_trigger.py`

另核对 scripts/theming/templates、Assets/ColorScheme、图标目录、预编译着色器和仓库外调用者。
