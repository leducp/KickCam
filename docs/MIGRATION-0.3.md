# Migrating to 0.3

## `Request::set(std::string_view)` -> `Request::set_text()`

The queued text write now takes any kind of feature, as `genapi::set_from_text()` does, not only strings. Text that
does not parse fails the request when it runs.

```cpp
name.set("left", deadline);       // 0.2
name.set_text("left", deadline);  // 0.3
```
