#!/bin/bash
# Builds the first-run ISO installer (static, aarch64): build_installer.sh OUTPUT
set -e
S=${B3_SYSROOT:-$HOME/bo3vita-r36s/sysroot}
"${B3_CLANG:-clang-18}" --target=aarch64-linux-gnu --sysroot="$S" -mcpu=cortex-a35 -O2 -Wall -Wextra -static -fuse-ld=lld -s -o "$1" "$(dirname "$0")/xiso_install.c"
