#!/bin/sh
# Install a desktop entry that launches the local build in a chromeless window,
# so it can be pinned to a dock or added to an application menu.
#
# Usage:
#   scripts/install-desktop-entry.sh [--uninstall]
#
# Writes only $XDG_DATA_HOME/applications/spacecadet-pinball.desktop. The entry
# points at this checkout's scripts/play-local.sh and icon, so moving or
# deleting the checkout breaks it; re-run the installer after moving it.

set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(dirname -- "$SCRIPT_DIR")
DATA_HOME=${XDG_DATA_HOME:-$HOME/.local/share}
APPS_DIR="$DATA_HOME/applications"
ENTRY="$APPS_DIR/spacecadet-pinball.desktop"
ICON="$SCRIPT_DIR/desktop/spacecadet-pinball.png"
LAUNCHER="$SCRIPT_DIR/play-local.sh"

refresh_caches() {
	command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$APPS_DIR" 2>/dev/null || true
	command -v kbuildsycoca6 >/dev/null 2>&1 && kbuildsycoca6 --noincremental >/dev/null 2>&1 || true
}

case "${1:-}" in
--uninstall)
	rm -f "$ENTRY"
	refresh_caches
	echo "removed $ENTRY"
	exit 0
	;;
-h | --help)
	sed -n '2,11p' "$0" | sed 's/^# \{0,1\}//'
	exit 0
	;;
esac

if [ ! -x "$LAUNCHER" ]; then
	chmod +x "$LAUNCHER"
fi
if [ ! -f "$ICON" ]; then
	echo "install-desktop-entry: missing icon $ICON" >&2
	exit 1
fi

mkdir -p "$APPS_DIR"

cat >"$ENTRY" <<EOF
[Desktop Entry]
Type=Application
Version=1.0
Name=Space Cadet Pinball
GenericName=Pinball
Comment=3D Pinball for Windows - Space Cadet, optimized web build
Exec=$LAUNCHER
Icon=$ICON
Terminal=false
Categories=Game;ArcadeGame;
Keywords=pinball;space;cadet;windows;
StartupWMClass=spacecadet-pinball
StartupNotify=true
X-KDE-StartupNotify=true
EOF

chmod +x "$ENTRY"
refresh_caches

echo "installed $ENTRY"
echo "launcher:   $LAUNCHER"
echo "pin it:     run it once, then right-click its dock icon and choose Pin"
