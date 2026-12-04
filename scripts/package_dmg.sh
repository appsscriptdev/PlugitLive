#!/usr/bin/env bash
set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
APP_SRC="${ROOT_DIR}/build/PlugitLive_artefacts/Release/PlugitLive.app"
ENTITLEMENTS="${ROOT_DIR}/packaging/entitlements.plist"
DIST_DIR="${ROOT_DIR}/dist"
VERSION="${1:-0.1.0}"
DMG_NAME="PlugitLive-${VERSION}-arm64.dmg"
DMG_PATH="${DIST_DIR}/${DMG_NAME}"
STAGE_DIR="$(mktemp -d /tmp/plugitlive_dmg_stage.XXXXXX)"

cleanup() {
    rm -rf "${STAGE_DIR}"
}
trap cleanup EXIT

if [[ ! -d "${APP_SRC}" ]]; then
    echo "Error: Built app not found at ${APP_SRC}. Run cmake --build build first." >&2
    exit 1
fi

echo "==> Staging PlugitLive.app..."
ditto "${APP_SRC}" "${STAGE_DIR}/PlugitLive.app"
ln -s /Applications "${STAGE_DIR}/Applications"

echo "==> Ad-hoc signing PlugitLiveScanner and PlugitLive.app (semi-signed)..."
codesign --force --sign - --entitlements "${ENTITLEMENTS}" \
    "${STAGE_DIR}/PlugitLive.app/Contents/MacOS/PlugitLiveScanner"
codesign --force --sign - --entitlements "${ENTITLEMENTS}" \
    "${STAGE_DIR}/PlugitLive.app"

echo "==> Verifying app bundle signature..."
codesign --verify --deep --strict --verbose=2 "${STAGE_DIR}/PlugitLive.app"

echo "==> Refreshing root PlugitLive.app..."
rm -rf "${ROOT_DIR}/PlugitLive.app"
ditto "${STAGE_DIR}/PlugitLive.app" "${ROOT_DIR}/PlugitLive.app"

mkdir -p "${DIST_DIR}"
rm -f "${DMG_PATH}"

echo "==> Creating compressed UDZO DMG at ${DMG_PATH}..."
hdiutil create \
    -volname "PlugitLive" \
    -srcfolder "${STAGE_DIR}" \
    -ov \
    -format UDZO \
    "${DMG_PATH}"

echo "==> Ad-hoc signing DMG..."
codesign --force --sign - "${DMG_PATH}"

echo "==> Verifying DMG integrity and signature..."
hdiutil verify "${DMG_PATH}"
codesign --verify --verbose=2 "${DMG_PATH}"

ls -lh "${DMG_PATH}"
echo "Done: ${DMG_PATH}"
