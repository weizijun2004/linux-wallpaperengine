#!/usr/bin/env bash
set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
WORKSPACE_DIR="$(cd "${SCRIPT_DIR}/.." && pwd)"
VERSION="${1:-1.0.0}"
RELEASE="${2:-10}"

BUILD_DIR="${WORKSPACE_DIR}/build"

if [[ ! -f "${WORKSPACE_DIR}/src/External/glslang-WallpaperEngine/CMakeLists.txt" ]]; then
    echo "Initializing git submodules under src/External/..."
    git -C "${WORKSPACE_DIR}" submodule update --init --recursive
fi

NEED_CONFIGURE=0
if [[ ! -f "${BUILD_DIR}/CMakeCache.txt" ]]; then
    NEED_CONFIGURE=1
elif ! grep -q '^CMAKE_BUILD_TYPE:STRING=Release$' "${BUILD_DIR}/CMakeCache.txt"; then
    echo "Existing build directory is not Release; reconfiguring for Release..."
    NEED_CONFIGURE=1
fi

if [[ "${NEED_CONFIGURE}" -eq 1 ]]; then
    cmake -S "${WORKSPACE_DIR}" -B "${BUILD_DIR}" -DCMAKE_BUILD_TYPE=Release
fi

cmake --build "${BUILD_DIR}" --target linux-wallpaperengine -j"$(nproc)"

RPMBUILD_TOP="$(mktemp -d /tmp/lwe-rpmbuild.XXXXXX)"
trap 'rm -rf "${RPMBUILD_TOP}"' EXIT
mkdir -p "${RPMBUILD_TOP}"/{BUILD,BUILDROOT,RPMS,SOURCES,SPECS,SRPMS,tmp}

TMPDIR="${RPMBUILD_TOP}/tmp" rpmbuild -bb \
    --define "_topdir ${RPMBUILD_TOP}" \
    --define "_tmppath ${RPMBUILD_TOP}/tmp" \
    --define "workspace_dir ${WORKSPACE_DIR}" \
    --define "build_dir ${BUILD_DIR}" \
    --define "pkg_version ${VERSION}" \
    --define "pkg_release ${RELEASE}" \
    "${WORKSPACE_DIR}/packaging/rpm/linux-wallpaperengine.spec"

OUT_DIR="${WORKSPACE_DIR}/dist"
mkdir -p "${OUT_DIR}"
cp -f "${RPMBUILD_TOP}"/RPMS/x86_64/linux-wallpaperengine-*.rpm "${OUT_DIR}/"

RPM_FILE="$(ls -1t "${OUT_DIR}"/linux-wallpaperengine-*.rpm | head -n 1)"
echo ""
echo "Built RPM: ${RPM_FILE}"
ls -lh "${RPM_FILE}"
