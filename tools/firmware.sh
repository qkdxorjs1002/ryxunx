#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-2.0-only
# Download signed Debian 13 package indexes and verify package hashes.
# No installation, host driver changes, maintainer scripts or apt sources
# in /etc. Firmware and its licensing files stay in the local lab.
set -euo pipefail
umask 077
unset LD_LIBRARY_PATH PYTHONPATH
export PATH=/usr/bin:/usr/sbin:/bin:/sbin LC_ALL=C
source /etc/os-release
[[ $EUID != 0 && $ID == debian && $VERSION_ID == 13 && $(uname -m) == x86_64 ]] ||
    { echo 'Use the unprivileged Debian 13 lab user.' >&2; exit 2; }
lab=${RX_LAB:-$HOME/ryxunx-lab}
[[ $lab == "$HOME/"* && $lab =~ ^/[a-zA-Z0-9_/.-]+$ && $(realpath "$lab") == "$lab" &&
   -d "$lab/sysroot" ]] || { echo 'Set up the Debian VM lab first.' >&2; exit 2; }
dest="$lab/firmware"
if [[ -e $dest || -L $dest ]]; then
    [[ ! -L $dest && -d $dest && -f $dest/SHA256SUMS && -f $dest/packages.txt ]] ||
        { echo 'Unexpected existing firmware directory' >&2; exit 1; }
    (cd "$dest" && sha256sum --quiet -c SHA256SUMS && cat packages.txt)
    echo "RX PASS cached firmware verified"
    exit 0
fi
work=$(mktemp -d "$lab/firmware-stage.XXXXXX")
cd "$work"
mkdir -p lists/partial archives/partial payload
keyring=/usr/share/keyrings/debian-archive-keyring.gpg
test -s "$keyring"
printf 'deb [signed-by=%s] https://deb.debian.org/debian trixie non-free-firmware\n' "$keyring" > firmware.list
options=(-o Dir::Etc::sourcelist="$work/firmware.list" -o Dir::Etc::sourceparts=-
    -o Dir::State::lists="$work/lists" -o Dir::Cache="$work" -o Dir::Cache::archives="$work/archives"
    -o Acquire::Languages=none -o Acquire::Retries=3 -o Acquire::https::Timeout=40
    -o Acquire::AllowInsecureRepositories=false -o APT::Get::AllowUnauthenticated=false
    -o APT::Update::Error-Mode=any -o Debug::NoLocking=1)
apt-get "${options[@]}" update
packages=(firmware-amd-graphics firmware-iwlwifi firmware-realtek)
apt-get "${options[@]}" download "${packages[@]}"
for package in "${packages[@]}"; do
    archives=("$work"/"${package}"_*_all.deb)
    [[ ${#archives[@]} == 1 && -f ${archives[0]} ]]
    archive=${archives[0]}
    [[ $(dpkg-deb -f "$archive" Package) == "$package" ]]
    printf '%s %s\n' "$package" "$(dpkg-deb -f "$archive" Version)" >> payload/packages.txt
    dpkg-deb -x "$archive" payload
    test -s "payload/usr/share/doc/$package/copyright"
done
cd payload
find usr -type f -print0 | sort -z | xargs -0 sha256sum > SHA256SUMS
sha256sum packages.txt >> SHA256SUMS
sha256sum --quiet -c SHA256SUMS
cat packages.txt
cd ..
mv -Tn payload "$dest"
test ! -e payload
echo 'RX PASS firmware files extracted in private lab only'
