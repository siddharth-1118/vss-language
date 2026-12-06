# Installing & Building VSS

## Quick Install (No Compiler Required)

### macOS & Linux (Homebrew)
```sh
brew install siddharth-1118/vss/vss
```
Or tap once and install:
```sh
brew tap siddharth-1118/vss
brew install vss
```

### Windows / macOS / Linux (Upgrade Globally)
```sh
vss upgrade
```

## Prerequisites (Building from Source)
- **Windows:** MinGW-w64 / TDM-GCC (`gcc`) or MSVC (`cl.exe` + `nmake`).
- **Linux / macOS:** GCC or Clang (`cc`), `make`, `pthread`, `dl`.

## Building from Source

### Windows (GCC / TDM-GCC)
```powershell
cd vss
gcc -std=c99 -O2 -Wall -Wextra -Iinclude src/*.c -o ..\vss.exe -lws2_32 -lshell32
```
*(Omit `src/explorer.c`? No, include all `src/*.c`.)*

### Windows (MSVC)
```bat
cd vss
nmake /f Makefile.win
```

### Linux / macOS
```sh
cd vss
make
sudo make install   # installs to /usr/local/bin/vss
```

## Verifying Installation
```sh
vss version
vss doctor
vss test
```
