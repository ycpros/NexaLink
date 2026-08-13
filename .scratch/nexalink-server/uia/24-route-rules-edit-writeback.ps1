# ticket 24 UIA 验收脚本（Windows UI Automation + 预编译 P/Invoke helper 驱动真实 GUI 进程）
# 场景 1：编辑工具条——启用禁用切换（选中行 →「禁用」→ 状态列变「禁用」+「未保存的更改」，
#         再切回「启用」）；保存按钮随未保存更改使能/禁用；
# 场景 2：完整运维路径——新增规则（对话框填字段）→ 表格 4 行 →「保存」→「已保存，重启后生效」
#         + routes.json 写回断言（4 条规则 + .bak 备份生成）→ 停止 → 启动（重启）→ 表格 4 行
#         （引擎加载新配置——重启生效闭环）；
# 场景 3：删除有确认——选中行 →「删除」→ 确认对话框（含规则摘要）→「是」→ 表格回 3 行；
# 场景 4：对话框即时校验——消息 ID 填控制区 0x0001 → 行内红字错误 +「确定」禁用（保存
#         校验失败不写盘的 GUI 侧防线；引擎侧校验失败不写盘由单元/集成测试覆盖）。
# 本片调试落库（防回归）：
# ① 环境约束同 23：SendMessage 直发鼠标/键盘（真实前台不可达）；P/Invoke helper 预编译
#    NexaLinkUia.dll（csc 编译，Add-Type -Path 加载）；
# ② QLineEdit 输入：ValuePattern.SetValue 直达（22 脚本先例——QLineEdit 支持 ValuePattern）；
#    QSpinBox 同 ValuePattern；QCheckBox 用 TogglePattern；
# ③ 表格行选中：点击单元格（SendClick 于 DataItem 中心）→ Qt SingleSelection+SelectRows
#    选中整行；按钮使能随之更新；
# ④ 新增/编辑对话框为 Qt QDialog（带 parent 时是 Qt 对象树子对象——UIA 树挂在主窗口
#    Descendants 而非顶层 Children，本片调试发现：对话框「确定/取消」按钮出现在主窗口
#    后代树；从主窗口按 Window 类型 + 窗口名查找（Find-Dialog），文件头⑧）；
# ⑤ 删除确认框为 QMessageBox（按钮文本「是」「否」）——同样挂主窗口 Descendants；
# ⑥ PS 5.1 中文注释须 UTF-8 BOM 保存执行（无 BOM 按 GBK 解析崩溃，23 脚本文件头⑤）；
# ⑦ 窗口出现 ≠ UIA 树就绪：Qt UIA provider 惰性注册有时延（本片调试：窗口出现即查
#    树为空，数秒后完整）——Start-Gui 以「导航」List 出现为树就绪标志；表格查询
#    一律轮询（Find-RuleTable），一次性 FindFirst 会拿到空表/空单元格（首跑失败根因）；
# ⑧ 对话框查找统一 Find-Dialog（主窗口 Descendants + Window 类型）——Qt 带 parent 的
#    QDialog/QMessageBox 不是独立顶层窗口（UIA 树挂父窗口下），RootElement.Children
#    找不到（首跑「新增规则对话框出现」FAIL 根因）；
# ⑨ 保存状态提示不设 accessibleName——UIA Name 优先取 accessibleName，设了动态文本
#    （● 未保存的更改 / 已保存，重启后生效）不可见；按动态文本直接定位（23 先例同款）；
# ⑩ QSpinBox 的 UIA 类型是 Spinner 而非 Edit——Set-Value 按名任意类型查找（首跑
#    「未找到输入框 优先级输入」根因：限定 ControlType.Edit 匹配不到 Spinner）；
# ⑪ QMessageBox 正文是完整句子——Name 精确匹配不可达，用 Find-TextContaining 模糊匹配；
# ⑫ 删除确认框按钮为显式中文「删除/取消」（GUI 手动构造 addButton——QMessageBox::question
#    的 Yes/No 依赖 Qt 翻译，未加载 qm 时为英文，首跑「是」按钮找不到根因）；
# ⑬ 场景 4 对话框须先填目标（targets 必填——空目标时「确定」禁用，修正 msgId 后仍禁用
#    非即时校验失效，而是 targets 空；先填合法目标排除干扰，首跑「确定恢复可用」FAIL 根因）。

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

