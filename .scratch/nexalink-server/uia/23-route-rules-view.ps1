# ticket 23 UIA 验收脚本（Windows UI Automation + 预编译 P/Invoke helper 驱动真实 GUI 进程）
# 场景 1：启动服务器 → 消息路由页规则表内容与 routes.json 一致（3 条规则 15 单元格逐项核对，
#         含来源 GROUP: 前缀 / 目标合并 / 通配与具体 ID 名称形式）、禁用行状态列「禁用」、
#         路由模型图文本（来源会话→协议解码→消息分发→单播/组播/广播/本地处理）；
# 场景 2：未启动/停止后提示「启动服务器后加载路由配置」，启动后提示消失、停止后恢复。
# 本片调试落库（防回归）：
# ① 环境：本机 VS 最大化盖住全屏 + 输入被透明覆盖层截获——真实鼠标/AppActivate 前台不可达；
#    SendMessage 直发鼠标点击仅 QListWidget 项有效；键盘 SendMessage（WM_KEYDOWN/UP）有效；
# ② P/Invoke 经 csc 预编译为 NexaLinkUia.dll（Add-Type -Path 加载，规避 PS5.1 运行时编译失败）；
# ③ 焦点链：初始焦点 = 导航列表「总览」；TAB→启动服务器（SPACE 激活）；运行后启动按钮禁用；
# ④ routes.json msgId 必须 0x 前缀，否则启动弹「配置错误」对话框挡一切；
# ⑤ PS 5.1 中文注释须 UTF-8 BOM 保存执行（无 BOM 按 GBK 解析崩溃）；
# ⑥ 规则表 UIA 结构：QTableView → ControlType.Table，单元格 = RawView 下扁平的 DataItem
#    （无 Row 容器，行优先顺序排列）；表头 = Header 元素；ControlView 下表格为空——断言用
#    RawViewWalker 收集 DataItem；Qt UIA 未实现 ForegroundColorProperty——「禁用行标灰」
#    的自动化证据 = 状态列文本「禁用」+ 行位置正确，颜色经代码审查与目检兜底。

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
Add-Type -Path $helperDll  # 预编译 P/Invoke helper（文件头②）

$script:failed = $false
function Assert-True([bool]$cond, [string]$what) {
    if (-not $cond) { Write-Host "FAIL: $what" -ForegroundColor Red; $script:failed = $true }
    else { Write-Host "PASS: $what" -ForegroundColor Green }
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

# 沿 UIA 树向上取顶层窗口元素（无窗口子元素 NativeWindowHandle=0，取窗口句柄用）
function Get-TopLevelWindow($el) {
    $cur = $el
    while ($null -ne $cur -and
           $cur.Current.ControlType -ne [System.Windows.Automation.ControlType]::Window) {
        $cur = [System.Windows.Automation.TreeWalker]::ControlViewWalker.GetParent($cur)
    }
    return $cur
}

# 鼠标点击元素（SendMessage 直发；QListWidget 项有效——文件头①）
function Click-Element($el) {
    $top = Get-TopLevelWindow $el
    if ($null -eq $top) { throw "元素无顶层窗口" }
    $hwnd = [IntPtr]$top.Current.NativeWindowHandle
    $r = $el.Current.BoundingRectangle
    [NexaLinkUia.Native]::SendClick($hwnd, [int]($r.X + $r.Width / 2), [int]($r.Y + $r.Height / 2))
    Start-Sleep -Milliseconds 400
}

# 键盘按键（SendMessage WM_KEYDOWN/UP 直发主窗口——焦点在应用内即可，绕过前台锁定）
function Send-Key([IntPtr]$hwnd, [int]$vk, [bool]$down) {
    [NexaLinkUia.Native]::SendKey($hwnd, $vk, $down)
    Start-Sleep -Milliseconds 300
}
function Tap([IntPtr]$hwnd, [int]$vk) {
    Send-Key $hwnd $vk $true
    Send-Key $hwnd $vk $false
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

# 写配置文件（UTF-8 无 BOM；routes msgId 必须 0x 前缀——文件头④）
# rules：3 条规则——2 条启用（组来源/具体 ID 来源）+ 1 条禁用（enabled=false，目标 ALL）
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
    $routes = '{"groups":["AIR","DISPLAY","SENSOR"],"defaultAction":"drop","rules":[' +
              '{"priority":10,"msgId":"0x1001","src":"AIR","targets":["DISPLAY"]},' +
              '{"priority":20,"msgId":"0x2201","src":"SENSOR","targets":["AIR","ALL"]},' +
              '{"priority":30,"msgId":"0x1002","src":"CONTROL-01","targets":["ALL"],"enabled":false}]}'
    [System.IO.File]::WriteAllText((Join-Path $dir "routes.json"),
        $routes, (New-Object System.Text.UTF8Encoding $false))
    return @{ tcp = $tcp; udp = $udp }
}

# 启动 GUI 并等待主窗口（返回窗口元素 + 句柄）。
# 先清理残留进程（上次运行异常中止未关闭的 GUI 会抢占 FindFirst——Name 相同返回旧窗口，
# 本片调试踩坑：场景断言全部作用在旧窗口导致误判）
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
            return @{ win = $win; hwnd = [IntPtr]$win.Current.NativeWindowHandle }
        }
        Start-Sleep -Milliseconds 300
    }
    throw "GUI 主窗口未出现"
}

