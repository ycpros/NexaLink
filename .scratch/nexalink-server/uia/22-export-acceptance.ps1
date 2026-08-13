# ticket 22 UIA 验收脚本（Windows UI Automation + 预编译 P/Invoke helper 驱动真实 GUI 进程）
# 场景 1：开启记录（recordMessagePayload=true）→ tx_cli 发消息 → 监控页导出 CSV/hex，
#         文件内容与报文记录缓冲一致（行数/方向/会话/消息名/长度/完整帧 hex 逐项核对）
# 场景 2：未开启记录（recordMessagePayload=false）→ 导出为空 + 界面提示「报文记录未开启」
# 本片调试落库（首跑 + 2026-08-13 补测修正，防回归）：
# ① 环境：本机 VS 最大化盖住全屏 + 输入被透明覆盖层截获——真实鼠标/AppActivate 前台不可达；
#    SendMessage 直发鼠标点击仅 QListWidget 项有效（QPushButton 全部无效）；
#    SendMessage 键盘（WM_KEYDOWN/UP）有效（TAB 移焦点 + SPACE 激活，QPushButton 键盘可激活）；
# ② P/Invoke 经 csc 预编译为 NexaLinkUia.dll（Add-Type -Path 加载——PS 5.1 运行时 Add-Type
#    编译 C# 在本机间歇 BadImageFormat 失败，预编译彻底规避）；
# ③ 焦点链（关键）：初始焦点 = 导航列表「总览」；TAB→启动服务器（SPACE 激活）；
#    服务器运行后启动按钮禁用（TAB 链缩短 1 位）；监控页 TAB 链：
#    停止服务器→消息ID过滤→客户端ID过滤→方向过滤→暂停滚动→清空→导出（7 位）；
#    导航用 SendMessage 鼠标点击列表项（QListWidget 有效，键盘 SHIFT+TAB 无修饰键不可靠）；
# ④ routes.json 规则 msgId 必须 0x 前缀（"0x1001"），否则启动弹「配置错误」对话框挡一切；
# ⑤ PS 5.1 中文注释须 UTF-8 BOM 保存执行（无 BOM 按 GBK 解析崩溃）；
# ⑥ 2026-08-13 补测（环境恢复后续跑）：Start-Gui 加残留进程清理（首跑异常退出残留旧窗口
#    占旧端口 + UIA FindFirst 拿到旧窗口 → tx_cli connect failed -10061 根因）；
#    勾选框对话框须从主窗口后代找（Qt QDialog 挂主窗口 Descendants——ticket 24 文件头⑧）；
#    保存对话框驱动定案：Win11 XAML 原生对话框本机五路输入全灭（InvokePattern 抛异常 /
#    ENTER / SPACE / 真实鼠标 SetCursorPos+mouse_event / SendMessage 直发——焦点确认在
#    「保存(S)」按钮上仍全部无效，Windows 输入隔离所致）→ GUI 侧改 DontUseNativeDialog
#    （Qt 非原生对话框：标准 Qt 控件全可控，ValuePattern 设文件名 + Invoke 点保存——
#    ticket 25 同款通路；暗色主题视觉更一致）；对话框查找统一从主窗口后代。

$ErrorActionPreference = "Stop"

# ---- 路径与工具 ----
$root = "D:\Workspace\Personal\NexaLink"
$gui = Join-Path $root "build\windows-ninja-debug\src\gui\nexalink_gui.exe"
$txCli = Join-Path $root "build\windows-ninja-debug\tools\tx_cli\tx_cli.exe"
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

# 鼠标点击元素（SendMessage 直发；QListWidget 项有效——QPushButton 无效，按钮用键盘路径）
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
function Write-Config($dir, [bool]$recordPayload) {
    New-Item -ItemType Directory -Force -Path $dir | Out-Null
    $tcp = Get-FreePort $true; $udp = Get-FreePort $false
    $server = @{
        listenAddr = "127.0.0.1"; tcpPort = $tcp; udpPort = $udp
        workerThreads = 0; maxConnections = 64
        heartbeatIntervalSec = 3; heartbeatTimeoutSec = 30
        maxPacketBytes = 8388608; crcFailureKick = $false
        parseFailureKickThreshold = 10; messageLineRateLimit = 100
        recordMessagePayload = $recordPayload
        log = @{ level = "info"; fileMaxSizeMB = 128; fileMaxCount = 30 }
    } | ConvertTo-Json -Compress
    [System.IO.File]::WriteAllText((Join-Path $dir "server.json"),
        $server, (New-Object System.Text.UTF8Encoding $false))
    $routes = '{"groups":["SIM","RADAR","DISPLAY"],"defaultAction":"drop",' +
              '"rules":[{"priority":10,"msgId":"0x1001","src":"*","targets":["ALL"]}]}'
    [System.IO.File]::WriteAllText((Join-Path $dir "routes.json"),
        $routes, (New-Object System.Text.UTF8Encoding $false))
    return @{ tcp = $tcp; udp = $udp }
}