# 模糊查找文本元素（Name 包含子串；QMessageBox 正文为完整句子，精确匹配不可达——文件头⑪）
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

# 沿 UIA 树向上取顶层窗口元素（无窗口子元素 NativeWindowHandle=0，取窗口句柄用）
function Get-TopLevelWindow($el) {
    $cur = $el
    while ($null -ne $cur -and
           $cur.Current.ControlType -ne [System.Windows.Automation.ControlType]::Window) {
        $cur = [System.Windows.Automation.TreeWalker]::ControlViewWalker.GetParent($cur)
    }
    return $cur
}

# 鼠标点击元素（SendMessage 直发；表格单元格/对话框控件均有效——文件头①/③）
function Click-Element($el) {
    $top = Get-TopLevelWindow $el
    if ($null -eq $top) { throw "元素无顶层窗口" }
    $hwnd = [IntPtr]$top.Current.NativeWindowHandle
    $r = $el.Current.BoundingRectangle
    [NexaLinkUia.Native]::SendClick($hwnd, [int]($r.X + $r.Width / 2), [int]($r.Y + $r.Height / 2))
    Start-Sleep -Milliseconds 400
}

# InvokePattern 激活按钮（QPushButton 支持；字段须用 InvokePattern.Pattern——23 脚本文件头）
function Invoke-Button($parent, [string]$name, [int]$timeoutMs = 5000) {
    $btn = Find-Element $parent ([System.Windows.Automation.ControlType]::Button) $name $timeoutMs
    if ($null -eq $btn) { throw "未找到按钮 $name" }
    $invoke = $btn.GetCurrentPattern([System.Windows.Automation.InvokePattern]::Pattern)
    $invoke.Invoke()
    Start-Sleep -Milliseconds 400
}

# ValuePattern 设置文本（QLineEdit=Edit / QSpinBox=Spinner——按名任意类型查找，文件头⑩；
# 22 脚本先例：QLineEdit 支持 ValuePattern，QSpinBox 同支持）
function Set-Value($parent, [string]$name, [string]$text) {
    $edit = Find-Element $parent $null $name 3000
    if ($null -eq $edit) { throw "未找到输入框 $name" }
    $vp = $edit.GetCurrentPattern([System.Windows.Automation.ValuePattern]::Pattern)
    $vp.SetValue($text)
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

# 写配置文件（UTF-8 无 BOM；routes msgId 必须 0x 前缀——23 脚本文件头④）
# rules：3 条规则——2 条启用 + 1 条禁用（enabled=false，目标 ALL）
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

# 启动 GUI 并等待主窗口（先清理残留进程——23 脚本踩坑：旧窗口抢占 FindFirst）。
# 注意：窗口出现 ≠ UIA 树就绪——Qt UIA provider 惰性注册需要时间（本片调试发现：
# 窗口刚出现即查询 UIA 树为空，等数秒后完整；树就绪标志 = 侧边栏「导航」List 出现）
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
            # 等待 UIA 树就绪（「导航」List 出现——侧边栏就绪即整树可查询）
            $ready = Find-Element $win ([System.Windows.Automation.ControlType]::List) "导航" 15000
            if ($null -ne $ready) {
                return @{ win = $win; hwnd = [IntPtr]$win.Current.NativeWindowHandle }
            }
            Write-Host "警告：UIA 树未就绪（等待中）"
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

# 导航到消息路由页（SendMessage 点击列表项——QListWidget 有效，23 脚本先例）
function Navigate-To-Routes($guiCtx) {
    $nav = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::ListItem) "消息路由"
    if ($null -eq $nav) { throw "未找到导航项消息路由" }
    Click-Element $nav
    $crumb = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "本机 / 通信服务器 / 消息路由" 5000
    if ($null -eq $crumb) { throw "未进入消息路由页" }
}

