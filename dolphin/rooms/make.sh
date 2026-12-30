#!/bin/sh
# In the container (Dockerfile): make.sh <the release, by WiiLink's name> <and by the player's>, in WiiLink's folder.
# Each piece knows the next by its hash, so they're made from the last to the first.
set -e
out=/out/rooms/$2
mkdir -p "$out" /out/ini

# WiiLink's licence, and that of the hash function in its first stage
{ cat LICENSE; printf '\n\n'; sed -n '/^\/\/ Copyright (C) 2005, 2007 Olivier Gay/,/SUCH DAMAGE/s/^\/\/ \{0,1\}//p' stage1/wwfcStage1.cpp; } > /out/LICENSES.txt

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