# 启动 GUI 并等待主窗口（返回窗口元素 + 句柄）。
# 先清理残留 GUI 进程（本片补测修正：异常退出残留的旧窗口占旧端口 + UIA FindFirst 拿到旧
# 窗口——tx_cli 连新端口被拒「流量已驱动但 connect failed -10061」根因；25 脚本同款清理）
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

# 启动服务器：TAB（焦点启动按钮）→ SPACE 激活 → 等待「运行中」（文件头③焦点链）
function Start-Server-Uia($guiCtx) {
    Tap $guiCtx.hwnd 0x09  # VK_TAB
    Tap $guiCtx.hwnd 0x20  # VK_SPACE
    $pill = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "运行中" 10000
    if ($null -eq $pill) { throw "服务器未进入运行中状态" }
    Write-Host "服务器已启动（运行中）"
}

# 导航到消息监控（SendMessage 点击列表项——QListWidget 有效）并验证面包屑
function Navigate-To-Monitor($guiCtx) {
    $nav = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::ListItem) "消息监控"
    if ($null -eq $nav) { throw "未找到导航项消息监控" }
    Click-Element $nav
    $crumb = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "本机 / 通信服务器 / 消息监控" 5000
    if ($null -eq $crumb) { throw "未进入消息监控页" }
}

