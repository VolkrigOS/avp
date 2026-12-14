#!/bin/sh
set -eu

CC=${CC:-gcc}
CFLAGS=${CFLAGS:--Os -pipe -ffunction-sections -fdata-sections -fomit-frame-pointer -fno-unwind-tables -fno-asynchronous-unwind-tables -fno-ident}
BUILD_ROOT=${TMPDIR:-/tmp}/avp-static-curl
PREFIX=${AVP_STATIC_CURL_PREFIX:-$BUILD_ROOT/install}

if ! command -v pkg-config >/dev/null 2>&1; then
    echo "error: pkg-config was not found" >&2
    exit 1
fi

if ! pkg-config --exists libarchive libcurl; then
    echo "error: libarchive/libcurl pkg-config files are missing (install the development packages)" >&2
    exit 1
fi

mkdir -p "$BUILD_ROOT"
ARCHIVE_LIBS=$(pkg-config --static --libs libarchive)
ARCHIVE_LIBDIR=$(pkg-config --variable=libdir libarchive)   # /usr/lib/x86_64-linux-gnu
ARCHIVE_CFLAGS=$(pkg-config --cflags libarchive)

link_static() {
    if [ -n "${1:-}" ]; then
        CURL_PREFIX=$1
        CURL_CFLAGS=$(PKG_CONFIG_PATH="$CURL_PREFIX/lib/pkgconfig" pkg-config --cflags libcurl)
        CURL_LIBS=$(PKG_CONFIG_PATH="$CURL_PREFIX/lib/pkgconfig" pkg-config --static --libs libcurl)
    else
        CURL_CFLAGS=$(pkg-config --cflags libcurl)
        CURL_LIBS=$(pkg-config --static --libs libcurl)
    fi

    CURL_LIBDIR=$(printf '%s\n' "$CURL_LIBS" | sed -n 's/.*-L\([^ ]*\).*/\1/p' | head -n 1)
    $CC $CFLAGS avp.c -o avp \
        -static -Wl,--gc-sections -Wl,--strip-all -Wl,--build-id=none \
        -O3 -flto -s ${CURL_LIBDIR:+-L"$CURL_LIBDIR"} \
        -L"$ARCHIVE_LIBDIR" $ARCHIVE_CFLAGS $CURL_CFLAGS \
        -Wl,--start-group $ARCHIVE_LIBS $CURL_LIBS -Wl,--end-group \
        -lm -pthread
}

if link_static "" 2>"$BUILD_ROOT-system-link.log"; then
    echo "ok: static build completed"
    exit 0
fi
CURL_SOURCE=${CURL_SOURCE_DIR:-}

if [ ! -f "$PREFIX/lib/libcurl.a" ]; then
    if [ -z "$CURL_SOURCE" ] && command -v apt-get >/dev/null 2>&1; then
        SOURCE_VERSION=$(apt-cache showsrc curl 2>/dev/null | sed -n 's/^Version: //p' | head -n 1)
        if [ -n "$SOURCE_VERSION" ]; then
            mkdir -p "$BUILD_ROOT/source"
            if (cd "$BUILD_ROOT/source" && apt-get source "curl=$SOURCE_VERSION"); then
                CURL_SOURCE=$(find "$BUILD_ROOT/source" -mindepth 1 -maxdepth 1 -type d -name 'curl-*' | head -n 1)
            fi
        fi
    fi

    if [ -z "$CURL_SOURCE" ] || [ ! -x "$CURL_SOURCE/configure" ]; then
        cat "$BUILD_ROOT-system-link.log" >&2
        echo "error: static linking with the distribution's libcurl failed" >&2
        echo "install the static dependencies listed above, or provide curl sources with CURL_SOURCE_DIR=/path/to/curl" >&2
        exit 1
    fi

    (
        cd "$CURL_SOURCE"
        ./configure \
            --prefix="$PREFIX" \
            --disable-shared --enable-static \
            --disable-ldap --without-gssapi --without-librtmp \
            --without-libssh --without-libssh2 \
            --without-nghttp2 --without-ngtcp2 --without-nghttp3 \
            --without-brotli --without-zstd \
            --without-libidn2 --without-libpsl \
            --with-openssl --with-zlib
        make -j2
        make install
    )
fi

if ! link_static "$PREFIX"; then
    echo "error: could not create the static executable" >&2
    exit 1
fi

echo "ok: static build completed"
