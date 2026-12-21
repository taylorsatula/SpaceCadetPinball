#!/bin/sh
# Play the local Space Cadet Pinball web build in a chromeless app window.
#
# Serves the Emscripten output over a loopback HTTP server (the runtime cannot
# fetch .wasm and .data over file://) and opens it with Chromium's --app mode,
# so there is no address bar, tab strip or bookmark bar.
#
# Usage:
#   scripts/play-local.sh [--port N] [--size WxH] [--browser PATH] [--any-browser] [--no-open]
#
# Environment:
#   PINBALL_SITE_DIR   directory holding index.html (default: <repo>/bin)
#   PINBALL_PORT       loopback port (default: 8766)
#   PINBALL_BROWSER    Chromium-family binary to use

set -eu

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
REPO_ROOT=$(dirname -- "$SCRIPT_DIR")

PORT=${PINBALL_PORT:-8766}
SITE_DIR=${PINBALL_SITE_DIR:-$REPO_ROOT/bin}
SIZE=620,540
BROWSER=${PINBALL_BROWSER:-}
ANY_BROWSER=0
NO_OPEN=0

usage() {
	sed -n '2,17p' "$0" | sed 's/^# \{0,1\}//'
}

while [ $# -gt 0 ]; do
	case "$1" in
	--port) PORT=$2; shift 2 ;;
	--size) SIZE=$2; shift 2 ;;
	--browser) BROWSER=$2; shift 2 ;;
	--any-browser) ANY_BROWSER=1; shift ;;
	--no-open) NO_OPEN=1; shift ;;
	-h | --help) usage; exit 0 ;;
	*) echo "unknown argument: $1" >&2; usage >&2; exit 2 ;;
	esac
done

if [ ! -d "$SITE_DIR" ]; then
	echo "play-local: no build directory at $SITE_DIR" >&2
	echo "play-local: build first, see README (Emscripten section)" >&2
	exit 1
fi

# The Emscripten packager hardcodes a relative path to SpaceCadetPinball.data,
# so the page must be served from the directory that holds that file.
PAGE=index.html
if [ ! -f "$SITE_DIR/$PAGE" ]; then
	PAGE=SpaceCadetPinball.html
fi
if [ ! -f "$SITE_DIR/$PAGE" ]; then
	echo "play-local: $SITE_DIR has no index.html or SpaceCadetPinball.html" >&2
	exit 1
fi

URL="http://127.0.0.1:$PORT/$PAGE"

reachable() {
	curl -sf -o /dev/null --max-time 2 "$URL" 2>/dev/null && return 0
	return 1
}

if ! reachable; then
	( cd "$SITE_DIR" && exec setsid python3 -m http.server "$PORT" --bind 127.0.0.1 ) \
		>/dev/null 2>&1 &
	i=0
	while [ "$i" -lt 100 ]; do
		reachable && break
		sleep 0.1
		i=$((i + 1))
	done
	if ! reachable; then
		echo "play-local: server failed to start on port $PORT" >&2
		exit 1
	fi
fi

if [ "$NO_OPEN" -eq 1 ]; then
	echo "$URL"
	exit 0
fi

# Prefer an explicitly named browser, then a system Chromium, then the
# Chrome-for-Testing copy that Playwright keeps in its cache.
if [ -z "$BROWSER" ]; then
	for candidate in chromium chromium-browser google-chrome google-chrome-stable brave-browser microsoft-edge; do
		found=$(command -v "$candidate" 2>/dev/null || true)
		if [ -n "$found" ]; then
			BROWSER=$found
			break
		fi
	done
fi
if [ -z "$BROWSER" ]; then
	for candidate in "$HOME"/.cache/ms-playwright/chromium-*/chrome-linux64/chrome; do
		if [ -x "$candidate" ]; then
			BROWSER=$candidate
		fi
	done
fi

if [ -z "$BROWSER" ] || [ ! -x "$BROWSER" ]; then
	echo "play-local: no Chromium-family browser found, opening in the default browser instead" >&2
	echo "play-local: pass --browser /path/to/chrome to override" >&2
	BROWSER=
fi

# Firefox has no app mode; xdg-open is the only chromeless-free fallback.
if [ -n "$BROWSER" ] && [ "$ANY_BROWSER" -eq 0 ]; then
	PROFILE_DIR="${XDG_DATA_HOME:-$HOME/.local/share}/spacecadet-pinball/profile"
	mkdir -p "$PROFILE_DIR"
	exec "$BROWSER" \
		--app="$URL" \
		--user-data-dir="$PROFILE_DIR" \
		--class=spacecadet-pinball \
		--name=spacecadet-pinball \
		--window-size="$SIZE" \
		--no-first-run \
		--no-default-browser-check \
		--disable-infobars \
		--disable-features=Translate,MediaRouter \
		--disable-background-networking
fi

if command -v xdg-open >/dev/null 2>&1; then
	exec xdg-open "$URL"
fi
echo "$URL"
