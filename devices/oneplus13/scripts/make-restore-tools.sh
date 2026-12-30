#!/bin/bash
# make-restore-tools.sh BACKUP.tar.zst OUTDIR: pull mkfs.ext4, fsck.ext4, GNU
# tar, zstd and their shared libraries out of a native root backup, for the
# busybox-only RAM probe shell (probe 17), which runs them through the bundled
# loader:  L=/tmp/rt/usr/lib; $L/ld-linux-aarch64.so.1 --library-path $L BIN
# The backup is made on the running phone with
#   tar --xattrs --xattrs-include='*' --acls --numeric-owner --one-file-system -cpf - . | zstd
# Restoring (docs/recovery.md, "Root backup and restore"): recreate the ext4
# with the original options, label and UUID, then stream the backup in over
# busybox nc (the laptop's firewall blocks inbound connections to it).
set -euo pipefail
B=$(realpath "$1")
T=$2
rm -rf "$T"; mkdir -p "$T"; cd "$T"
get() { zstd -dc "$B" | tar -xf - "$@"; }
# mkfs.ext4 and fsck.ext4 are hard links inside the archive; extract the whole
# family so tar can create them
get ./usr/bin/mke2fs ./usr/bin/mkfs.ext2 ./usr/bin/mkfs.ext3 ./usr/bin/mkfs.ext4 ./usr/bin/e2fsck ./usr/bin/fsck.ext2 ./usr/bin/fsck.ext3 ./usr/bin/fsck.ext4 ./usr/bin/tar ./usr/bin/zstd ./etc/mke2fs.conf ./usr/lib/ld-linux-aarch64.so.1
for round in 1 2 3 4 5; do
    mapfile -t need < <(for f in usr/bin/* usr/lib/*.so*; do aarch64-linux-gnu-readelf -d "$f" 2>/dev/null | sed -n 's/.*NEEDED.*\[\(.*\)\]/\1/p'; done | sort -u)
    miss=()
    for n in "${need[@]}"; do [[ -e usr/lib/$n ]] || miss+=("./usr/lib/$n"); done
    (( ${#miss[@]} )) || break
    echo "round $round: ${miss[*]}"
    get "${miss[@]}"
    # follow symlinks to their targets
    for l in usr/lib/*; do
        [[ -L $l ]] || continue
        t=$(readlink "$l"); [[ -e usr/lib/$t ]] || get "./usr/lib/$t"
    done
done
ls -la usr/bin usr/lib; du -sh .