# 查找路由规则表（轮询等待——表格随服务器启动/页面切换加载，UIA 树惰性就绪；文件头⑦）
function Find-RuleTable($guiCtx, [int]$timeoutMs = 8000) {
    $sw = [System.Diagnostics.Stopwatch]::StartNew()
    while ($sw.ElapsedMilliseconds -lt $timeoutMs) {
        $table = $guiCtx.win.FindFirst([System.Windows.Automation.TreeScope]::Descendants,
            (New-Object System.Windows.Automation.PropertyCondition(
                [System.Windows.Automation.AutomationElement]::ControlTypeProperty,
                [System.Windows.Automation.ControlType]::Table)))
        if ($null -ne $table) { return $table }
        Start-Sleep -Milliseconds 200
    }
    return $null
}

# 收集规则表全部单元格文本（RawView 扁平 DataItem——23 脚本文件头⑥；按行优先顺序。
# 轮询等待表格出现——启动后数据加载与 UIA 树就绪均有时延，一次性查询会拿到空表）
function Get-RuleCells($guiCtx) {
    $table = Find-RuleTable $guiCtx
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

# 选中规则表指定行（点击行首单元格中心——SingleSelection+SelectRows 选中整行；文件头③）
function Select-RuleRow($guiCtx, [int]$row) {
    $table = Find-RuleTable $guiCtx
    if ($null -eq $table) { throw "未找到路由规则表" }
    $raw = [System.Windows.Automation.TreeWalker]::RawViewWalker
    $cells = New-Object System.Collections.Generic.List[object]
    $child = $raw.GetFirstChild($table)
    while ($null -ne $child) {
        if ($child.Current.ControlType -eq [System.Windows.Automation.ControlType]::DataItem) {
            $cells.Add($child)
        }
        $child = $raw.GetNextSibling($child)
    }
    if ($cells.Count -lt ($row + 1) * 5) { throw "规则表行数不足（选中行 $row）" }
    Click-Element $cells[$row * 5]  # 行首单元格（优先级列）中心点击
}

# 查找对话框（Qt QDialog/QMessageBox 带 parent 时是 Qt 对象树子对象——UIA 树中挂在
# 主窗口 Descendants 而非顶层 Children，本片调试发现：新增对话框的「确定/取消」按钮
# 出现在主窗口后代树；从主窗口按 Window 类型 + 窗口名查找，文件头⑧）
function Find-Dialog($guiCtx, [string]$name, [int]$timeoutMs = 5000) {
    return Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Window) $name $timeoutMs
}

# 关闭 GUI（WindowPattern.Close 优雅关闭失败时 Stop-Process 兜底——23 脚本先例）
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

# ---- 场景 1：启用禁用切换 + 未保存更改提示 ----
Write-Host "===== 场景 1：启用禁用切换 / 未保存更改提示 ====="
try {
$dir = Join-Path $env:TEMP "nexalink-uia-24-edit"
if (Test-Path $dir) { Remove-Item -Recurse -Force $dir }
Write-Config $dir | Out-Null
$guiCtx = Start-Gui $dir
Navigate-To-Routes $guiCtx
Start-Server-Uia $guiCtx
Start-Sleep -Milliseconds 500

# 基线：3 条规则（15 单元格——23 脚本已逐项核对内容，本片聚焦编辑交互）
$cells = Get-RuleCells $guiCtx
Assert-True ($cells.Count -eq 15) "基线：规则表 15 单元格（3 行 × 5 列）"

# 保存按钮初始禁用（无未保存更改——没改无需保存）
$saveBtn = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Button) "保存" 3000
Assert-True ($null -ne $saveBtn) "保存按钮存在"
Assert-True (-not $saveBtn.Current.IsEnabled) "保存按钮初始禁用（无未保存更改）"

