#!/usr/bin/env bash
# SPDX-License-Identifier: APSL-2.0
set -euo pipefail
cd "$(dirname "$0")/.."
: "${ROOT:=/}" "${OUT:=$PWD/build}" "${XNU_SRC:=$OUT/xnu}"
inc=$ROOT/usr/include/efi
lib=$ROOT/usr/lib
out=$OUT/boot
iasl -p "$out/cpu" boot/cpu.asl
test -r "$OUT/xnu-ko/macho.c" || { echo "Run bash boot/build.sh first" >&2; exit 2; }
flags=(-ffreestanding -fno-stack-protector -fno-stack-check -fshort-wchar
       -fpic -mno-red-zone -maccumulate-outgoing-args -DGNU_EFI_USE_MS_ABI
       -fno-builtin -O2 -Wall -Wextra -Werror -I"$inc" -I"$inc/x86_64"
       -I"$OUT/xnu-ko" -I"$XNU_SRC/pexpert")
case ${RX_ENTRY:-fileset} in
    fileset) ;;
    development) flags+=(-DRX_DIAGNOSTIC_KERNEL=1) ;;
    development-fileset) flags+=(-DRX_DIAGNOSTIC_FILESET=1) ;;
    *) echo 'Unknown kernel profile' >&2; exit 2 ;;
esac
cc "${flags[@]}" -c boot/efi.c -o "$out/efi.o"
cc "${flags[@]}" -c boot/compat.S -o "$out/compat.o"
cc "${flags[@]}" -c "$OUT/xnu-ko/macho.c" -o "$out/efi-macho.o"
ld -nostdlib -znocombreloc -T "$lib/elf_x86_64_efi.lds" -shared -Bsymbolic \
    "$lib/crt0-efi-x86_64.o" "$out/"{efi,compat,efi-macho}.o -L"$lib" \
    -lefi -lgnuefi -o "$out/loader.so"
test -z "$(nm -u "$out/loader.so")"
objcopy -j .text -j .sdata -j .data -j .rodata -j .dynamic -j .dynsym -j .rel -j .rela -j .reloc \
    --target=efi-app-x86_64 "$out/loader.so" "$out/BOOTX64.EFI"
if [[ ${RX_ENTRY:-fileset} == fileset ]]; then
    cc "${flags[@]}" -c boot/dispatch.c -o "$out/dispatch.o"
    ld -nostdlib -znocombreloc -T "$lib/elf_x86_64_efi.lds" -shared -Bsymbolic \
        "$lib/crt0-efi-x86_64.o" "$out/dispatch.o" -L"$lib" -lefi -lgnuefi -o "$out/dispatch.so"
    test -z "$(nm -u "$out/dispatch.so")"
    objcopy -j .text -j .sdata -j .data -j .rodata -j .dynamic -j .dynsym -j .rel -j .rela -j .reloc \
        --target=efi-app-x86_64 "$out/dispatch.so" "$out/DISPATCH.EFI"
fi
