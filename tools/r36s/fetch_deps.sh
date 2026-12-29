#!/bin/bash
# Downloads and builds what the R36S build needs, into one folder: fetch_deps.sh DIR
#   DIR/sysroot (Debian 11 arm64: glibc 2.31, GCC 10; SDL2 2.32.4), DIR/ffmpeg-r36s, DIR/glslang, DIR/vulkan-headers, DIR/malisx2
# Every download is checked against its SHA-256. Needs clang-18, lld-18, llvm-18, cmake, make, curl, dpkg-deb.
set -euo pipefail
[ $# = 1 ] || { echo "usage: $0 DIR" >&2; exit 2; }
mkdir -p "$1"; D=$(cd "$1" && pwd); J=$(nproc)
mkdir -p "$D/dl"

get() {      # get SHA256 URL
    local f="$D/dl/${2##*/}"
    if [ ! -f "$f" ] || ! echo "$1  $f" | sha256sum -c --quiet >/dev/null 2>&1; then
        curl -fsSL --retry 5 --retry-all-errors -o "$f" "$2"
        echo "$1  $f" | sha256sum -c --quiet
    fi
}

# --- sysroot
DEB=http://archive.debian.org/debian/pool/main
SDL=https://snapshot.debian.org/archive/debian/20250501T000000Z/pool/main/libs/libsdl2
S="$D/sysroot"; rm -rf "$S"; mkdir -p "$S"
while read -r sum url; do
    get "$sum" "$url"
    dpkg-deb -x "$D/dl/${url##*/}" "$S"
done <<EOF
80fc73d339ada2e194175afe83cd89014565242153b6e3c2128849d8817da367 $DEB/g/gcc-10/libgcc-10-dev_10.2.1-6_arm64.deb
e2fcdb378d3c1ad1bcb64d4fb6b37aab44011152beca12a4944f435a2582df1f $DEB/g/gcc-10/libgcc-s1_10.2.1-6_arm64.deb
cee7ca63613b50a8a51cc670db385c7e6d1181b72c94148fc8b7992e4570782d $DEB/g/gcc-10/libstdc++-10-dev_10.2.1-6_arm64.deb
7869aa540cc46e9f3d4267d5bde2af0e5b429a820c1d6f1a4cfccfe788c31890 $DEB/g/gcc-10/libstdc++6_10.2.1-6_arm64.deb
baaa9aa184e2f21738c5819055e6740cc5b22f198e3f416e33f82b40ff6933d8 $DEB/g/glibc/libc6_2.31-13+deb11u11_arm64.deb
28d478134722dcd4b0bd2045a199301d18713bf95947b9fce66634e7aeacab2e $DEB/g/glibc/libc6-dev_2.31-13+deb11u11_arm64.deb
8b6374a64412d33eac61d74f77b8f932da4b8a707ea8a614791e2a35b8917618 $DEB/l/linux/linux-libc-dev_5.10.223-1_arm64.deb
e2ad8f861b423620dd202ee6dbd1f79ff09e427656d84b395cb19ff43cc77f2d $DEB/libg/libglvnd/libegl-dev_1.3.2-1_arm64.deb
4b531a79399010d3377ce9b6094c8f5f3508bd18ea5b32008a6a1ec16e019a81 $DEB/libg/libglvnd/libegl1_1.3.2-1_arm64.deb
8fd9943bd37d02e0ef9e8983d880fe71aa171f2973c2c19d9fc5d9492bc13fe8 $DEB/libg/libglvnd/libgles-dev_1.3.2-1_arm64.deb
cb40f975a9bf6916bb435378a1bdab4f2aec93ef4df91c7f2708900c84211e7d $DEB/libg/libglvnd/libgl-dev_1.3.2-1_arm64.deb
ae3fda1556b677519ff13d43295d7df678d3a9c39a21042e87d9255de1bc78b6 $DEB/libg/libglvnd/libgles2_1.3.2-1_arm64.deb
5d7a05a966d1df43ca440245dfc7e18a51fc974f665441fc87180a605a0481d9 $DEB/libg/libglvnd/libglvnd0_1.3.2-1_arm64.deb
6312ccbc29645ac5cc9dde9f9ed8bd5c85a0233690c270c83c963b49f8cd49d5 $SDL/libsdl2-2.0-0_2.32.4+dfsg-1_arm64.deb
7def114ccf8fcbb67a2a326e7090ec0aa50074269e4e2108a23cf3328a3abc47 $SDL/libsdl2-dev_2.32.4+dfsg-1_arm64.deb
EOF
# the packages' absolute links (/lib/...) must stay inside the sysroot
find "$S" -type l -lname '/*' | while read -r l; do ln -sfn "$S$(readlink "$l")" "$l"; done

# --- FFmpeg: WMA v2 decoder and ASF demuxer only
get 8c3850283eb25fa026482078a04051e0be17347b09ef81a0849bec15a96e002e https://ffmpeg.org/releases/ffmpeg-9.0.2.tar.xz
rm -rf "$D/src" "$D/ffmpeg-r36s" "$D/glslang" "$D/vulkan-headers" "$D/malisx2"; mkdir -p "$D/src/ffobj" "$D/glslang" "$D/vulkan-headers" "$D/malisx2"
tar xf "$D/dl/ffmpeg-9.0.2.tar.xz" -C "$D/src"
(   cd "$D/src/ffobj"
    ../ffmpeg-9.0.2/configure --prefix="$D/ffmpeg-r36s" --disable-everything --disable-programs --disable-doc --disable-network \
        --disable-autodetect --disable-avdevice --disable-swscale --disable-avfilter --disable-swresample --enable-decoder=wmav2 \
        --enable-demuxer=asf --enable-protocol=file --enable-static --disable-shared --enable-small --disable-debug \
        --enable-cross-compile --arch=aarch64 --target-os=linux --cc=clang-18 --ar=llvm-ar-18 --ranlib=llvm-ranlib-18 --nm=llvm-nm-18 \
        --sysroot="$S" --extra-cflags='--target=aarch64-linux-gnu -mcpu=cortex-a35 -O2' \
        --extra-ldflags='--target=aarch64-linux-gnu -fuse-ld=lld' --enable-pthreads >/dev/null
    make -j"$J" >/dev/null; make install >/dev/null )

# --- glslang (GLSL -> SPIR-V, for the optional Vulkan renderer)
get b16c78e7604b9be9f546ee35ad8b6db6f39bbbbfb19e8d038b6fe2ea5bba4ff4 https://github.com/KhronosGroup/glslang/archive/refs/tags/15.4.0.tar.gz
tar xf "$D/dl/15.4.0.tar.gz" -C "$D/glslang"
cat > "$D/glslang/aarch64.cmake" <<EOF
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_SYSROOT $S)
set(CMAKE_C_COMPILER clang-18)
set(CMAKE_CXX_COMPILER clang++-18)
set(CMAKE_C_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_CXX_COMPILER_TARGET aarch64-linux-gnu)
set(CMAKE_C_FLAGS_INIT "-mcpu=cortex-a35 -fPIC")
set(CMAKE_CXX_FLAGS_INIT "-mcpu=cortex-a35 -fPIC")
set(CMAKE_EXE_LINKER_FLAGS_INIT "-fuse-ld=lld")
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
EOF
cmake -S "$D/glslang/glslang-15.4.0" -B "$D/glslang/build" -DCMAKE_TOOLCHAIN_FILE="$D/glslang/aarch64.cmake" -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="$D/glslang/install" -DCMAKE_INSTALL_LIBDIR=lib -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=OFF -DENABLE_HLSL=OFF \
    -DENABLE_GLSLANG_BINARIES=OFF -DGLSLANG_TESTS=OFF >/dev/null
cmake --build "$D/glslang/build" -j "$J" --target install >/dev/null

# --- Vulkan headers and the MaliSX2 driver (its official release)
get 7c1874f9186d9e7d5245e279cdccaa77a66ed8f52871b428630aeb771dc7623c https://github.com/KhronosGroup/Vulkan-Headers/archive/refs/tags/v1.4.321.tar.gz
tar xf "$D/dl/v1.4.321.tar.gz" -C "$D/vulkan-headers" --strip-components=1
get a73f1a32c931a535f2b0eb22dcd07bbaf248564bde7541be24b7333a56cfdd33 https://github.com/bmdhacks/malisx2/releases/download/v0.6.1/malisx2-0.6.1-aarch64.tar.gz
tar xf "$D/dl/malisx2-0.6.1-aarch64.tar.gz" -C "$D/malisx2" --strip-components=2
rm -rf "$D/src"
echo "ok: $D"
