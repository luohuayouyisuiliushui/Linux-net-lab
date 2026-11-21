#!/bin/bash
# ============================================================
# 双网卡共存：NAT(ens160) + 桥接(ens256) 各走各路，互不干扰
#
# 关键：ens256 用独立路由表 100 + ip rule 策略路由
#   - 绑源地址 10.152.240.x 的流量 → table 100 → ens256
#   - 其他所有流量 → main 表 → ens160/NAT
# 这样 SO_BINDTODEVICE(ens256) 和 -I <桥接IP> 都能正确走桥接，
# 且不影响 NAT 日常上网。
# ============================================================
set -uo pipefail
LOG=/mnt/hgfs/Shared/work/linux-net-labs/_policy_setup.txt
exec > "$LOG" 2>&1
export LC_ALL=C

BR=Target-LAN-Bridged
TABLE=100
RULE_PRIO=100

echo "===== 1. 确保 ens256 用原始 MAC（不克隆，避免与宿主冲突）====="
nmcli con mod "$BR" ethernet.cloned-mac-address "" ethernet.mac-address "" 2>&1
nmcli con mod "$BR" ipv4.dhcp-client-id "" 2>&1
nmcli con mod "$BR" ipv4.method auto ipv4.addresses "" ipv4.gateway "" 2>&1
nmcli con mod "$BR" ipv4.route-metric 1000 ipv6.never-default yes 2>&1
nmcli con down "$BR" >/dev/null 2>&1
ip addr flush dev ens256 2>/dev/null
sleep 2
nmcli con up "$BR" >/dev/null 2>&1
sleep 12

echo "MAC:"; ip link show ens256 | grep ether
echo "ADDR:"; ip -br a show ens256
SRC=$(ip -4 -br a show ens256 | awk '{print $3}' | cut -d/ -f1)
# 网关从默认路由里取（DHCP 网关不一定出现在 nmcli ipv4.gateway）
GW=$(ip route show default dev ens256 2>/dev/null | awk '/via/ {print $3; exit}')
if [ -z "$GW" ]; then
    GW=$(nmcli -g DHCP4.OPTION[27] dev show ens256 2>/dev/null | sed 's/.*routers = //')
fi
echo "GW=$GW SRC=$SRC"

if [ -z "$GW" ] || [ -z "$SRC" ]; then
    echo "!! ens256 没拿到 IP/网关，退出"
    exit 1
fi

echo
echo "===== 2. 建立独立路由表 $TABLE ====="
ip route flush table $TABLE 2>/dev/null
ip route add "$SRC" dev ens256 scope link table $TABLE
ip route add default via "$GW" dev ens256 table $TABLE
echo "--- table $TABLE ---"
ip route show table $TABLE

echo
echo "===== 3. 添加策略路由规则（源地址匹配 → table $TABLE）====="
# 清理旧规则
while ip rule del from "$SRC" table $TABLE 2>/dev/null; do :; done
while ip rule del prio $RULE_PRIO 2>/dev/null; do :; done
# 加新规则
ip rule add from "$SRC" table $TABLE prio $RULE_PRIO
echo "--- rules ---"
ip rule

echo
echo "===== 4. 验证路由决策 ====="
echo "--- 绑源地址现在是? ---"
ip route get 223.5.5.5 from "$SRC"
echo "--- 普通流量（应走 NAT）---"
ip route get 223.5.5.5

echo
echo "===== 5. TTL 矩阵（应看到桥接网关起头的多跳）====="
for t in 1 2 3 4 5 6; do
    printf "TTL=%s : " "$t"
    ping -c 1 -W 3 -I "$SRC" -t "$t" 223.5.5.5 2>&1 | grep -E "From .*Time to live|bytes from" | head -1
    echo
done

echo
echo "===== 6. 程序实测 ====="
cd /mnt/hgfs/Shared/work/linux-net-labs
timeout 120 ./ret -n 2 -m 16 -i ens256 223.5.5.5 2>&1 | head -25

echo
echo "===== 7. NAT 日常是否受影响 ====="
curl -m 8 -sS -o /dev/null -w "nat_baidu:%{http_code}\n" http://www.baidu.com 2>&1 || echo "nat FAIL"

echo
echo "===== done ====="