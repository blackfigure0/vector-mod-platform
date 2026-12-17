# Development

## Source layout

The Windows adapter starts in `adapter/src/adapter.cpp`. Its private headers
and implementations live together under `adapter/src/`. The `core`, `hooks`
and `ipc` directories cover startup, native hooks and process communication.
Rendering and actor presentation live in `rendering` and `actors`. The remaining
features are grouped under `gameplay`, `input`, `simulation`, `ui` and
`diagnostics`. Public adapter headers remain in `adapter/include`.

Native tests are grouped by subject under `tests/native/`. Run them through
CTest. The manifest corpus and its Python schema check remain at that root.

## Build options

Build and test presets use four parallel jobs. Override with `--parallel N`
when needed. MSVC also compiles the adapter with up to four compiler processes;
configure with `-DVECTOR_PARALLEL_ADAPTER_BUILD=OFF` to disable this.

For faster local builds, use the Ninja presets from an x86 Developer
PowerShell or x86 Native Tools prompt. Ninja schedules every source file across
all processor cores.

```powershell
cmake --preset windows-x86-ninja
cmake --build --preset ninja-release
ctest --preset ninja-release
```

Native dispatch/API, menu/pose capture, and pose memory benchmarks are available
through `runtime-dispatch-tests --measure`, `scene-load-tests --measure`, and
`pose-memory-tests --measure` in the configuration's build output directory.

## Optional test sessions

SDK 0.1.30 includes the optional `vmod/debug_session.hpp` C++ helper and its
MIT-licensed JSON dependency. A test launcher can opt in with a shared
`VECTOR_DEBUG_SESSION` directory and a distinct `VECTOR_DEBUG_SLOT` from 1 through
8. State exchange and bounded logs run outside the game frame thread. The adapter
adds read-only UI/selection observations and scoped input for those test clients;
focusing a window cancels pending automation. These private test files do not
change C ABI 1 or establish a stable external automation protocol.


Configure Platform, Controls and Multiplayer with `-DVECTOR_PERSONAL_DEBUG=ON`
in separate private build directories to enable automated input and companions.
The default build excludes them. Setting environment variables alone cannot
enable them in a public build. Session diagnostics remain available.