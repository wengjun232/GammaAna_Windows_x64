#!/usr/bin/env bash
# 生成 C 库交付压缩包与 SHA256 校验文件。版本号取自公开头文件。

set -euo pipefail

ROOT=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)
VER=$(sed -n 's/^#define SP_VERSION_STRING "\(.*\)"/\1/p' "$ROOT/include/specpipe.h" | head -1)
if [ -z "$VER" ]; then
    echo "无法从 include/specpipe.h 读取版本" >&2
    exit 1
fi

NAME="specpipe-c-$VER"
DIST="$ROOT/dist"
STAGE=$(mktemp -d)
trap 'rm -rf "$STAGE"' EXIT

mkdir -p "$DIST" "$STAGE/$NAME"
for item in CMakeLists.txt DELIVERY.md cmake include src single examples tests tools; do
    cp -a "$ROOT/$item" "$STAGE/$NAME/"
done

find "$STAGE/$NAME" -type d -name __pycache__ -prune -exec rm -rf {} +
find "$STAGE/$NAME" -type f -name '*.pyc' -delete
find "$STAGE/$NAME" -type f -name '*.bin' -delete
find "$STAGE/$NAME" -type d \( -name build -o -name dist -o -name b \) \
     -prune -exec rm -rf {} +

tar -czf "$DIST/$NAME.tar.gz" -C "$STAGE" "$NAME"
(cd "$DIST" && sha256sum "$NAME.tar.gz" > SHA256SUMS)

echo "交付包 $DIST/$NAME.tar.gz"
echo "校验文件 $DIST/SHA256SUMS"
echo "包内文件数 $(tar -tzf "$DIST/$NAME.tar.gz" | grep -vc '/$')"
echo "包大小 $(du -h "$DIST/$NAME.tar.gz" | cut -f1)"
