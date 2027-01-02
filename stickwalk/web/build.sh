#!/bin/sh
# Builds index.html, one file that holds the whole game. Needs Emscripten (emcc).
set -e
cd "$(dirname "$0")"
js=$(mktemp)
emcc -O2 -std=gnu11 -Wall -Wextra main.c ../src/game.c ../src/audio.c -o "$js.js" \
  -sWASM=0 -sMODULARIZE -sEXPORT_NAME=StickWalk -sENVIRONMENT=web -sFILESYSTEM=0 \
  -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16
python3 - "$js.js" <<'PY'
import sys
js = open(sys.argv[1], encoding='utf-8').read()
assert '</script' not in js
page = open('page.html', encoding='utf-8').read()
open('index.html', 'w', encoding='utf-8').write(page.replace('<!--GAME-->', '<script>\n' + js + '\n</script>'))
PY
rm -f "$js" "$js.js"