# InvokePattern 激活按钮（QPushButton 支持 InvokePattern——probe5 实测 GetSupportedPatterns；
# 比键盘焦点链稳：点击导航项后焦点链不可靠，禁用按钮跳过焦点。
# 注意：pattern 字段须用 InvokePattern.Pattern——AutomationElement::InvokePattern 静态字段
# 不存在（求值 null 抛 "Value cannot be null"，22 脚本同写法的 Invoke 实际未生效、走兜底））
function Invoke-Button($guiCtx, [string]$name) {
    $btn = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Button) $name 5000
    if ($null -eq $btn) { throw "未找到按钮 $name" }
    $invoke = $btn.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
    $invoke.Invoke()
}

# 启动服务器：Invoke 激活启动按钮 → 等待「运行中」（焦点链路径不可靠——见 Invoke-Button 注释）
function Start-Server-Uia($guiCtx) {
    Invoke-Button $guiCtx "启动服务器"
    $pill = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "运行中" 10000
    if ($null -eq $pill) { throw "服务器未进入运行中状态" }
    Write-Host "服务器已启动（运行中）"
}

# 停止服务器：Invoke 激活停止按钮 → 等待「已停止」
function Stop-Server-Uia($guiCtx) {
    Invoke-Button $guiCtx "停止服务器"
    $pill = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "已停止" 10000
    if ($null -eq $pill) { throw "服务器未进入已停止状态" }
    Write-Host "服务器已停止"
}

# 导航到消息路由页（SendMessage 点击列表项——QListWidget 有效）
function Navigate-To-Routes($guiCtx) {
    $nav = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::ListItem) "消息路由"
    if ($null -eq $nav) { throw "未找到导航项消息路由" }
    Click-Element $nav
    $crumb = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "本机 / 通信服务器 / 消息路由" 5000
    if ($null -eq $crumb) { throw "未进入消息路由页" }
}

