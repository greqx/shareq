# ShareQ

Drop a file onto the exe (or run `shareq.exe file.zip`) and it starts an http server, prints a qr code with the link and waits.<br>A phone on the same network scans the code, opens the page and downloads the file.

## Build

Windows:

```
g++ -std=c++17 -O2 -static -o shareq.exe src/main.cpp src/qr.cpp src/net.cpp -lws2_32 -lshell32
```

Linux and macOS: the same files, without `-lws2_32 -lshell32` and without `-static`.

Static linux binary from Windows with Zig:

```
zig c++ -target x86_64-linux-musl -std=c++17 -O2 -s -o shareq-linux src/main.cpp src/qr.cpp src/net.cpp
```

For ARM (servers, Raspberry Pi) use `aarch64-linux-musl` instead of `x86_64-linux-musl`. Zig is a zip from ziglang.org.

## Usage

```
shareq.exe
shareq.exe file.zip
shareq.exe a.zip b.mp4
shareq.exe --port 9000 file.zip
```

| option      | what it does                                                                       |
| ----------- | ---------------------------------------------------------------------------------- |
| `--port N`  | port to listen on, 8080 by default, a busy one is replaced with a random free port |
| `--host IP` | address for the link, when the wrong interface is picked                           |
| `--ascii`   | qr from `#` instead of unicode blocks                                              |
| `--no-qr`   | link only, no code                                                                 |

The first run on Windows triggers a firewall prompt, access on private networks is what it needs. If the link does not open from the phone, the output has an `other addresses` line: pass one of those through `--host`.
