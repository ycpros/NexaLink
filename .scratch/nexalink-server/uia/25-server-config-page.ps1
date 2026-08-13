# ticket 25 UIA 验收脚本（Windows UI Automation + 预编译 P/Invoke helper 驱动真实 GUI 进程）
# 场景 1：表单字段与 server.json 一一对应（15 字段控件存在）——幻影字段不出现
#         （启用客户端认证/协议版本）；全字段修改 → 保存 →「已保存，重启后生效」+
#         server.json 写回断言（15 字段值 + log 段 level/滚动参数 + .bak 备份）→
#         重启 → 表单显示新配置（引擎加载写回文件——重启生效闭环）；
# 场景 2：即时校验反馈——最大包长填非法值 / 断线阈值小于心跳周期 / 监听地址清空
#         → 行内红字错误 + 保存禁用；修正后错误消失 + 保存恢复可用；
# 场景 3：恢复默认有确认——确认对话框（含说明文本）→「恢复默认」→ server.json 写回
#         内置默认值断言 +「已保存，重启后生效」。
# 本片调试落库（防回归）：
# ① 环境约束同 23/24：SendMessage 直发鼠标/键盘（真实前台不可达）；P/Invoke helper
#    预编译 NexaLinkUia.dll（csc 编译，Add-Type -Path 加载）；
# ② QLineEdit 输入：ValuePattern.SetValue 直达；QSpinBox 同 ValuePattern（UIA 类型是
#    Spinner 非 Edit——Set-Value 按名任意类型查找，24 脚本文件头⑩）；
# ③ QCheckBox 用 TogglePattern（Toggle 切换——Qt provider 支持）；
# ④ 对话框查找统一 Find-Dialog（主窗口 Descendants + Window 类型）——Qt 带 parent 的
#    QDialog/QMessageBox 挂主窗口后代树，24 脚本文件头⑧；
# ⑤ 行内错误标签不设 accessibleName（UIA Name = 动态错误文本，按文本定位）；
# ⑥ 保存状态提示不设 accessibleName——按动态文本直接定位（23/24 先例）；
# ⑦ 窗口出现 ≠ UIA 树就绪：Start-Gui 以「导航」List 出现为树就绪标志；元素查询轮询；
# ⑧ 组合框（日志级别）非 editable——ValuePattern 只读不可 SetValue，本片只断言控件
#    存在与写回后 level 保持（不改级别值）；
# ⑨ 恢复默认确认框按钮显式中文「恢复默认/取消」（QMessageBox 手动构造，24 先例）。

$ErrorActionPreference = "Stop"

# ---- 路径与工具 ----
$root = "D:\Workspace\Personal\NexaLink"
$gui = Join-Path $root "build\windows-ninja-debug\src\gui\nexalink_gui.exe"
$qtBin = "D:\Software\Qt\Qt6.8.3\6.8.3\msvc2022_64\bin"
$env:PATH = "$qtBin;$env:PATH"
$helperDll = Join-Path $env:TEMP "NexaLinkUia.dll"

Add-Type -AssemblyName UIAutomationClient
Add-Type -AssemblyName UIAutomationTypes
Add-Type -AssemblyName System.Windows.Forms
Add-Type -Path $helperDll  # 预编译 P/Invoke helper（文件头①）

$script:failed = $false
function Assert-True([bool]$cond, [string]$what) {
    if (-not $cond) { Write-Host "FAIL: $what" -ForegroundColor Red; $script:failed = $true }
    else { Write-Host "PASS: $what" -ForegroundColor Green }
}

# 模糊查找文本元素（Name 包含子串；QMessageBox 正文为完整句子——24 脚本先例）
function Find-TextContaining($parent, [string]$substr, [int]$timeoutMs = 5000) {
    $cond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
        [System.Windows.Automation.ControlType]::Text)
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $timeoutMs) {
        $texts = $parent.FindAll([System.Windows.Automation.TreeScope]::Descendants, $cond)
        foreach ($t in $texts) {
            if ($t.Current.Name -and $t.Current.Name.Contains($substr)) { return $t }
        }
        Start-Sleep -Milliseconds 200
    }
    return $null
}

