#!/bin/sh
# In the container (Dockerfile): make.sh <the release, by WiiLink's name> <and by the player's>, in WiiLink's folder.
# Each piece knows the next by its hash, so they're made from the last to the first.
set -e
out=/out/rooms/$2
mkdir -p "$out" /out/ini

# WiiLink offers a licence of its own or the GPL, "but not both": here it's the GPL, as this goes into a program under it.
# After it, the licence of the hash function in its first stage
{ cat <<'EOF'
WiiLink WFC Patcher for Wii, changed for Hangouts in December 2026
https://github.com/WiiLink24/wfc-patcher-wii

Copyright (c) 2023-2026 WiiLink
Credit to WiiLink WFC - https://wfc.wiilink.ca

WiiLink makes it available under a licence of its own, or under the GNU General Public License, version 2 or any later
version. Hangouts has chosen the GNU General Public License, version 2 or any later version: GPL-2.0-or-later.txt and
GPL-3.0.txt beside this file. It comes WITHOUT ANY WARRANTY.

Its source, with every change: https://github.com/MrBeanTheOne/Hangouts-Player, in the folder dolphin/rooms.


The hash function in its first stage:

EOF
  sed -n '/^\/\/ Copyright (C) 2005, 2007 Olivier Gay/,/SUCH DAMAGE/s/^\/\/ \{0,1\}//p' stage1/wwfcStage1.cpp; } > /out/LICENSES.txt

cd payload
TZ=UTC touch -d @0 wwfcPayload.cpp # its date is in the payload: the same source, the same files
python3 make-payload.py "-t$1"
cp "binary/payload.$1.bin" "$out/payload"

cd ../stage1
# everything after its header: 12 bytes of magic, 4 of size, 256 for a signature that we don't use
hash=$(tail -c +273 "$out/payload" | sha256sum | cut -c1-64 | sed 's/../0x&,/g; s/,$//')
python3 make-stage1.py "-DPAYLOAD_SHA256=$hash"
{ printf '\001\054'; cat build/stage1.bin; } > "$out/w1"

cd ../patch
python3 make-patch.py "-t$1"
{ printf '# For rooms only: src/dolphin.cpp turns codes on there and nowhere else.\n[Gecko]\n$Hangouts\n'
  cat "build/$1.txt"
  printf '[Gecko_Enabled]\n$Hangouts\n'; } > "/out/ini/$2.ini"