# 选中行 1（启用规则：优先级 10 → 状态「启用」）→「禁用」按钮可用 → 切换 → 状态变「禁用」
Select-RuleRow $guiCtx 0
$toggleBtn = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Button) "禁用" 3000
Assert-True ($null -ne $toggleBtn) "选中启用行后按钮文本为「禁用」"
Invoke-Button $guiCtx.win "禁用"
$cellsAfter = Get-RuleCells $guiCtx
Assert-True ($cellsAfter[4] -eq "禁用") "切换后行1 状态列「禁用」"
# 未保存更改提示出现（橙色警示——accessibleName「保存状态提示」定位，文本即 Name）
$dirtyHint = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "● 未保存的更改" 3000
Assert-True ($null -ne $dirtyHint) "未保存的更改提示出现"
Assert-True ($saveBtn.Current.IsEnabled) "保存按钮随未保存更改使能"

# 再切回「启用」（选中行已变禁用行 → 按钮文本「启用」）→ 状态恢复
$toggleBtn2 = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Button) "启用" 3000
Assert-True ($null -ne $toggleBtn2) "选中禁用行后按钮文本为「启用」"
Invoke-Button $guiCtx.win "启用"
$cellsRestored = Get-RuleCells $guiCtx
Assert-True ($cellsRestored[4] -eq "启用") "切换回后行1 状态列恢复「启用」"

# ---- 场景 2：新增规则 → 保存 → 重启生效提示（完整运维路径） ----
Write-Host "===== 场景 2：新增规则 / 保存 / 重启生效 ====="
Invoke-Button $guiCtx.win "新增"
$dlg = Find-Dialog $guiCtx "新增规则"
Assert-True ($null -ne $dlg) "新增规则对话框出现"
# 填字段：优先级 40 / 消息 ID 0x1201 / 来源留空（ANY）/ 目标 DISPLAY
Set-Value $dlg "优先级输入" "40"
Set-Value $dlg "消息ID输入" "0x1201"
Set-Value $dlg "目标输入" "DISPLAY"
$okBtn = Find-Element $dlg ([System.Windows.Automation.ControlType]::Button) "确定" 3000
Assert-True ($okBtn.Current.IsEnabled) "字段合法后「确定」可用"
Invoke-Button $dlg "确定"
# 表格 4 行：新规则（优先级 40，消息 0x1201 FormationState，来源 ANY，目标 GROUP:DISPLAY，启用）
$cells4 = Get-RuleCells $guiCtx
Assert-True ($cells4.Count -eq 20) "新增后规则表 20 单元格（4 行 × 5 列）"
Assert-True ($cells4[15] -eq "40") "新规则 行4 优先级 40"
Assert-True ($cells4[16] -eq "0x1201 FormationState") "新规则 行4 消息名称形式"
Assert-True ($cells4[17] -eq "ANY") "新规则 行4 来源 ANY（留空）"
Assert-True ($cells4[18] -eq "GROUP:DISPLAY") "新规则 行4 目标 GROUP:DISPLAY"
Assert-True ($cells4[19] -eq "启用") "新规则 行4 状态 启用"
# 保存 → 「已保存，重启后生效」提示 + routes.json 写回断言（4 条规则 + .bak 备份）
Invoke-Button $guiCtx.win "保存"
$savedHint = Find-Element $guiCtx.win ([System.Windows.Automation.ControlType]::Text) "已保存，重启后生效" 3000
Assert-True ($null -ne $savedHint) "保存成功提示「已保存，重启后生效」"
$routesText = [System.IO.File]::ReadAllText((Join-Path $dir "routes.json"))
Assert-True (($routesText | Select-String -Pattern '"priority": 40' -AllMatches).Matches.Count -eq 1) "routes.json 写回含新规则（priority 40）"
Assert-True ($routesText.Contains('"msgId": "0x1201"')) "routes.json 写回 msgId 大写 0x 前缀"
Assert-True (Test-Path (Join-Path $dir "routes.json.bak")) ".bak 备份生成"
Assert-True (-not $saveBtn.Current.IsEnabled) "保存后按钮禁用（无未保存更改）"