# 轮询查找元素（名称+类型；超时返回 $null）
function Find-Element($parent, $ctrlType, $name, [int]$timeoutMs = 10000) {
    $cond = New-Object System.Windows.Automation.PropertyCondition(
        [System.Windows.Automation.AutomationElement]::NameProperty, $name)
    if ($null -ne $ctrlType) {
        $cond = New-Object System.Windows.Automation.AndCondition(
            $cond,
            (New-Object System.Windows.Automation.PropertyCondition(
                [System.Windows.Automation.AutomationElement]::ControlTypeProperty, $ctrlType)))
    }
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $timeoutMs) {
        $el = $parent.FindFirst([System.Windows.Automation.TreeScope]::Descendants, $cond)
        if ($null -ne $el) { return $el }
        Start-Sleep -Milliseconds 200
    }
    return $null
}

# 沿 UIA 树向上取顶层窗口元素
function Get-TopLevelWindow($el) {
    $cur = $el
    while ($null -ne $cur -and
           $cur.Current.ControlType -ne [System.Windows.Automation.ControlType]::Window) {
        $cur = [System.Windows.Automation.TreeWalker]::ControlViewWalker.GetParent($cur)
    }
    return $cur
}

# 鼠标点击元素（SendMessage 直发——文件头①）
function Click-Element($el) {
    $top = Get-TopLevelWindow $el
    if ($null -eq $top) { throw "元素无顶层窗口" }
    $hwnd = [IntPtr]$top.Current.NativeWindowHandle
    $r = $el.Current.BoundingRectangle
    [NexaLinkUia.Native]::SendClick($hwnd, [int]($r.X + $r.Width / 2), [int]($r.Y + $r.Height / 2))
    Start-Sleep -Milliseconds 400
}

# InvokePattern 激活按钮
function Invoke-Button($parent, [string]$name, [int]$timeoutMs = 5000) {
    $btn = Find-Element $parent ([System.Windows.Automation.ControlType]::Button) $name $timeoutMs
    if ($null -eq $btn) { throw "未找到按钮 $name" }
    $invoke = $btn.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
    $invoke.Invoke()
    Start-Sleep -Milliseconds 400
}

# ValuePattern 设置文本（QLineEdit=Edit / QSpinBox=Spinner——按名任意类型查找，文件头②）
function Set-Value($parent, [string]$name, [string]$text) {
    $edit = Find-Element $parent $null $name 3000
    if ($null -eq $edit) { throw "未找到输入框 $name" }
    $vp = $edit.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
    $vp.SetValue($text)
    Start-Sleep -Milliseconds 300
}

# 读取 ValuePattern 当前值（QSpinBox 回读断言用）
function Get-Value($parent, [string]$name, [int]$timeoutMs = 3000) {
    $el = Find-Element $parent $null $name $timeoutMs
    if ($null -eq $el) { return $null }
    $vp = $el.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
    return $vp.Current.Value
}

# TogglePattern 设置开关（QCheckBox；目标状态与当前不一致才切换——幂等，文件头③）
function Set-Toggle($parent, [string]$name, [bool]$on) {
    $el = Find-Element $parent $null $name 3000
    if ($null -eq $el) { throw "未找到开关 $name" }
    $tp = $el.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
    $currentOn = $tp.Current.ToggleState -eq [System.Windows.Automation.ToggleState]::On
    if ($currentOn -ne $on) { $tp.Toggle() }
    Start-Sleep -Milliseconds 300
}

# 空闲端口探测
function Get-FreePort([bool]$tcp) {
    if ($tcp) {
        $listener = New-Object System.Net.Sockets.TcpListener([System.Net.IPAddress]::Loopback, 0)
        $listener.Start()
        $port = $listener.LocalEndpoint.Port
        $listener.Stop()
        return $port
    }
    $udp = New-Object System.Net.Sockets.UdpClient
    $udp.Client.Bind((New-Object System.Net.IPEndPoint([System.Net.IPAddress]::Loopback, 0)))
    $port = ($udp.Client.LocalEndPoint).Port
    $udp.Close()
    return $port
}

