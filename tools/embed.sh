#!/bin/sh
# Writes src/gen/lua_api.h from data/api.lua.

set -eu

ROOT=$(cd "$(dirname "$0")/.." && pwd)

{
	echo 'const char* lua_api_string ='
	sed 's/\\/\\\\/g; s/"/\\"/g; s/^/"/; s/$/\\n"/' "$ROOT/data/api.lua"
	echo ';'
} >"$ROOT/src/gen/lua_api.h"
