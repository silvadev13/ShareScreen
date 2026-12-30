# ShareScreen

Shows the screen of an Android phone on another device, with as little delay as possible. The phone
sends; the receiver can be another phone, a TV (Fire TV, Android TV) or a computer running Windows or
Linux.

- **Over the network**: both on the same Wi-Fi. The phone shows up on the receiver by itself.
- **Over a USB cable or wireless debugging** (computers): with
  [adb](https://developer.android.com/tools/releases/platform-tools) installed, or placed next to the
  program. No code needed.
- **30, 60, 90, 120 fps or unlimited**, which follows the screen. When the network struggles, image
  quality drops, not the frame rate.
- The delay really measured is shown over the image, or in the window title.

The app itself is in Portuguese.

## Usage

1. On the phone whose screen you want to show: **Transmitir** (send), pick the frame rate and the
   resolution, and tap **Transmitir a tela**. A 6-digit code appears.
2. On the other device: **Receber** (receive), tap the phone in the list and type the code. TVs open
   straight on this list and work with the remote control.

If the phone is not in the list (some routers isolate devices), type the IP address it shows.

**USB cable to a computer:** turn on USB debugging in the developer options, plug the cable in and
authorize the computer on the phone's screen.

**Wireless debugging with a computer:** in the developer options, open *Wireless debugging* and *Pair
device with pairing code*. Type the address and code from that screen into ShareScreen. Once paired,
connect with the address from the previous screen: the port is a different one.

**USB cable between two phones:** turn on *USB tethering* on one of them. The cable becomes a network,
and the rest works as on Wi-Fi.

In the computer's window, F11 toggles full screen and Esc closes it.

## Delay

The path is: capture, the phone's H.264 encoder, network, decoder and screen. Every queue along it was
removed or limited:

- a new frame replaces the one not shown yet, instead of waiting behind it;
- the encoder waits for the network, instead of piling up old frames in the system;
- no B-frames, and the stream says so, so decoders do not hold frames back to reorder them;
- codecs and Wi-Fi run in their low-latency modes, and video goes in the Wi-Fi priority queue;
- the image is never encoded larger than the receiver can show it;
- on computers, the image does not wait for vsync.

The receiver breaks the delay down, for example `38 ms · 60 fps · 8.0 Mb/s · codificar 18 + rede 6 +
mostrar 14`:

| Part | What it is | If it is the largest |
| --- | --- | --- |
| `codificar` (encode) | capture and encoding on the phone | use 720p, or a lower frame rate |
| `rede` (network) | the trip to the receiver | use a cable or 5/6 GHz Wi-Fi, with the receiver wired to the router |
| `mostrar` (show) | decoding, until the frame is handed to the screen | use 720p; on a TV, turn on game mode |

It does not include the time the panel takes to light up. A phone's encoder alone usually takes several
milliseconds, so 0 ms is not possible.

## Security

On the network the image is encrypted (X25519, Argon2 and XChaCha20-Poly1305, from
[Monocypher](https://monocypher.org)) and only opens with the code, which is new for every session and
changes after 5 wrong attempts. Over adb, adb itself does the protecting.

## Building

```bash
./build.sh
```

On Termux it produces `dist/ShareScreen.apk`. On x86-64 Linux it also produces the Linux and Windows
executables; for just one, `./build.sh apk`, `linux` or `windows`. Whatever is missing (SDK, NDK, VApk,
FFmpeg) is downloaded to `~/.cache/sharescreen`: about 1 GB the first time. Termux must be 64-bit.

The `.apk` is put together by [VApk](https://github.com/trindadedev13/vapk) and contains arm64-v8a,
armeabi-v7a, x86_64 and x86. The first build creates `sharescreen.keystore`: keep that file, because
Android only updates an app signed with the same key.

| | |
| --- | --- |
| Android | 8 or newer. Sending needs Vulkan; without it the app only receives |
| Fire TV | Fire OS 7 or newer, receiving only |
| Windows | 10 or newer, 64-bit, with Vulkan and OpenGL 2.1 |
| Linux | x86-64, glibc 2.38 (Ubuntu 24.04), X11 or Wayland, with Vulkan and OpenGL 2.1 |

## Code

| Where | What |
| --- | --- |
| `src/main.c` | the interface, with [VulkUI](https://github.com/trindadedev13/VulkUI) |
| `java/.../TvActivity.java` | the interface for TVs, which mostly lack Vulkan |
| `src/link.c` | sockets, handshake and encrypted messages |
| `src/serve.c`, `src/receive.c` | the two sides of the connection |
| `src/video.c` | frame size and H.264 header |
| `src/discover.c`, `src/adb.c` | find the devices |
| `src/android.c`, `java/` | capture, encoding and decoding on Android |
| `src/desktop.c` | decoding and the image window on computers |

## Limits

Video only, no sound. One receiver at a time. Computers and TVs only receive. Screens protected by
Android (banking apps, movies) show up black.

## License

[GPLv3](LICENSE), the same as VulkUI. The computer executables include FFmpeg's H.264 decoder (LGPL
2.1).
