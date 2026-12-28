# Light Task Manager

A small task manager for Windows and Linux, written in C++ with [FLTK](https://www.fltk.org).
The Windows version is a single `.exe` under 1 MB, with no installer and no runtime to install.

## Features

- **Processes:** name, PID, CPU, memory, status and user. Search, sort, end a task or its whole process tree, open the file location.
- **Performance:** CPU, memory and GPU graphs, with the name of each part.
- **Network:** download and upload speed, data used, adapter name and link speed.
- **Startup:** enable or disable programs that start with your computer.
- **Dark mode:** remembered between launches.

## Download (Windows)

Get `TaskManager.exe` from the **Releases** page and run it.

The program is not code-signed, so Windows may show a warning the first time.
Run it as administrator to manage other users' processes and "All users" startup entries.

## Build from source

### Linux (Ubuntu, Debian, Mint)

```sh
sudo apt install g++ cmake libfltk1.3-dev
cmake -S . -B build
cmake --build build
./build/TaskManager
```

### Windows (MSYS2, UCRT64 terminal)

```sh
pacman -S mingw-w64-ucrt-x86_64-{gcc,cmake,ninja,fltk}
cmake -S . -B build -G Ninja
cmake --build build
```

## Keyboard shortcuts

| Key | Action |
|---|---|
| `Ctrl+F` | Search |
| `Esc` | Clear search |
| `F5` | Refresh |
| `Delete` | End the selected task |

## Limitations

- GPU usage on Windows needs Windows 10 version 1709 or newer.
- On Linux, GPU usage works with AMD cards and NVIDIA's driver, not Intel graphics.
- On Linux, the RAM part name is shown only when run as root.
- The Startup tab does not list Microsoft Store apps, scheduled tasks or Linux system services.
- Network figures are totals per adapter, not per program.

## Warning

Ending system processes can crash your computer or lose unsaved work. Use at your own risk.

## Credits

This program is based in part on the work of the [FLTK project](https://www.fltk.org).