# 写配置文件（UTF-8 无 BOM；server.json 全字段含 log 段——与示例文件同形）
function Write-Config($dir) {
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $tcp = Get-FreePort $true; $udp = Get-FreePort $false
    $server = @{
        listenAddr = "127.0.0.1"; tcpPort = $tcp; udpPort = $udp
        workerThreads = 0; maxConnections = 64
        heartbeatIntervalSec = 3; heartbeatTimeoutSec = 30
        maxPacketBytes = 8388608; crcFailureKick = $false
        parseFailureKickThreshold = 10; messageLineRateLimit = 100
        recordMessagePayload = $false
        log = @{ level = "info"; fileMaxSizeMB = 128; fileMaxCount = 30 }
    } | ConvertTo-Json -Compress
    [System.IO.File]::WriteAllText((Join-Path $dir "server.json"),
        $server, (New-Object System.Text.UTF8Encoding $false))
    $routes = '{"groups":["AIR","DISPLAY","SENSOR"],"defaultAction":"drop","rules":[]}'
    [System.IO.File]::WriteAllText((Join-Path $dir "routes.json"),
        $routes, (New-Object System.Text.UTF8Encoding $false))
    return @{ tcp = $tcp; udp = $udp }
}

# 启动 GUI 并等待主窗口 + UIA 树就绪（「导航」List 出现——24 脚本文件头⑦）
function Start-Gui($configDir) {
    Get-Process nexalink_gui -ErrorAction SilentlyContinue | Stop-Process -Force
    Start-Sleep -Milliseconds 500
    Start-Process -FilePath $gui -ArgumentList @("--config-dir", $configDir) | Out-Null
    $rootEl = [System.Windows.Automation.AutomationElement]::RootElement
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt 20000) {
        $win = $rootEl.FindFirst([System.Windows.Automation.TreeScope]::Children,
            (New-Object System.Windows.Automation.PropertyCondition(
                [System.Windows.Automation.AutomationElement]::NameProperty, "NexaLink 管理控制台")))
        if ($null -ne $win) {
            $ready = Find-Element $win ([System.Windows.Automation.ControlType]::List) "导航" 15000
            if ($null -ne $ready) {
                return @{ win = $win; hwnd = [IntPtr]$win.Current.NativeWindowHandle }
            }
        }
        Start-Sleep -Milliseconds 300
    }
    throw "GUI 主窗口未出现"
}

# 启动服务器（Invoke 激活「启动服务器」→ 等待「运行中」）
function Start-Server-Uia($guiCtx) {
    Invoke-Button $guiCtx.win "启动服务器"
    $pill = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "运行中" 10000
    if ($null -eq $pill) { throw "服务器未进入运行中状态" }
    Write-Host "服务器已启动（运行中）"
}

# 停止服务器（Invoke 激活「停止服务器」→ 等待「已停止」）
function Stop-Server-Uia($guiCtx) {
    Invoke-Button $guiCtx.win "停止服务器"
    $pill = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "已停止" 10000
    if ($null -eq $pill) { throw "服务器未进入已停止状态" }
    Write-Host "服务器已停止"
}

# 导航到服务器配置页（点击导航项 → 面包屑确认）
function Navigate-To-Config($guiCtx) {
    $nav = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::ListItem) "服务器配置"
    if ($null -eq $nav) { throw "未找到导航项服务器配置" }
    Click-Element $nav
    $crumb = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "本机 / 通信服务器 / 服务器配置" 5000
    if ($null -eq $crumb) { throw "未进入服务器配置页" }
}

# 查找对话框（Qt QDialog/QMessageBox 挂主窗口 Descendants——24 脚本文件头④/⑧）
function Find-Dialog($guiCtx, [string]$name, [int]$timeoutMs = 5000) {
    return Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Window) $name $timeoutMs
}

