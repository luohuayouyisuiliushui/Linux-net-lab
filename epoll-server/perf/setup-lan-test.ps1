# 多机压测：把 WSL 里的 epoll_server 暴露到局域网
# 原理：WSL2 是 NAT 模式（172.26.x.x），局域网其他机器访问不到。
#       用 netsh portproxy 把 Windows 的端口转发到 WSL 的 172.26.x.x:PORT，
#       再放行防火墙入站。
# 用法：以管理员身份运行（脚本会自动弹 UAC 提权）
#   powershell -ExecutionPolicy Bypass -File setup-lan-test.ps1 [端口]

param([int]$Port = 19190)

$ErrorActionPreference = 'Stop'

# 1. 取 WSL IP（每次重启 WSL 都会变，必须动态获取）
$wslIp = (wsl -e bash -c "hostname -I" 2>$null | Select-String -Pattern '^\s*\d+\.\d+\.\d+\.\d+' | ForEach-Object { $_.Matches[0].Value.Trim() })
if (-not $wslIp) { throw "取不到 WSL IP，先确认 WSL 在运行：wsl -l -v" }

# 2. 取 Windows 局域网 IP（WLAN 优先，排除虚拟网卡）
$lan = Get-NetIPAddress -AddressFamily IPv4 |
    Where-Object { $_.InterfaceAlias -notlike '*Loopback*' -and $_.IPAddress -notlike '169.254*' -and $_.IPAddress -notlike '172.26.*' } |
    Sort-Object { if ($_.InterfaceAlias -like 'WLAN*') { 0 } else { 1 } } |
    Select-Object -First 1
$lanIp = $lan.IPAddress
$lanIf = $lan.InterfaceAlias

Write-Host "WSL IP        : $wslIp" -ForegroundColor Cyan
Write-Host "局域网 IP      : $lanIp  ($lanIf)" -ForegroundColor Cyan
Write-Host "转发端口       : $Port" -ForegroundColor Cyan

# 3. 清理旧规则（重复运行不会堆叠）
netsh interface portproxy delete v4tov4 listenport=$Port listenaddress=0.0.0.0 2>$null | Out-Null
Get-NetFirewallRule -DisplayName "epoll-server-lan-$Port" -ErrorAction SilentlyContinue | Remove-NetFirewallRule

# 4. 配端口转发：Windows 0.0.0.0:PORT -> WSL:PORT
netsh interface portproxy add v4tov4 listenport=$Port listenaddress=0.0.0.0 connectport=$Port connectaddress=$wslIp | Out-Null
if ($LASTEXITCODE -ne 0) { throw "portproxy 配置失败" }

# 5. 放行防火墙入站
New-NetFirewallRule -DisplayName "epoll-server-lan-$Port" `
    -Direction Inbound -Action Allow -Protocol TCP -LocalPort $Port `
    -Profile Any -Description "多机压测：转发到 WSL epoll_server" | Out-Null

# 6. 回显
Write-Host ""
Write-Host "=== 转发规则 ===" -ForegroundColor Green
netsh interface portproxy show v4tov4

Write-Host ""
Write-Host "=== 交给舍友电脑的连接信息 ===" -ForegroundColor Yellow
Write-Host "  服务端地址: $lanIp" -ForegroundColor Yellow
Write-Host "  端口      : $Port" -ForegroundColor Yellow
Write-Host ""
Write-Host "=== 你要在 WSL 里启动服务端 ===" -ForegroundColor Yellow
Write-Host "  cd /mnt/c/VMs/Shared/work/Linux-net-lab/epoll-server" -ForegroundColor Yellow
Write-Host "  ./build/epoll_server -p $Port -a 0.0.0.0" -ForegroundColor Yellow
Write-Host ""
Write-Host "=== 清理（测完执行）===" -ForegroundColor DarkGray
Write-Host "  netsh interface portproxy delete v4tov4 listenport=$Port listenaddress=0.0.0.0" -ForegroundColor DarkGray
Write-Host "  Remove-NetFirewallRule -DisplayName 'epoll-server-lan-$Port'" -ForegroundColor DarkGray
