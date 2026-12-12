#!/bin/bash
set -eu
cd "$(dirname "$0")"
ndk="$HOME/Android/Sdk/ndk/29.0.14206865/toolchains/llvm/prebuilt/linux-x86_64"
cc -O3 -ffast-math detect.c -lm -o testpc
sys=$PWD/sysroot
lib=$sys/usr/lib/arm-linux-gnueabihf
arm=(clang --target=armv7-linux-gnueabihf -march=armv7-a -mfpu=neon-vfpv4 -mfloat-abi=hard -O3 -ffast-math -fuse-ld="$ndk/bin/ld.lld" -nostdlib -Wl,-s)
rt=$ndk/lib/clang/21/lib/linux/libclang_rt.builtins-arm-android.a
"${arm[@]}" --sysroot="$sys" -idirafter "$ndk/sysroot/usr/include/arm-linux-androideabi" -idirafter "$ndk/sysroot/usr/include" -I"$sys/usr/include/arm-linux-gnueabihf" -fPIE -pie -Wl,--dynamic-linker=/lib/ld-linux-armhf.so.3 "$lib/Scrt1.o" "$lib/crti.o" detect.c "$sys/lib/libm.so.6" "$sys/lib/libc.so.6" "$lib/libc_nonshared.a" "$sys/lib/ld-linux-armhf.so.3" "$rt" "$lib/crtn.o" -o detect
"${arm[@]}" --sysroot="$sys" -idirafter "$ndk/sysroot/usr/include/arm-linux-androideabi" -idirafter "$ndk/sysroot/usr/include" -I"$sys/usr/include/arm-linux-gnueabihf" -fPIE -pie -Wl,--dynamic-linker=/lib/ld-linux-armhf.so.3 "$lib/Scrt1.o" "$lib/crti.o" display.c "$sys/lib/libm.so.6" "$sys/lib/libc.so.6" "$lib/libc_nonshared.a" "$sys/lib/ld-linux-armhf.so.3" "$rt" "$lib/crtn.o" -o display
"${arm[@]}" --sysroot="$sys" -idirafter "$ndk/sysroot/usr/include/arm-linux-androideabi" -idirafter "$ndk/sysroot/usr/include" -I"$sys/usr/include/arm-linux-gnueabihf" -fPIE -pie -Wl,--dynamic-linker=/lib/ld-linux-armhf.so.3 "$lib/Scrt1.o" "$lib/crti.o" button.c "$sys/lib/libm.so.6" "$sys/lib/libc.so.6" "$lib/libc_nonshared.a" "$sys/lib/ld-linux-armhf.so.3" "$rt" "$lib/crtn.o" -o button
"${arm[@]}" -fPIC -ffreestanding -shared -fno-fast-math vqe_tap.c "$rt" -o vqe_tap.so
