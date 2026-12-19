#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
if [ "$#" -eq 0 ]; then
    for suite in test/*/test.c; do
        dir=${suite%/*}
        test/run.sh "${dir##*/}"
    done
    exit 0
fi
component=$1
shift
case "$component" in
    probe) set -- -Itest/include -Icomponents/ss_core/include -Icomponents/subparse/include \
                   -Icomponents/tunnel/include -Icomponents/config_web components/config_web/probe.c ;;
    board) set -- -Imain ;;
    geoip) set -- -Itest/include -Icomponents/geoip/include components/geoip/geoip.c components/geoip/geoip_blob.c ;;
    ui) set -- -Itest/include -Icomponents/ui/include components/ui/ui_fmt.c components/ui/ui_flag.c components/ui/ui_font_cov.c ;;
    routing) set -- -Itest/include -Icomponents/geoip/include -Icomponents/routing/include components/routing/routing.c components/geoip/geoip.c components/geoip/geoip_blob.c ;;
    config_web) set -- -Itest/include -Icomponents/geoip/include -Icomponents/config_web \
        components/config_web/portal.c components/config_web/filter.c components/config_web/geoip_ctl.c \
        components/config_web/async_ops.c components/config_web/local_portal.c \
        components/geoip/geoip.c components/geoip/geoip_blob.c -pthread ;;
    usb_gadget) set -- -Icomponents/usb_gadget ;;
    proxy_srv) set -- -Itest/include -Icomponents/geoip/include -Icomponents/routing/include -Icomponents/proxy_srv components/proxy_srv/handshake.c components/proxy_srv/rate.c components/proxy_srv/dns_cache.c components/routing/routing.c components/geoip/geoip.c components/geoip/geoip_blob.c ;;
    subparse)
        prefix=${MBEDTLS_PREFIX:-$(brew --prefix mbedtls@3)}
        set -- -Itest/include -Icomponents/ss_core/include -Icomponents/subparse/include \
            -I"$prefix/include" components/subparse/*.c components/ss_core/ss_aead.c \
            "$prefix/lib/libmbedcrypto.a"
        ;;
    vless|anytls|tunnel)
        prefix=${MBEDTLS_PREFIX:-$(brew --prefix mbedtls@3)}
        sodium=${SODIUM_PREFIX:-$(brew --prefix libsodium)}
        set -- -Itest/include -Icomponents/ss_core/include -Icomponents/subparse/include \
            -Icomponents/tunnel/include -Icomponents/tunnel -I"$prefix/include" -I"$sodium/include" \
            components/tunnel/*.c -Icomponents/ss_core components/ss_core/*.c \
            "$prefix/lib/libmbedtls.a" "$prefix/lib/libmbedx509.a" \
            "$prefix/lib/libmbedcrypto.a" "$sodium/lib/libsodium.a"
        ;;
    ss_core)
        prefix=${MBEDTLS_PREFIX:-$(brew --prefix mbedtls@3)}
        set -- -Itest/include -Icomponents/ss_core/include -Icomponents/ss_core \
            -I"$prefix/include" components/ss_core/ss_aead.c components/ss_core/ss_stream.c components/ss_core/stream_io.c components/ss_core/sta_dns.c \
            "$prefix/lib/libmbedcrypto.a"
        ;;
    *) echo "Unknown test suite: $component" >&2; exit 2 ;;
esac

unity="${IDF_PATH:-$HOME/esp/esp-idf}/components/unity/unity/src"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
"${CC:-cc}" -std=c11 -Wall -Wextra -Werror -I"$unity" \
    "$unity/unity.c" "test/$component/test.c" "$@" -o "$tmp/test"
if [ "$component" = tunnel ]; then
    python3 test/tunnel/loop.py "$tmp/test"
    exit 0
fi
"$tmp/test"
