# Agent guide -- KickCam

Project-wide directives for any LLM working in this repository. Read this before proposing
changes. These override generic defaults. KickCam is a lean C++ library to configure and stream
from GenICam cameras (GigE Vision first, USB3 Vision next), reading the camera's GenICam XML.
Scope and roadmap: `docs/PLAN.md`.

## 1. Build

Use the wrapper scripts, not `cmake` or `conan` directly (see `docs/BUILDING.md`):

```bash
scripts/configure.sh build --with=unit_tests --with=tools
scripts/setup_build.sh build
cmake --build build -j && ctest --test-dir build --output-on-failure
```

## 2. Keep It Simple, Stupid (KISS)

Pick the simplest design that solves the problem. Inline a trivial wrapper called from exactly
one place, such as a one-line condition (`err == X or err == Y`) or a forwarding call; named steps
that split a long function for readability are fine. Avoid mirrors of state another component
owns (query the authority), dead defensive checks on values a constructor already guarantees, and
speculative abstractions with no concrete consumer. Three similar lines beat a premature
abstraction.

Stay inside the scope of `docs/PLAN.md`. A GenICam construct outside the supported subset fails
loudly at load time; support for it is added with a test, never guessed.

## 3. Correct, clear, then fast

The frame path (transfer completion, leader/trailer parsing, buffer return) is hot: no heap
allocation, no avoidable copy, no syscall beyond the USB transfers. Setup paths (discovery,
XML loading, feature access) favour clarity.

**Blocking.** A call waits for at most one device transaction (one register access, control
transfer or ioctl), bounded by its timeout. Work that needs more is split into steps the caller
schedules: `Opening::step()`, the camera's `step()`, the `Requests` queue; a call with steps left
returns `Errc::again`. The library starts no thread, never sleeps and never retries on its own: a
busy device returns `Errc::busy` with `ready_at()`. Only event waits (`wait()`, `wait_any`) take a
caller timeout. Known exceptions are listed in `docs/architecture.md`.

**GPU kernels.** A change to a Vulkan shader, its dispatch geometry or the buffers it touches
follows `docs/PERFORMANCE.md`: measured on the target, compiler output read, no pipeline slower.

## 4. References

- USB3 Vision, GenCP, GenApi and SFNC standards are the source of truth.
- aravis may be read to understand camera behaviour. It is LGPL and KickCam is CeCILL-C: never
  copy its code.
- Vendor XML files are never committed. Tests use synthetic XMLs.

## 5. Coding style

`uncrustify.cfg` enforces the mechanical parts. Match the surrounding file.

### 5.1 Formatting

- **Allman braces**, 4-space indent, no tabs. Case labels indented inside `switch`.
- **East const**: `T const&`, `T const*`.
- **Pointer alignment left**: `T* p`.
- **Members**: `snake_case`, trailing underscore for non-public data members. Public fields: no
  underscore.
- **Types**: `PascalCase`.
- **Namespaces**: `kickcam`, `kickcam::genapi`, `kickcam::gev`, `kickcam::u3v`; contents
  indented, no closing `// namespace` comment.
- **Constructor initializers**: one per line, `,` leading the next line.

### 5.2 Language rules

- **Header guards, never `#pragma once`.** Format `KICKCAM_<PATH>_H` (e.g.
  `kickcam/u3v/Stream.h` -> `KICKCAM_U3V_STREAM_H`).
- **No ternary operator** in code you add or modify. Rewrite as `if`/`else`, early return, or an
  `if`-assigned variable.
- **Prefer `not` / `and` / `or`** over `!` / `&&` / `||`.
- **Print with `std::print` / `std::println`**, not `std::cout << std::format(...)`.
- **`override` mandatory** on overriding virtuals.
- **`inline` only with a real rationale** (`constexpr`, templates) -- bodies go in a `.cc`.
- **No `explicit` by reflex** -- only with a concrete reason.
- **Errors**: `kickcam::result<T>` (`std::expected<T, kickcam::Error>`, in `kickcam/Error.h`) for
  anything that can fail. `Error` is the only error type of the public API: a `std::error_code`,
  camera conditions in the KickCam error category, plus a `detail` naming the feature, bound or
  node on failures a person reads (`invalid_xml` names the node and construct). Never fill
  `detail` on the frame path: `wait()` errors must not allocate. Compare with
  `error == Errc::busy`. Never signal a failure with an empty `std::optional`: it is only for
  values absent by nature. No exceptions. Misuse asserts.

### 5.3 Comments

Default to writing nothing. Only add a comment when a hidden constraint or invariant is
maintained, when the code works around a specific camera or platform quirk (name the device), or
when a reader would otherwise be surprised. Never restate what the code does. Never reference
the current PR or issue.

### 5.4 Other defaults

- **ASCII only** in source and docs.
- **No emojis** in code, comments, commit messages or docs.
- **Tests**: GoogleTest + gmock in `tests/unit/`, one `<name>-t.cc` per source file. Tests that use
  real sockets or threads, such as the fake GigE Vision device on loopback, go in
  `tests/integration/`.
