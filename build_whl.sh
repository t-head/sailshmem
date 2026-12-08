#!/usr/bin/env bash
set -e
#set -x

if [[ ! -d build ]]; then
    echo "Error: build directory does not exist. Please build first"
    exit 1
fi

echo "Begin to build wheel for sailSHMEM"

TEMP_DIR=".wheel-tmp"
OUTPUT_DIR="dist"

extract_var() {
    local key="$1"
    grep "^$key :=" version.txt | awk '{print $3}'
}
NVSHMEM_MAJOR=$(extract_var "NVSHMEM_MAJOR")
NVSHMEM_MINOR=$(extract_var "NVSHMEM_MINOR")
NVSHMEM_PATCH=$(extract_var "NVSHMEM_PATCH")
VERSION="$NVSHMEM_MAJOR.$NVSHMEM_MINOR.$NVSHMEM_PATCH"
WHL_NAME="sailSHMEM_${VERSION}.whl"

rm -rf "$TEMP_DIR" "$OUTPUT_DIR"
mkdir -p "$TEMP_DIR/sailSHMEM"
mkdir -p "$OUTPUT_DIR"

cp -r build/src/lib "$TEMP_DIR/sailSHMEM/"
cp -r build/src/include "$TEMP_DIR/sailSHMEM/"
if [[ -f "envsetup.sh" ]]; then
    cp "envsetup.sh" "$TEMP_DIR/sailSHMEM"
fi

echo "__path__ = __import__('pkgutil').extend_path(__path__, __name__)" > "$TEMP_DIR/__init__.py"
touch "$TEMP_DIR/sailSHMEM/__init__.py"

cat > "$TEMP_DIR/MANIFEST.in" <<EOF
recursive-include sailSHMEM/lib *
recursive-include sailSHMEM/include *
include sailSHMEM/envsetup.sh
EOF

cat > "$TEMP_DIR/setup.py" <<EOF
from setuptools import setup

setup(
    name="sailSHMEM",
    version="$VERSION",
    packages=["sailSHMEM"],
    package_dir={"sailSHMEM": "sailSHMEM"},
    include_package_data=True,
    zip_safe=False,
)
EOF

python -m pip install -q build wheel
cd "$TEMP_DIR"
python -m build --wheel --outdir ./dist .
cd ..

BUILT_WHL=$(find "$TEMP_DIR/dist" -name "*.whl" | head -n1)
if [[ -f "$BUILT_WHL" ]]; then
    mv "$BUILT_WHL" "$OUTPUT_DIR"
    echo "Successfully built wheel for sailSHMEM: $OUTPUT_DIR"
else
    echo "Failed to build wheel for sailSHMEM"
fi

rm -rf "$TEMP_DIR"