# 收集规则表全部单元格文本（RawView 扁平 DataItem——文件头⑥；返回按行优先顺序的列表）
function Get-RuleCells($guiCtx) {
    $table = $guiCtx.win.FindFirst([System.Windows.Automation.TreeScope]::Descendants,
        (New-Object System.Windows.Automation.PropertyCondition(
            [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
            [System.Windows.Automation.ControlType]::Table)))
    if ($null -eq $table) { throw "未找到路由规则表" }
    $raw = [System.Windows.Automation.TreeWalker]::RawViewWalker
    $cells = New-Object System.Collections.Generic.List[string]
    $child = $raw.GetFirstChild($table)
    while ($null -ne $child) {
        if ($child.Current.ControlType -eq [System.Windows.Automation.ControlType]::DataItem) {
            $cells.Add($child.Current.Name)
        }
        $child = $raw.GetNextSibling($child)
    }
    return $cells
}

# 关闭 GUI（WindowPattern 字段同样用 WindowPattern.Pattern——AutomationElement::WindowPattern
# 静态字段不存在；Close 优雅关闭失败时 Stop-Process 兜底）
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

# ---- 场景 1：规则表内容与 routes.json 一致 + 禁用行状态 + 路由模型图 ----
Write-Host "===== 场景 1：规则表内容 / 禁用行 / 路由模型图 ====="
try {
$dir = Join-Path $env:TEMP "nexalink-uia-23-view"
if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
Write-Config $dir | Out-Null
$guiCtx = Start-Gui $dir

# 未启动：先导航到路由页 → 提示可见（提示 QLabel 以 accessibleName「路由规则提示」定位——
# Qt UIA Name 取 accessibleName，文本内容见 RoutesPage.cpp kStartHint）
Navigate-To-Routes $guiCtx
$hint = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "路由规则提示" 3000
Assert-True ($null -ne $hint) "未启动时显示提示（路由规则提示）"

Start-Server-Uia $guiCtx
Start-Sleep -Milliseconds 500
# 启动后：提示消失（隐藏控件不在 UIA 树）——表格即数据
$hintGone = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "路由规则提示" 1500
Assert-True ($null -eq $hintGone) "启动后提示隐藏（表格即数据）"

# 规则表：3 行 × 5 列 = 15 单元格（行优先顺序，文件头⑥）
$cells = Get-RuleCells $guiCtx
Assert-True ($cells.Count -eq 15) "规则表单元格数 15（3 行 × 5 列）"
# 行 1：优先级/消息/来源/目标/状态——与 routes.json 第 1 条规则一致
#（消息名称形式 = 内置 ID→名称注册表映射；来源组名 GROUP: 前缀；目标合并显示）
Assert-True ($cells[0] -eq "10") "行1 优先级 10"
Assert-True ($cells[1] -eq "0x1001 PositionUpdate") "行1 消息 0x1001 PositionUpdate（名称形式）"
Assert-True ($cells[2] -eq "GROUP:AIR") "行1 来源 GROUP:AIR（组名前缀）"
Assert-True ($cells[3] -eq "GROUP:DISPLAY") "行1 目标 GROUP:DISPLAY"
Assert-True ($cells[4] -eq "启用") "行1 状态 启用"
# 行 2：目标数组合并显示（组名 + ALL 混写，", " 连接）
Assert-True ($cells[5] -eq "20") "行2 优先级 20"
Assert-True ($cells[6] -eq "0x2201 TrackBatch") "行2 消息 0x2201 TrackBatch"
Assert-True ($cells[7] -eq "GROUP:SENSOR") "行2 来源 GROUP:SENSOR"
Assert-True ($cells[8] -eq "GROUP:AIR, ALL") "行2 目标合并显示 GROUP:AIR, ALL"
Assert-True ($cells[9] -eq "启用") "行2 状态 启用"
# 行 3：禁用规则（enabled=false）——状态「禁用」+ 位置与 routes.json 一致
#（「禁用行标灰」的自动化证据 = 状态文本；颜色经代码审查与目检兜底，文件头⑥）
Assert-True ($cells[10] -eq "30") "行3 优先级 30"
Assert-True ($cells[11] -eq "0x1002 ControlCommand") "行3 消息 0x1002 ControlCommand"
Assert-True ($cells[12] -eq "CONTROL-01") "行3 来源 CONTROL-01（客户端 ID 原样）"
Assert-True ($cells[13] -eq "ALL") "行3 目标 ALL"
Assert-True ($cells[14] -eq "禁用") "行3 状态 禁用（enabled=false）"

# 路由模型图：静态文本组件（来源会话→协议解码→消息分发→单播/组播/广播/本地处理；
# 树形分支行含前导空格——与 kModelLines 常量逐字节一致，UIA Name 精确匹配）
foreach ($modelText in @("来源会话", "协议解码", "消息分发",
                         "  ├─ 单播 → 客户端 ID", "  ├─ 组播 → 分组",
                         "  ├─ 广播 → 全部会话", "  └─ 本地处理 → 业务逻辑")) {
    $t = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) $modelText 3000
    Assert-True ($null -ne $t) "路由模型图文本「$modelText」"
}

# ---- 场景 2：停止服务器 → 规则表清空 + 提示恢复 ----
Write-Host "===== 场景 2：停止后清空与提示恢复 ====="
Stop-Server-Uia $guiCtx
Start-Sleep -Milliseconds 500
$cellsAfter = Get-RuleCells $guiCtx
Assert-True ($cellsAfter.Count -eq 0) "停止后规则表清空（0 单元格）"
$hintBack = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "路由规则提示" 3000
Assert-True ($null -ne $hintBack) "停止后提示恢复（路由规则提示）"
}
finally {
    # 异常也清理 GUI 进程（残留进程会抢占下次运行的窗口查找——本片调试踩坑）
    Close-Gui
}

# ---- 汇总 ----
if ($script:failed) {
    Write-Host "UIA 验收失败" -ForegroundColor Red
    exit 1
}
Write-Host "UIA 验收通过：规则表内容与 routes.json 一致（15 单元格逐项核对）、禁用行状态列可辨识、路由模型图完整、停机提示恢复" -ForegroundColor Green
exit 0
