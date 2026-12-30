#!/bin/bash
# Own Java/C sources only; no proprietary source or SDK stubs are compiled.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
dev=$(cd "$here/../../.." && pwd)
[[ $# == 1 ]] || { echo "usage: $0 OUT" >&2; exit 2; }
out=$(realpath -m "$1")
ndk=${NDK:-$dev/out/android-ndk/android-ndk-r28c/toolchains/llvm/prebuilt/linux-x86_64}
stock=${STOCK:-$dev/out/fp-survey}
android_jar=${ANDROID_JAR:-$dev/out/tools/android.jar}
ecj=${ECJ:-$dev/out/tools/ecj.jar}
r8=${R8:-$dev/out/tools/r8.jar}
mkdir -p "$out/classes"
for name in aps-sdk-shim aps-worker-loader aps-shared-buffer; do
    sources=("$here/$name.c")
    if [[ $name == aps-worker-loader ]]; then sources+=("$here/aps-worker-buffer.c" "$here/aps-rpc-map-trace.c"); fi
    "$ndk/bin/clang" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
        -std=c11 -O2 -Wall -Wextra -Werror -shared -fPIC \
        -I "${AIDL_TOOLS:-$dev/out/aidl-tools}/media" -I "$here/include" \
        "${sources[@]}" -o "$out/$name.so" -ldl
done
# Compile the existing lab compatibility code against Bionic, never host glibc.
"$ndk/bin/clang" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
    -std=c11 -O2 -Wall -Wextra -Werror -fPIC -c "$here/aps-worker-lifetime.c" \
    -o "$out/aps-worker-lifetime.o"
common=(-std=gnu11 -O2 -Wall -shared -fPIC -nostdlib -fno-stack-protector
        -U_FORTIFY_SOURCE -mno-outline-atomics)
aarch64-linux-gnu-gcc "${common[@]}" "$here/aps-art-shim.c" -o "$out/aps-art-shim.so" \
    -L "$stock/apex-runtime/root/lib64/bionic" -lc -ldl
aarch64-linux-gnu-gcc "${common[@]}" "$here/aps-vendor-shim.c" "$out/aps-worker-lifetime.o" -o "$out/aps-vendor-shim.so" \
    -Wl,-z,global -Wl,--no-as-needed -L "$stock/system/system/lib64" -lbinder_ndk \
    -L "$stock/apex-runtime/root/lib64/bionic" -lc -ldl
if [[ ! -d $out/libcxx ]]; then
    cp -a "$ndk/sysroot/usr/include/c++/v1" "$out/libcxx"
    sed -i 's/#define _LIBCPP_ABI_NAMESPACE __ndk1/#define _LIBCPP_ABI_NAMESPACE __1/' \
        "$out/libcxx/__config_site"
fi
"$ndk/bin/clang++" --target=aarch64-linux-android34 --sysroot="$ndk/sysroot" \
    -std=c++20 -O2 -Wall -Wextra -Werror -shared -fPIC -nostdinc++ -isystem "$out/libcxx" \
    "$here/cam-cxx-shim.cpp" -o "$out/aps-cxx-shim.so" -nostdlib++ \
    -Wl,-z,global -L "$stock/system/system/lib64" -lc++
java -jar "$ecj" -proc:none -source 8 -target 8 -bootclasspath "$android_jar" \
    -d "$out/classes" "$here/ApsSdkProbe.java" "$here/ApsFrameInput.java" "$here/ApsProcessProbe.java" "$here/ApsRawCapture.java"
java -cp "$r8" com.android.tools.r8.D8 --min-api 34 --lib "$android_jar" --output "$out" \
    "$out/classes/org/omarchy/camera/"*.class
python3 - "$out" <<'PY'
import pathlib, sys, zipfile
out = pathlib.Path(sys.argv[1])
with zipfile.ZipFile(out / 'aps-sdk-probe.jar', 'w') as jar:
    info = zipfile.ZipInfo('classes.dex')
    # Align the uncompressed dex payload to 4 bytes, as ART expects.
    padding = (-(30 + len(info.filename))) % 4
    if padding:
        info.extra = b'\xfe\xca' + padding.to_bytes(2, 'little') + bytes(padding)
    jar.writestr(info, (out / 'classes.dex').read_bytes())
PY
printf 'built %s/aps-sdk-probe.jar and standalone worker shims\n' "$out"
