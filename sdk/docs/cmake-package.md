# OpenLoader CMake Package

The SDK ships a CMake package under `sdk/cmake/`. Point `CMAKE_PREFIX_PATH` at the `sdk/`
directory and use `find_package`:

```cmake
cmake_minimum_required(VERSION 3.25)
project(my_plugin LANGUAGES CXX)

find_package(OpenLoader REQUIRED)
openloader_add_plugin(my_plugin main.cpp)
```

## Targets

| Target | Type | What it provides |
|---|---|---|
| `OpenLoader::Headers` | INTERFACE | The `sdk/include` directory on the include path |

## Functions

### openloader_add_plugin(target sources...)

Creates a shared-library target with the correct language standards (C11 / C++20), links
`OpenLoader::Headers`, removes the `lib` prefix and sets the platform suffix (`.dll` on
Windows, `.so` elsewhere).

## Out-of-tree builds

Copy `sdk/` to your project or install it somewhere, then:

```
cmake -B build -DCMAKE_PREFIX_PATH=/path/to/sdk
```
