# PITFALLS — 多线程版踩坑记录

格式与仓库根 [../PITFALLS.md](../PITFALLS.md) 一致：现象 / 发现方式 / 根因 / 修法 / 证据。
只记真实踩到并复现过的。

---

## 1. 空 `weak_ptr` 被当成"所有者已死"，accept 永不派发

**现象**

服务端启动后日志只有一行 `[Server] 监听 2241，main loop + 2 个 sub loop`，
客户端 `connect` 能成功（内核完成三次握手），但发出的帧收不到任何回显，
`seq 300` 在第一帧就 `TimeoutError`；`concurrent` 全部 connect 超时。

**发现方式**

读 `Channel::handle_event()`：连接类 Channel 都调了 `tie(shared_from_this())`，
而 accept / signalfd / eventfd 这三个 Channel 没有所有者，`tie_` 是空 `weak_ptr`。
`tie_.lock()` 对空 `weak_ptr` 同样返回空，于是 `if(!guard) return;` 直接返回——
事件被读到，回调一次都没执行。

**根因**

`weak_ptr::lock()` 无法区分「从未绑定」与「绑定对象已销毁」这两种状态，
而 `handle_event` 把它们合并成了同一个分支。

**修法**

`Channel` 增加 `bool tied_`，只有 `tie()` 被调用过才做生命周期保护：

```cpp
std::shared_ptr<void> guard;
if(tied_) {
    guard = tie_.lock();
    if(!guard) return;
}
```

**证据**

修复前：`seq 300` 第一帧超时，`concurrent` 失败 128 条。
修复后：`seq 300/300`、`concurrent 2000/2000`、`-t 4` 下 `pipeline 500/500`。
