# Third-party source used by the native build

- nlohmann/json 3.11.3, single header and MIT license. Upstream tag: https://github.com/nlohmann/json/tree/v3.11.3
- miniz 3.0.2, ZIP and compression sources and upstream license. Upstream tag: https://github.com/richgel999/miniz/tree/3.0.2

The build compiles these exact copies offline. CMake supplies an empty
`miniz_export.h` because miniz is linked privately into the launcher.