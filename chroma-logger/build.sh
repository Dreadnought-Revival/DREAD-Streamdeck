#!/bin/sh
# Rebuild with MinGW-w64 (from WSL/Linux).
set -e
cd "$(dirname "$0")"
x86_64-w64-mingw32-gcc -shared -O2 -Wall -Wextra -static-libgcc -s \
    -Wl,--dynamicbase,--nxcompat,--high-entropy-va \
    -o RzChromaSDK64.dll chroma_logger.c match.c state.c binds.c RzChromaSDK64.def