# 关闭 GUI（WindowPattern.Close 优雅关闭失败时 Stop-Process 兜底）
function Close-Gui {
    $rootEl = [System.Windows.Automation.AutomationElement]::RootElement
    $win = $rootEl.FindFirst([System.Windows.Automation.TreeScope]::Children,
        (New-Object System.Windows.Automation.PropertyCondition(
            [System.Windows.Automation.AutomationElement]::NameProperty, "NexaLink 管理控制台")))
    if ($null -ne $win) {
        try {
            $wp = $win.GetCurrentPattern([System.Windows.Automation.WindowPattern]::Pattern)
            $wp.Close()
            Start-Sleep -Seconds 2
        } catch { }
    }
    Get-Process nexalink_gui -ErrorAction SilentlyContinue | Stop-Process -Force
}

# ---- 场景 1：表单字段一一对应 / 幻影字段不出现 / 全字段修改保存 / 重启生效 ----
Write-Host "===== 场景 1：表单字段对应 / 幻影字段不出现 / 修改保存 / 重启生效 ====="
try {
$dir = Join-Path $env:TEMP "nexalink-uia-25-config"
if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
$ports = Write-Config $dir
$guiCtx = Start-Gui $dir
Navigate-To-Config $guiCtx
Start-Server-Uia $guiCtx
Start-Sleep -Milliseconds 500

# 15 个字段控件逐一存在（表单字段与 server.json 一一对应——ticket 25 验收）
$fieldNames = @("监听地址输入", "TCP端口输入", "UDP端口输入", "最大连接数输入", "工作线程输入",
    "心跳周期输入", "断线阈值输入", "最大包长输入", "CRC失败断开开关", "解析失败阈值输入",
    "消息行限速输入", "报文记录开关", "日志级别选择", "日志文件大小输入", "日志文件份数输入")
foreach ($name in $fieldNames) {
    $el = Find-Element $guiCtx.win $null $name 3000
    Assert-True ($null -ne $el) "字段控件存在：$name"
}

# 幻影字段不出现（Q8 定案：只展示真实字段——认证开关/协议版本不出现，ticket 25 验收）
$ghost1 = Find-TextContaining $guiCtx.win "启用客户端认证" 1500
$ghost2 = Find-TextContaining $guiCtx.win "协议版本" 1500
Assert-True ($null -eq $ghost1) "幻影字段不出现：启用客户端认证"
Assert-True ($null -eq $ghost2) "幻影字段不出现：协议版本"

# 全字段修改（QSpinBox ValuePattern / QLineEdit SetValue / QCheckBox Toggle；日志级别
# 非 editable 组合框不可 SetValue——保持 info，写回断言 level 不变，文件头⑧）
Set-Value $guiCtx.win "监听地址输入" "127.0.0.1"
Set-Value $guiCtx.win "TCP端口输入" "9200"
Set-Value $guiCtx.win "UDP端口输入" "9201"
Set-Value $guiCtx.win "最大连接数输入" "128"
Set-Value $guiCtx.win "工作线程输入" "4"
Set-Value $guiCtx.win "心跳周期输入" "5"
Set-Value $guiCtx.win "断线阈值输入" "20"
Set-Value $guiCtx.win "最大包长输入" "1048576"
Set-Toggle $guiCtx.win "CRC失败断开开关" $true
Set-Value $guiCtx.win "解析失败阈值输入" "5"
Set-Value $guiCtx.win "消息行限速输入" "50"
Set-Toggle $guiCtx.win "报文记录开关" $true
Set-Value $guiCtx.win "日志文件大小输入" "64"
Set-Value $guiCtx.win "日志文件份数输入" "10"

# 未保存的更改提示 + 保存按钮使能（编辑 → dirty）
$dirtyHint = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "● 未保存的更改" 3000
Assert-True ($null -ne $dirtyHint) "未保存的更改提示出现"
$saveBtn = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Button) "保存" 3000
Assert-True ($saveBtn.Current.IsEnabled) "保存按钮随未保存更改使能"

