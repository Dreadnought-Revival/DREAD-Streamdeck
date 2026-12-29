# Dreadnought Chroma logger

`RzChromaSDK64.dll` stands in for Razer's lighting DLL and writes down what
Dreadnought sends to it. It uses no network and drives no hardware. The
[Stream Deck plugin](../streamdeck-plugin/) reads the log.

## Install

1. Close Dreadnought.
2. Copy `RzChromaSDK64.dll` to
   `C:\Program Files (x86)\Steam\steamapps\common\Dreadnought\DreadGame\DreadGame\Binaries\Win64\`
3. Start the game as usual. The log is written to `%LOCALAPPDATA%\DreadChromaLogger\`.

To remove it, close the game and delete `RzChromaSDK64.dll` from that `Win64` folder.

## Notes

- Do not use this together with Razer Synapse / Chroma: the game would load this
  file instead of the real one.
- Only for the `-noeac` Revival setup. Ask the Revival admins if it is allowed.
- Logging stops at 64 MB per game session.

## Build

With MinGW-w64 on Linux or WSL (`sudo apt install gcc-mingw-w64-x86-64`):

```sh
./build.sh
```
