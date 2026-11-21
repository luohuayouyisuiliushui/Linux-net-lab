#!/bin/bash
# ============================================================
# 配置 ens256 桥接网卡走 HUT 校园网独立通道
#
# 原理：HUT 做 MAC 认证绑定，guest 原始 MAC 未认证被丢包。
# 方案：克隆宿主 MAC（继承认证） + 自定义 DHCP client-id
#       换取一个与宿主不同的独立 IP，避免冲突。
#
# 用法： sudo ./setup_bridged_auth.sh
#        sudo ./setup_bridged_auth.sh clean   # 恢复原状
# ============================================================
set -uo pipefail

HOST_MAC="${HOST_MAC:-c0:bf:be:47:78:fa}"   # 宿主已认证的 WLAN MAC
GUEST_MAC="00:0c:29:54:41:dd"                # guest ens256 原始 MAC
CON="Target-LAN-Bridged"

if [ "${1:-}" = "clean" ]; then
    echo "恢复 ens256 原始配置..."
    nmcli con mod "$CON" \
        ethernet.cloned-mac-address "" \
        ipv4.dhcp-client-id "" \
        ipv4.method auto \
        ipv4.addresses "" ipv4.gateway "" ipv4.dns "" \
        ipv4.never-default yes ipv6.never-default yes 2>/dev/null
    nmcli con down "$CON" >/dev/null 2>&1
    nmcli con up "$CON" >/dev/null 2>&1
    echo "已恢复。当前："
    ip -br a show ens256
    exit 0
fi

echo "[1/3] 克隆宿主 MAC 继承认证..."
nmcli con mod "$CON" ethernet.cloned-mac-address "$HOST_MAC"

echo "[2/3] 用独立 client-id 请求不冲突的 IP..."
nmcli con mod "$CON" ipv4.dhcp-client-id "$GUEST_MAC"
nmcli con mod "$CON" ipv4.method auto ipv4.addresses "" ipv4.gateway ""
nmcli con mod "$CON" ipv4.never-default yes ipv6.never-default yes

echo "[3/3] 重新激活..."
nmcli con down "$CON" >/dev/null 2>&1
ip addr flush dev ens256 2>/dev/null
sleep 2
nmcli con up "$CON" >/dev/null 2>&1
sleep 10

echo
echo "=== 结果 ==="
ip -br a show ens256
GW=$(nmcli -g ipv4.gateway dev show ens256 2>/dev/null)
echo "网关: $GW"
if [ -n "$GW" ]; then
    echo "测试连通性..."
    ping -c2 -W2 "$GW" 2>&1 | tail -2
    ping -c2 -W3 223.5.5.5 2>&1 | tail -2
fi
echo
echo "完成后运行： sudo ./run_tracert_demo.sh bridged"
