#!/bin/bash
# ============================================================
# tracert 多跳演示拓扑（Linux network namespace 模拟真实路由器）
#
#   ns_a ── r1 ── r2 ── ns_tgt
#  10.0.1.2  10.0.1.1  10.0.2.1  10.0.3.1  10.0.3.2
#                10.0.2.2
#
# 每台"路由器"都是独立 netns，开启 ip_forward，
# 收到 TTL 到期的包会回真正的 ICMP Time Exceeded。
# 这样 tracert 才能显示出中间路由器的 IP 和 RTT。
#
# 用法： sudo ./setup_multi_hop_lab.sh
#        sudo ip netns exec ns_a /tmp/te -n 3 10.0.3.2
# 清理： sudo ./setup_multi_hop_lab.sh clean
# ============================================================
set -euo pipefail

cleanup() {
    for n in ns_a ns_tgt r1 r2; do
        ip netns del "$n" 2>/dev/null || true
    done
    echo "已清理拓扑。"
}

if [ "${1:-}" = "clean" ]; then
    cleanup
    exit 0
fi

cleanup
echo "[1/4] 建立 netns 与 veth 互联 ..."

ip netns add ns_a
ip netns add r1
ip netns add r2
ip netns add ns_tgt

# 链路 A：ns_a <-> r1
ip link add va type veth peer name r1a
ip link set va netns ns_a
ip link set r1a netns r1

# 链路 B：r1 <-> r2
ip link add r1b type veth peer name r2b
ip link set r1b netns r1
ip link set r2b netns r2

# 链路 C：r2 <-> ns_tgt
ip link add r2c type veth peer name tc
ip link set r2c netns r2
ip link set tc netns ns_tgt

echo "[2/4] 配置地址 ..."
ip -n ns_a  addr add 10.0.1.2/24 dev va  && ip -n ns_a  link set va up   && ip -n ns_a  link set lo up
ip -n r1    addr add 10.0.1.1/24 dev r1a && ip -n r1    link set r1a up
ip -n r1    addr add 10.0.2.1/24 dev r1b && ip -n r1    link set r1b up && ip -n r1 link set lo up
ip -n r2    addr add 10.0.2.2/24 dev r2b && ip -n r2    link set r2b up
ip -n r2    addr add 10.0.3.1/24 dev r2c && ip -n r2    link set r2c up && ip -n r2 link set lo up
ip -n ns_tgt addr add 10.0.3.2/24 dev tc && ip -n ns_tgt link set tc up  && ip -n ns_tgt link set lo up

echo "[3/4] 打开转发并写路由 ..."
for r in r1 r2; do
    ip netns exec "$r" sysctl -qw net.ipv4.ip_forward=1
    ip netns exec "$r" sysctl -qw net.ipv4.conf.all.forwarding=1
done

# ns_a：默认路由指向 r1
ip -n ns_a route add default via 10.0.1.1
# ns_tgt：回程指向 r2
ip -n ns_tgt route add default via 10.0.3.1
# r1：去 10.0.3.0/24 走 r2
ip -n r1 route add 10.0.3.0/24 via 10.0.2.2
# r2：回 10.0.1.0/24 走 r1
ip -n r2 route add 10.0.1.0/24 via 10.0.2.1

echo "[4/4] 放行转发（部分系统 FORWARD 默认 DROP）..."
for r in r1 r2; do
    ip netns exec "$r" iptables -P FORWARD ACCEPT 2>/dev/null || true
    ip netns exec "$r" nft 'add table inet filter; add chain inet filter forward { type filter hook forward priority 0 ; policy accept ; }' 2>/dev/null || true
done

echo
echo "拓扑就绪："
echo "  ns_a(10.0.1.2) -> r1(10.0.1.1/10.0.2.1) -> r2(10.0.2.2/10.0.3.1) -> ns_tgt(10.0.3.2)"
echo
echo "验证： sudo ip netns exec ns_a ping -c2 10.0.3.2"