# tx_cli 驱动流量（MON-B 保活 + MON-A 3 条业务消息）
function Drive-Traffic($port) {
    $b = Start-Process -FilePath $txCli -ArgumentList @("--tcp", "127.0.0.1:$port",
        "--register", "MON-B", "SIM", "1", "--heartbeat", "8") -PassThru
    Start-Sleep -Seconds 2
    & $txCli --tcp "127.0.0.1:$port" --register MON-A SIM 0 `
        --send 0x1001 010203040506 --send 0x1002 112233445566 --send 0x1001 AABBCCDDEEFF | Out-Null
    if ($LASTEXITCODE -ne 0) { throw "tx_cli MON-A 失败（退出码 $LASTEXITCODE）" }
    Start-Sleep -Milliseconds 1500
    Stop-Process -Id $b.Id -Force -ErrorAction SilentlyContinue
    Write-Host "流量已驱动（MON-A 3 条 + MON-B 保活）"
}

# 保存对话框填路径 + 点保存。Qt 非原生对话框（GUI 侧 DontUseNativeDialog——Win11 XAML
# 保存对话框本机五路输入全灭不可驱动，ticket 22 补测调试定案）：带 parent QDialog 挂主窗口
# Descendants（ticket 24 文件头⑧同款）；Qt 控件全可控（ValuePattern 设文件名 + Invoke 点保存）
function Fill-SaveDialog($guiCtx, $csvPath) {
    $dlg = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Window) "导出报文记录 CSV" 10000
    if ($null -eq $dlg) { throw "保存对话框未出现" }
    # 文件名编辑框（Qt QFileDialog：路径栏可编辑 combo + 文件名 QLineEdit——UIA 树里均为
    # Edit；按名模糊匹配「文件」定位文件名框，兜底最后一个 Edit（路径栏在前文件名在后））
    $edit = $null
    $edits = $dlg.FindAll([System.Windows.Automation.TreeScope]::Descendants,
        (New-Object System.Windows.Automation.PropertyCondition(
            [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
            [System.Windows.Automation.ControlType]::Edit)))
    foreach ($e in $edits) {
        Write-Host ("  [diag] Edit: Name=[$($e.Current.Name)] AutomationId=[$($e.Current.AutomationId)]")
        if ($e.Current.Name -like "*文件*") { $edit = $e; break }
    }
    if ($null -eq $edit -and $edits.Count -gt 0) { $edit = $edits[$edits.Count - 1] }  # 兜底末位
    if ($null -eq $edit) { throw "保存对话框未找到文件名编辑框" }
    # 文件名设置：原生编辑框真实句柄 → SetWindowText 直写（跨前台/Pattern 限制最可靠）；
    # 文件名设置：ValuePattern 优先（Qt QLineEdit 支持，ticket 24/25 实测；SetWindowText
    # 对 Qt 编辑控件无效——不设文本层，直接走 UIA 值通道）；SetWindowText 兜底（Qt 控件
    # 经 WM_SETTEXT 直写文本层对部分控件有效）
    $set = $false
    try {
        $vp = $edit.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
        $vp.SetValue($csvPath)
        Start-Sleep -Milliseconds 400
        $set = ($vp.Current.Value -eq $csvPath)
    } catch {
        Write-Host ("  [diag] ValuePattern 异常: " + $_.Exception.Message)
    }
    if (-not $set) {
        $editHwnd = [IntPtr]$edit.Current.NativeWindowHandle
        if ($editHwnd -ne [IntPtr]::Zero) {
            [NexaLinkUia.Native]::SetWindowText($editHwnd, $csvPath)
            Start-Sleep -Milliseconds 300
            try {
                $vp2 = $edit.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
                $set = ($vp2.Current.Value -eq $csvPath)
            } catch { }
        }
    }
    if (-not $set) { throw "保存对话框文件名设置失败（ValuePattern 与 SetWindowText 均不可用）" }
    # 保存按钮（Qt 对话框未加载 qm 时标准按钮为英文 Save——「保存(&S)」备选兼容中文环境）
    $saveBtn = $null
    foreach ($name in @("Save", "保存", "保存(&S)")) {
        $saveBtn = Find-Element $dlg ([System.Windows.Automation.ControlType]::Button) $name 2000
        if ($null -ne $saveBtn) { break }
    }
    if ($null -eq $saveBtn) { throw "保存对话框未找到保存按钮" }
    # Qt 按钮支持 InvokePattern（ticket 25 UIA 实测）——优先；SendMessage 直发兜底
    $invoked = $false
    try {
        $invoke = $saveBtn.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
        $invoke.Invoke()
        $invoked = $true
    } catch { }
    if (-not $invoked) {
        $btnHwnd = [IntPtr]$saveBtn.Current.NativeWindowHandle
        if ($btnHwnd -eq [IntPtr]::Zero) { throw "保存按钮无句柄且无 InvokePattern" }
        $br = $saveBtn.Current.BoundingRectangle
        [NexaLinkUia.Native]::SendClick($btnHwnd, [int]($br.X + $br.Width / 2), [int]($br.Y + $br.Height / 2))
    }
    Start-Sleep -Milliseconds 800
    # 对话框仍开 → 诊断提示（Qt 对话框应已被 Invoke 关闭——仍开则抛错暴露）
    $stillOpen = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Window) "导出报文记录 CSV" 1000
    if ($null -ne $stillOpen) {
        throw "保存对话框未关闭（Qt 非原生对话框 Invoke 无效——需排查）"
    }
}

# 导出流程：TAB×7（导出按钮，焦点链文件头③——实测有效）→ SPACE → 保存对话框填路径 →
# 勾选框对话框（回车=默认 OK）。注：逐 TAB 焦点验证曾试（FocusedElement 环境不可靠弃用）
function Export-Via-Uia($guiCtx, $csvPath) {
    for ($i = 0; $i -lt 7; $i++) { Tap $guiCtx.hwnd 0x09 }
    Tap $guiCtx.hwnd 0x20
    Fill-SaveDialog $guiCtx $csvPath
    # 勾选框对话框（「含完整报文 hex」缺省勾选）：Qt QDialog 带 parent（MonitorPage::requestHexExport
    # ——dialog(this)）→ UIA 树挂主窗口 Descendants 而非顶层 Children（ticket 24 文件头⑧同款）——
    # 必须从 guiCtx.win 后代查找（首跑从 RootElement 找不到 FAIL，本片补测修正）
    $checkDlg = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Window) "导出" 10000
    if ($null -eq $checkDlg) { throw "勾选框对话框未出现" }
    $hexCheck = Find-Element $checkDlg ([System.Windows.Automation.ControlType]::CheckBox) "含完整报文 hex" 3000
    if ($null -eq $hexCheck) { throw "未找到勾选框含完整报文 hex" }
    # 缺省选中断言：TogglePattern 显式读取（Qt provider 的 Current.ToggleState 属性不可靠
    # 恒 Off——本片补测踩坑；TogglePattern.Pattern 通路有效，ticket 25 Set-Toggle 同款；
    # 轮询防惰性注册假阴性）
    $hexOn = $false
    $swToggle = [System.Diagnostics.Stopwatch]::StartNew()
    while ($swToggle.ElapsedMilliseconds -lt 5000) {
        try {
            $tp = $hexCheck.GetCurrentPattern([System.Windows.Automation.TogglePattern]::Pattern)
            if ($tp.Current.ToggleState -eq [System.Windows.Automation.ToggleState]::On) {
                $hexOn = $true
                break
            }
        } catch { }
        Start-Sleep -Milliseconds 200
    }
    Assert-True $hexOn "hex 勾选框缺省选中"
    $dlgHwnd = [IntPtr]$checkDlg.Current.NativeWindowHandle
    [NexaLinkUia.Native]::Activate($dlgHwnd) | Out-Null
    Start-Sleep -Milliseconds 300
    [System.Windows.Forms.SendKeys]::SendWait("{ENTER}")
    # 等待 CSV 写出。hex 路径与 GUI 写盘同源（QFileInfo::completeBaseName——无尾点；
    # .NET ChangeExtension(path, null) 返回带尾点「export.」→ 改用 GetFileNameWithoutExtension，
    # 本片补测踩坑：脚本按 export._hex.txt 找而 GUI 写 export_hex.txt）
    $hexPath = [System.IO.Path]::GetFileNameWithoutExtension($csvPath) + "_hex.txt"
    $hexPath = Join-Path ([System.IO.Path]::GetDirectoryName($csvPath)) $hexPath
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt 10000 -and (-not (Test-Path $csvPath))) {
        Start-Sleep -Milliseconds 200
    }
    if (-not (Test-Path $csvPath)) { throw "CSV 文件未写出: $csvPath" }
    return $hexPath
}

# 关闭 GUI
function Close-Gui {
    $rootEl = [System.Windows.Automation.AutomationElement]::RootElement
    $win = $rootEl.FindFirst([System.Windows.Automation.TreeScope]::Children,
        (New-Object System.Windows.Automation.PropertyCondition(
            [System.Windows.Automation.AutomationElement]::NameProperty, "NexaLink 管理控制台")))
    if ($null -ne $win) {
        $win.GetCurrentPattern([System.Windows.Automation.WindowPattern]::Pattern).Close()
        Start-Sleep -Seconds 2
    }
    Get-Process nexalink_gui -ErrorAction SilentlyContinue | Stop-Process -Force
}

# ---- 场景 1：开启记录 → 导出 CSV/hex 与缓冲一致 ----
Write-Host "===== 场景 1：开启记录导出（缓冲 5 条 = 3 RX + 2 TX） ====="
$dir1 = Join-Path $env:TEMP "nexalink-uia-22-rec-on"
if (Test-Path $dir1) { Remove-Item -Recurse -Force $dir1 }
$ports = Write-Config $dir1 $true
$guiCtx1 = Start-Gui $dir1
Start-Server-Uia $guiCtx1
Navigate-To-Monitor $guiCtx1
Drive-Traffic $ports.tcp
$csv1 = Join-Path $env:TEMP "nexalink-uia-22-rec-on\export.csv"
$hex1 = Export-Via-Uia $guiCtx1 $csv1

# 核对 CSV（UTF-8 BOM + 表头 + 5 行；方向/会话/消息名/长度按内容计数——RX/TX 跨 poller 交错无序）
$bytes = [System.IO.File]::ReadAllBytes($csv1)
Assert-True ($bytes.Length -gt 3 -and $bytes[0] -eq 0xEF -and $bytes[1] -eq 0xBB -and $bytes[2] -eq 0xBF) "CSV UTF-8 BOM"
$lines = [System.IO.File]::ReadAllLines($csv1, [System.Text.Encoding]::UTF8)
Assert-True ($lines.Count -eq 6) "CSV 行数（表头 + 5 条记录）"
Assert-True ($lines[0] -eq "时间,方向,会话,消息名,长度") "CSV 表头"
$rx1001 = 0; $rx1002 = 0; $tx1001 = 0
foreach ($line in $lines[1..($lines.Count - 1)]) {
    $cols = $line -split ","
    if ($cols.Count -ne 5) { continue }
    $timeOk = $cols[0] -match "^\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3}$"
    Assert-True $timeOk "CSV 时间列格式（$($cols[0])）"
    if ($cols[1] -eq "RX" -and $cols[2] -eq "MON-A" -and $cols[3] -eq "0x1001 PositionUpdate" -and $cols[4] -eq "6") { $rx1001++ }
    elseif ($cols[1] -eq "RX" -and $cols[2] -eq "MON-A" -and $cols[3] -eq "0x1002 ControlCommand" -and $cols[4] -eq "6") { $rx1002++ }
    elseif ($cols[1] -eq "TX" -and $cols[2] -eq "MON-B" -and $cols[3] -eq "0x1001 PositionUpdate" -and $cols[4] -eq "6") { $tx1001++ }
}
Assert-True ($rx1001 -eq 2) "CSV RX 0x1001 计数（2）"
Assert-True ($rx1002 -eq 1) "CSV RX 0x1002 计数（1）"
Assert-True ($tx1001 -eq 2) "CSV TX 0x1001 计数（2）"

# 核对 hex 原文（5 行 48 字符 = 24B 完整帧；载荷计数：010203040506 ×2、112233445566 ×1、AABBCCDDEEFF ×2）
# 行结构 = 帧头 28 hex（AA55 01 00 + MsgId + Seq + Len）+ 载荷 12 hex + CRC 8 hex（行尾——
# 载荷计数断言匹配帧头+载荷前 40 字符，不能锚定行尾（行尾是 CRC），本片补测踩坑）
$hexLines = [System.IO.File]::ReadAllLines($hex1, [System.Text.Encoding]::UTF8)
Assert-True ($hexLines.Count -eq 5) "hex 行数（5 条记录）"
$p1 = 0; $p2 = 0; $p3 = 0
foreach ($line in $hexLines) {
    Assert-True ($line.Length -eq 48) "hex 行长度 48（24B 完整帧）"
    Assert-True ($line -match "^AA550100(1001|1002)[0-9A-F]{8}00000006") "hex 帧头前缀（Magic/Ver/Flags/MsgId/Seq/Len）"
    if ($line -match "^AA5501001001[0-9A-F]{8}00000006010203040506") { $p1++ }
    elseif ($line -match "^AA5501001002[0-9A-F]{8}00000006112233445566") { $p2++ }
    elseif ($line -match "^AA5501001001[0-9A-F]{8}00000006AABBCCDDEEFF") { $p3++ }
}
Assert-True ($p1 -eq 2) "hex 载荷 010203040506 计数（2：RX + TX）"
Assert-True ($p2 -eq 1) "hex 载荷 112233445566 计数（1：RX 仅）"
Assert-True ($p3 -eq 2) "hex 载荷 AABBCCDDEEFF 计数（2：RX + TX）"
Close-Gui

# ---- 场景 2：未开启记录 → 导出为空 + 提示「报文记录未开启」 ----
Write-Host "===== 场景 2：未开启记录导出提示 ====="
$dir2 = Join-Path $env:TEMP "nexalink-uia-22-rec-off"
if (Test-Path $dir2) { Remove-Item -Recurse -Force $dir2 }
$ports2 = Write-Config $dir2 $false
$guiCtx2 = Start-Gui $dir2
Start-Server-Uia $guiCtx2
Navigate-To-Monitor $guiCtx2
& $txCli --tcp "127.0.0.1:$($ports2.tcp)" --register OFF-A SIM 0 --send 0x1001 01020304 | Out-Null
if ($LASTEXITCODE -ne 0) { throw "tx_cli OFF-A 失败" }
Start-Sleep -Milliseconds 800
$csv2 = Join-Path $env:TEMP "nexalink-uia-22-rec-off\export.csv"
for ($i = 0; $i -lt 7; $i++) { Tap $guiCtx2.hwnd 0x09 }
Tap $guiCtx2.hwnd 0x20
Fill-SaveDialog $guiCtx2 $csv2
# 未开启记录 → 空快照分支 → QMessageBox「报文记录未开启」（带 parent 挂主窗口后代——ticket 24 文件头⑧）
$msgBox = Find-Element $guiCtx2.win ([System.Windows.Automation.ControlType]::Window) "导出" 5000
if ($null -eq $msgBox) { throw "提示对话框未出现" }
$msgText = Find-Element $msgBox ([System.Windows.Automation.ControlType]::Text) "报文记录未开启" 3000
Assert-True ($null -ne $msgText) "提示文本「报文记录未开启」"
Assert-True (-not (Test-Path $csv2)) "导出为空（未写 CSV 文件）"
$msgHwnd = [IntPtr]$msgBox.Current.NativeWindowHandle
[NexaLinkUia.Native]::Activate($msgHwnd) | Out-Null
Start-Sleep -Milliseconds 300
[System.Windows.Forms.SendKeys]::SendWait("{ENTER}")
Close-Gui

# ---- 汇总 ----
if ($script:failed) {
    Write-Host "UIA 验收失败" -ForegroundColor Red
    exit 1
}
Write-Host "UIA 验收通过：场景 1 导出 CSV/hex 与缓冲一致（5 条记录逐项核对）；场景 2 提示「报文记录未开启」" -ForegroundColor Green
exit 0