# 重启（停止 → 启动）→ 引擎加载新配置：表格仍 4 行（重启生效闭环）
Stop-Server-Uia $guiCtx
Start-Server-Uia $guiCtx
Start-Sleep -Milliseconds 500
$cellsAfterRestart = Get-RuleCells $guiCtx
Assert-True ($cellsAfterRestart.Count -eq 20) "重启后规则表 20 单元格（新配置生效）"
Assert-True ($cellsAfterRestart[15] -eq "40") "重启后新规则仍在（引擎加载写回文件）"

# ---- 场景 3：删除有确认 ----
Write-Host "===== 场景 3：删除确认 ====="
Select-RuleRow $guiCtx 3  # 选中新规则行（优先级 40）
Invoke-Button $guiCtx.win "删除"
# 确认对话框出现（含规则摘要文本——优先级 40 / 消息名 / 来源 / 目标；
# 正文为完整句子，Name 模糊匹配「确定删除规则」——文件头⑪）
$confirm = Find-Dialog $guiCtx "删除规则"
Assert-True ($null -ne $confirm) "删除确认对话框出现"
$confirmText = Find-TextContaining $confirm "确定删除规则" 3000
Assert-True ($null -ne $confirmText) "确认对话框含规则摘要（确定删除规则…）"
Assert-True ($confirmText.Current.Name.Contains("优先级 40")) "规则摘要含优先级 40"
Assert-True ($confirmText.Current.Name.Contains("0x1201")) "规则摘要含消息 ID 0x1201"
# 确认按钮「删除」（QMessageBox 手动构造中文按钮——非 Qt 翻译的 Yes/No，文件头⑫）
Invoke-Button $confirm "删除"
$cells3 = Get-RuleCells $guiCtx
Assert-True ($cells3.Count -eq 15) "删除后规则表回 15 单元格（3 行 × 5 列）"
Assert-True ($cells3[15 - 5] -ne "40") "优先级 40 规则已移除（末行为原行3）"

# ---- 场景 4：对话框即时校验（控制区 ID 拒绝——保存校验失败不写盘的 GUI 侧防线） ----
Write-Host "===== 场景 4：对话框即时校验（控制区 ID） ====="
Invoke-Button $guiCtx.win "新增"
$dlg2 = Find-Dialog $guiCtx "新增规则"
Assert-True ($null -ne $dlg2) "新增规则对话框出现（场景 4）"
Set-Value $dlg2 "消息ID输入" "0x0001"
Set-Value $dlg2 "目标输入" "DISPLAY"  # 目标先填合法——排除 targets 空导致的确定禁用（文件头⑬）
$errLabel = Find-Element $dlg2 ([System.Windows.Automation.ControlType]::Text) "保留/控制区消息 ID：控制消息由会话层处理，不得出现在路由规则" 3000
Assert-True ($null -ne $errLabel) "控制区 ID 行内错误提示出现（即时校验）"
$okBtn2 = Find-Element $dlg2 ([System.Windows.Automation.ControlType]::Button) "确定" 3000
Assert-True (-not $okBtn2.Current.IsEnabled) "控制区 ID 时「确定」禁用（非法无法提交）"
# 修正后确定恢复（错误清除——即时校验随输入变化重算；此时唯一错误 = msgId 控制区）
Set-Value $dlg2 "消息ID输入" "0x1301"
$okBtn3 = Find-Element $dlg2 ([System.Windows.Automation.ControlType]::Button) "确定" 3000
Assert-True ($okBtn3.Current.IsEnabled) "修正消息 ID 后「确定」恢复可用"
Invoke-Button $dlg2 "取消"  # 关闭对话框（场景结束，不落盘）
Start-Sleep -Milliseconds 300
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
Write-Host "UIA 验收通过：启用禁用切换正确、未保存更改/已保存重启生效提示齐备、新增规则保存后写回 routes.json（.bak 备份 + 大写 0x）+ 重启生效闭环、删除有确认、对话框即时校验拦截控制区 ID" -ForegroundColor Green
exit 0
