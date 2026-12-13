#!/bin/sh
set -eu

CC=${CC:-gcc}
CFLAGS=${CFLAGS:--O2 -Wall -Wextra}

if ! command -v pkg-config >/dev/null 2>&1; then
    echo "erro: pkg-config não encontrado" >&2
    exit 1
fi

if ! pkg-config --exists libarchive libcurl; then
    echo "erro: faltam os arquivos pkg-config de libarchive/libcurl (instale os pacotes -dev)" >&2
    exit 1
fi

$CC $CFLAGS avp.c -o avp $(pkg-config --cflags --libs libarchive libcurl)

echo "ok: build dinâmico concluído"