# 保存 →「已保存，重启后生效」+ server.json 写回断言（15 字段 + log 段 + .bak）
Invoke-Button $guiCtx.win "保存"
$savedHint = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "已保存，重启后生效" 3000
Assert-True ($null -ne $savedHint) "保存成功提示「已保存，重启后生效」"
$serverText = [System.IO.File]::ReadAllText((Join-Path $dir "server.json"))
$fieldAssertions = @(
    @{ pat = '"listenAddr": "127.0.0.1"'; what = "listenAddr 写回" },
    @{ pat = '"tcpPort": 9200'; what = "tcpPort 写回" },
    @{ pat = '"udpPort": 9201'; what = "udpPort 写回" },
    @{ pat = '"workerThreads": 4'; what = "workerThreads 写回" },
    @{ pat = '"maxConnections": 128'; what = "maxConnections 写回" },
    @{ pat = '"heartbeatIntervalSec": 5'; what = "heartbeatIntervalSec 写回" },
    @{ pat = '"heartbeatTimeoutSec": 20'; what = "heartbeatTimeoutSec 写回" },
    @{ pat = '"maxPacketBytes": 1048576'; what = "maxPacketBytes 写回" },
    @{ pat = '"crcFailureKick": true'; what = "crcFailureKick 写回 true" },
    @{ pat = '"parseFailureKickThreshold": 5'; what = "parseFailureKickThreshold 写回" },
    @{ pat = '"messageLineRateLimit": 50'; what = "messageLineRateLimit 写回" },
    @{ pat = '"recordMessagePayload": true'; what = "recordMessagePayload 写回 true" },
    @{ pat = '"level": "info"'; what = "log.level 写回（未改保持 info）" },
    @{ pat = '"fileMaxSizeMB": 64'; what = "log.fileMaxSizeMB 写回" },
    @{ pat = '"fileMaxCount": 10'; what = "log.fileMaxCount 写回" }
)
foreach ($fa in $fieldAssertions) {
    Assert-True ($serverText.Contains($fa.pat)) ($fa.what)
}
Assert-True (Test-Path (Join-Path $dir "server.json.bak")) ".bak 备份生成"
Assert-True (-not $saveBtn.Current.IsEnabled) "保存后保存按钮禁用（无未保存更改）"

# 重启（停止 → 启动）→ 表单显示写回值（引擎加载新配置——重启生效闭环；onServerStarted 重新加载）
Stop-Server-Uia $guiCtx
Start-Server-Uia $guiCtx
Start-Sleep -Milliseconds 500
Assert-True ((Get-Value $guiCtx.win "TCP端口输入") -eq "9200") "重启后表单 TCP 端口显示 9200"
# 带单位后缀的 QSpinBox（「 秒」）：ValuePattern 返回值含后缀——按含单位完整值断言
Assert-True ((Get-Value $guiCtx.win "心跳周期输入") -eq "5 秒") "重启后表单心跳周期显示 5 秒"

# ---- 场景 2：即时校验反馈 ----
Write-Host "===== 场景 2：即时校验反馈 ====="
# 最大包长填非法值（非整数）→ 行内错误 + 保存禁用
Set-Value $guiCtx.win "最大包长输入" "abc"
$err1 = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "取值范围错误：应在 18–4294967295 之间" 3000
Assert-True ($null -ne $err1) "最大包长非法值行内错误出现（即时校验）"
Assert-True (-not $saveBtn.Current.IsEnabled) "非法值保存禁用"
# 断线阈值小于心跳周期（5）→ 跨字段错误 + 保存禁用
Set-Value $guiCtx.win "断线阈值输入" "2"
$err2 = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "取值范围错误：不能小于心跳周期" 3000
Assert-True ($null -ne $err2) "断线阈值小于心跳周期行内错误出现（跨字段校验）"
Assert-True (-not $saveBtn.Current.IsEnabled) "跨字段非法保存禁用"
# 监听地址清空 → 错误 + 保存禁用
Set-Value $guiCtx.win "监听地址输入" ""
$err3 = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "取值范围错误：不能为空" 3000
Assert-True ($null -ne $err3) "监听地址清空行内错误出现"
Assert-True (-not $saveBtn.Current.IsEnabled) "监听地址空保存禁用"
# 全部修正 → 错误消失 + 保存恢复可用（即时校验随输入变化重算）
Set-Value $guiCtx.win "最大包长输入" "2097152"
Set-Value $guiCtx.win "断线阈值输入" "30"
Set-Value $guiCtx.win "监听地址输入" "127.0.0.1"
$err1b = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "取值范围错误：应在 18–4294967295 之间" 1500
$err2b = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "取值范围错误：不能小于心跳周期" 1500
$err3b = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "取值范围错误：不能为空" 1500
Assert-True ($null -eq $err1b) "修正后最大包长错误消失"
Assert-True ($null -eq $err2b) "修正后断线阈值错误消失"
Assert-True ($null -eq $err3b) "修正后监听地址错误消失"
Assert-True ($saveBtn.Current.IsEnabled) "修正后保存恢复可用"

