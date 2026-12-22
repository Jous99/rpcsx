# Compilar

[English](../en/building.md) | **Español**

Compilar es convertir el código fuente en el programa `rpcsx`. Solo hace falta
hacerlo la primera vez y cada vez que cambie el código.

## Requisitos

- **Procesador:** x86-64. El código de la consola se ejecuta directamente en
  él, así que no sirven los ARM.
- **Tarjeta gráfica:** con Vulkan 1.3 y estas extensiones:
  `VK_EXT_shader_object`, `VK_EXT_separate_stencil_usage`,
  `VK_KHR_synchronization2`, `VK_KHR_dynamic_rendering` y `VK_KHR_swapchain`.
  `VK_KHR_fragment_shader_barycentric` es opcional.
- **Memoria:** se recomiendan 16 GB.

| Sistema | Herramientas |
|---|---|
| Windows | Visual Studio 2026 con «Desarrollo para el escritorio con C++» y «Herramientas de Clang de C++ para Windows», CMake 3.20 o posterior y Ninja |
| Linux | GCC 14 o posterior, CMake 3.20 o posterior y Ninja |

El código usa extensiones de GCC y Clang, por eso en Windows se compila con
Clang y no con el compilador `cl` de Microsoft.

## Descargar el código

El proyecto usa submódulos: otros repositorios que van dentro de este. Sus
direcciones son relativas a GitHub, así que al clonar desde otro servidor hay
que indicarles dónde están. En Windows, usa Git Bash:

```bash
git clone <dirección-de-este-repositorio> rpcsx
cd rpcsx
git config submodule.3rdparty/llvm/llvm.update none   # grande y no hace falta
git submodule init
for name in $(git config -f .gitmodules --get-regexp 'submodule\..*\.url' \
              | awk '{print $1}' | sed 's/^submodule\.//; s/\.url$//'); do
  rel=$(git config -f .gitmodules "submodule.$name.url")
  case "$rel" in ../../*) git config "submodule.$name.url" "https://github.com/${rel#../../}";; esac
done
git submodule update --init --recursive --depth 1
```

## Compilar en Windows

Abre **x64 Native Tools Command Prompt for VS**, que deja listas las
herramientas de Visual Studio, ve a la carpeta del proyecto y ejecuta:

```bat
cmake -B build-windows -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_C_COMPILER=clang -DCMAKE_CXX_COMPILER=clang++
cmake --build build-windows --target rpcsx
```

El primer comando prepara la compilación y el segundo la hace. El programa
queda en `build-windows\bin\rpcsx.exe`.

- **Usa `--target rpcsx`.** Sin eso se intentan compilar partes que todavía no
  funcionan en Windows.
- **Cierra el emulador antes de compilar.** Windows no deja reemplazar un
  programa abierto y aparece «permission denied».
- **Si falta memoria,** añade `-j 2` para hacer menos cosas a la vez.
- FFmpeg no se compila en Windows.

### Lanzador para Windows

`tools/launcher-windows` es una ventana con aspecto de consola para abrir el
emulador sin escribir comandos. Se maneja con el teclado (flechas, Intro, `S`
para los ajustes y Esc) o con un mando XInput.

![Lanzador de RPCSX](../../tools/launcher-windows/screenshot.png)

Necesita el SDK de .NET 8:

```powershell
dotnet build tools/launcher-windows -c Release
```

Después abre
`tools/launcher-windows/bin/Release/net8.0-windows/rpcsx-launcher.exe`.
Encuentra solo el `rpcsx.exe` de `build-windows/bin`. En sus ajustes se eligen
la carpeta del firmware y las de los juegos extraídos (cada una con `eboot.bin`
y `sce_sys/param.sfo`). Los ajustes se guardan en
`%APPDATA%\rpcsx-launcher\settings.json`.

## Compilar en Linux

Dependencias en Debian y Ubuntu:

```bash
sudo apt install -y cmake ninja-build build-essential g++-14 pkgconf nasm \
  libunwind-dev libsox-dev libasound2-dev libasound2-plugins libudev-dev \
  libvulkan-dev vulkan-tools \
  libxcb1-dev libx11-dev libwayland-dev libxkbcommon-dev libxrandr-dev \
  libxinerama-dev libxcursor-dev libxi-dev libxext-dev
```

Las guías originales de RPCSX dan estas listas, sin comprobar en este fork:

```bash
# Fedora
sudo dnf install cmake libunwind-devel gcc-c++ gcc sox-devel alsa-lib-devel nasm
# Arch
sudo pacman -S libunwind sox git cmake alsa-lib nasm
```

Compilar:

```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_CXX_COMPILER=g++-14
cmake --build build -j"$(nproc)"
```

Los programas quedan en `build/bin/`: `rpcsx`, `unself` y `gcn-shader-tool`. Al
preparar la compilación se descarga LLVM ya compilado; con `-DBUILD_LLVM=ON` se
compila desde el submódulo.

Siguiente paso: [firmware y arranque](firmware-and-running.md).
