#!/bin/sh
# Builds index.html, one file that holds the whole game. Needs Emscripten (emcc).
set -e
cd "$(dirname "$0")"
js=$(mktemp)
emcc -O2 -DWEB -std=gnu11 -Wall -Wextra main.c ../src/game.c ../src/audio.c -o "$js.js" \
  -sWASM=0 -sMODULARIZE -sEXPORT_NAME=StickWalk -sENVIRONMENT=web -sFILESYSTEM=0 \
  -sEXPORTED_FUNCTIONS=_web_context,_web_state,_web_set_touch,_web_hover,_web_click,_net_request,_net_code,_net_screen,_net_name_buffer,_net_named,_net_info,_net_name_done,_net_type,_net_ready,_net_failed,_net_go,_net_playing,_net_mine,_net_friend,_net_world,_net_set_world \
  -sEXPORTED_RUNTIME_METHODS=HEAPU8,HEAP16
python3 - "$js.js" <<'PY'
import sys
js = open(sys.argv[1], encoding='utf-8').read()
assert '</script' not in js
page = open('page.html', encoding='utf-8').read()
open('index.html', 'w', encoding='utf-8').write(page.replace('<!--GAME-->',
    '<script>\n' + open('peerjs.min.js', encoding='utf-8').read() + '\n</script>\n<script>\n' + js + '\n</script>'))
PY
rm -f "$js" "$js.js"