# ---- 场景 3：恢复默认有确认 + 写回内置默认值 ----
Write-Host "===== 场景 3：恢复默认（确认 + 写回内置默认值） ====="
Invoke-Button $guiCtx.win "恢复默认"
$confirm = Find-Dialog $guiCtx "恢复默认"
Assert-True ($null -ne $confirm) "恢复默认确认对话框出现"
$confirmText = Find-TextContaining $confirm "确定恢复默认配置吗" 3000
Assert-True ($null -ne $confirmText) "确认对话框含说明文本（确定恢复默认配置吗…）"
# 确认按钮「恢复默认」（QMessageBox 手动构造中文按钮——文件头⑨）
Invoke-Button $confirm "恢复默认"
$savedHint2 = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "已保存，重启后生效" 3000
Assert-True ($null -ne $savedHint2) "恢复默认后「已保存，重启后生效」提示"
# server.json 写回内置默认值断言（恢复默认 = 内置默认值，ticket 25 验收）
$serverText2 = [System.IO.File]::ReadAllText((Join-Path $dir "server.json"))
$defaultAssertions = @(
    @{ pat = '"tcpPort": 9000'; what = "恢复默认 tcpPort 9000" },
    @{ pat = '"udpPort": 9001'; what = "恢复默认 udpPort 9001" },
    @{ pat = '"workerThreads": 0'; what = "恢复默认 workerThreads 0" },
    @{ pat = '"maxConnections": 2048'; what = "恢复默认 maxConnections 2048" },
    @{ pat = '"heartbeatIntervalSec": 3'; what = "恢复默认 heartbeatIntervalSec 3" },
    @{ pat = '"heartbeatTimeoutSec": 10'; what = "恢复默认 heartbeatTimeoutSec 10" },
    @{ pat = '"maxPacketBytes": 8388608'; what = "恢复默认 maxPacketBytes 8388608" },
    @{ pat = '"crcFailureKick": false'; what = "恢复默认 crcFailureKick false" },
    @{ pat = '"recordMessagePayload": false'; what = "恢复默认 recordMessagePayload false" },
    @{ pat = '"level": "info"'; what = "恢复默认 log.level info" },
    @{ pat = '"fileMaxSizeMB": 128'; what = "恢复默认 log.fileMaxSizeMB 128" },
    @{ pat = '"fileMaxCount": 30'; what = "恢复默认 log.fileMaxCount 30" }
)
foreach ($da in $defaultAssertions) {
    Assert-True ($serverText2.Contains($da.pat)) ($da.what)
}
# 表单刷新为默认值（恢复默认后重新加载——TCP 端口输入回到 9000）
Assert-True ((Get-Value $guiCtx.win "TCP端口输入") -eq "9000") "恢复默认后表单 TCP 端口显示 9000"
}
finally {
    # 异常也清理 GUI 进程（残留进程会抢占下次运行的窗口查找——23 脚本踩坑）
    Close-Gui
}

# ---- 汇总 ----
if ($script:failed) {
    Write-Host "UIA 验收失败" -ForegroundColor Red
    exit 1
}
Write-Host "UIA 验收通过：15 字段与 server.json 一一对应（log 段含级别与滚动参数）、幻影字段不出现、全字段修改保存后写回（.bak 备份）+ 重启生效闭环、即时校验三例（非法整数/跨字段/空地址）行内错误 + 保存禁用、恢复默认有确认并写回内置默认值" -ForegroundColor Green
exit 0
