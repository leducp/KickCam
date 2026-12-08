# Migrating to 0.3

## `Request::set(std::string_view)` -> `Request::set_text()`

The queued text write now takes any kind of feature, as `genapi::set_from_text()` does, not only strings. Text that
does not parse fails the request when it runs.

```cpp
name.set("left", deadline);       // 0.2
name.set_text("left", deadline);  // 0.3
```

## gev::Sender returns buffers through reclaim() only

`send()` and `step()` return `result<void>` instead of `result<std::optional<std::span<uint8_t>>>`. Every buffer
the sender lets go of (evicted from history, forgotten, refused by a closed channel) comes back once from
`reclaim()`. Drain `reclaim()` before each `send()`. Why: one return channel instead of four.

```cpp
// 0.2
if (auto sent = sender.send(frame); sent and *sent) { reuse(**sent); }
// 0.3
auto sent = sender.send(frame);
while (auto buffer = sender.reclaim()) { reuse(*buffer); }
```
