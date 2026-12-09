#!/usr/bin/env python3
"""把 uftrace replay 的输出折叠成「只含业务函数」的调用层级树。

用法: simplify_calltree.py <replay.txt> [--depth N]
默认只保留 net:: / main / on_signal / linux:，std:: / libc 等框架帧折叠掉，
但它们调到的业务函数会重新挂到最近的业务祖先上，层级不会断。
"""
import re
import sys

LINE = re.compile(r'^(?:\s*([0-9.]+)\s+(ns|us|ms|s))?\s*\[\s*(\d+)\]\s*\|\s?(.*)$')
UNIT = {'ns': 1e-3, 'us': 1.0, 'ms': 1e3, 's': 1e6}
KEEP_PREFIX = ('net::',)
KEEP_EXACT = ('main()', 'on_signal()')


def to_us(m):
    if not m.group(1):
        return 0.0
    return float(m.group(1)) * UNIT[m.group(2)]


def kept(name):
    return name in KEEP_EXACT or name.startswith(KEEP_PREFIX)


class Agg:
    __slots__ = ('name', 'count', 'total', 'children', 'order')

    def __init__(self, name):
        self.name = name
        self.count = 0
        self.total = 0.0
        self.children = {}
        self.order = []

    def child(self, name):
        if name not in self.children:
            self.children[name] = Agg(name)
            self.order.append(name)
        return self.children[name]


def main():
    path = sys.argv[1]
    max_depth = int(sys.argv[sys.argv.index('--depth') + 1]) if '--depth' in sys.argv else 99

    root = Agg('(root)')
    stack = []          # [(depth, agg_or_None)]
    with open(path, encoding='utf-8', errors='replace') as f:
        for raw in f:
            m = LINE.match(raw.rstrip('\n'))
            if not m:
                continue
            body = m.group(4)
            s = body.strip()
            if not s:
                continue
            depth = (len(body) - len(body.lstrip(' '))) // 2

            if s.startswith('}'):                       # 函数返回
                dur = to_us(m)
                while stack:
                    d, agg = stack.pop()
                    if d == depth:
                        if agg is not None:
                            agg.count += 1
                            agg.total += dur
                        break
                continue

            if s.startswith('/*'):                      # 内核事件
                name, opening, dur = s.strip('/* ').strip(), False, to_us(m)
            elif s.endswith('{'):                       # 函数进入
                name, opening, dur = s[:-1].strip(), True, 0.0
            elif s.endswith(';'):                       # 叶子调用
                name, opening, dur = s[:-1].strip(), False, to_us(m)
            else:
                continue

            parent = next((a for _, a in reversed(stack) if a is not None), root)
            if kept(name) and depth < max_depth:
                node = parent.child(name)
                if opening:
                    stack.append((depth, node))
                    continue
                node.count += 1
                node.total += dur
            else:
                if opening:
                    stack.append((depth, None))
                    continue
                if parent is not root:
                    parent.total += 0.0    # 框架叶子耗时不计入，避免重复统计

    base = 0.0
    for k in root.order:
        if root.children[k].name == 'main()':
            base = root.children[k].total
    if not base:
        base = max((c.total for c in root.children.values()), default=1.0) or 1.0

    def fmt(us):
        if us >= 1e6:
            return f'{us / 1e6:.3f} s'
        if us >= 1e3:
            return f'{us / 1e3:.3f} ms'
        return f'{us:.3f} us'

    lines = []

    def dump(node, prefix=''):
        for i, key in enumerate(node.order):
            c = node.children[key]
            last = (i == len(node.order) - 1)
            branch = '└─ ' if last else '├─ '
            pct = 100.0 * c.total / base
            lines.append(f'{prefix}{branch}{c.name}  [{fmt(c.total)}, {c.count} calls, {pct:.2f}%]')
            dump(c, prefix + ('   ' if last else '│  '))

    dump(root)
    print(f'# uftrace 简化调用树 <- {path}')
    print(f'# 口径: 每个节点的累计耗时 / 调用次数 / 占 main 总耗时的比例')
    print('\n'.join(lines))


if __name__ == '__main__':
    main()
