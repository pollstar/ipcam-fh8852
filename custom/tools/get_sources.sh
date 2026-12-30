#!/bin/sh
# Downloads the source archives for all custom/tools/build_*.sh (libraries and utilities)
# and verifies checksums. Does not touch what is already downloaded.
#
#   custom/tools/get_sources.sh [directory]     default dl/ in the repository root
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
DL=${1:-$PROJ/dl}
mkdir -p "$DL"

while read -r sha name url; do
    [ -n "$sha" ] || continue
    [ -f "$DL/$name" ] && continue          # the build itself will check the sum
    echo "downloading $name"
    curl -fsSL --retry 2 -o "$DL/$name.part" "$url"
    echo "$sha  $DL/$name.part" | sha256sum -c --quiet || { echo "$name: wrong checksum" >&2; exit 1; }
    mv "$DL/$name.part" "$DL/$name"
done <<LIST
ae73241f9cc4ab740d60737c0438d62a7635af3822de5d84acf275793de42029 live.2021.05.03.tar.gz http://sources.buildroot.net/live555/live.2021.05.03.tar.gz
ec35b18a6c593cf98c3e30db8b98ff93e8940a8c4e690e66b41dfc011d678110 mbedtls-3.6.4.tar.bz2 https://github.com/Mbed-TLS/mbedtls/releases/download/mbedtls-3.6.4/mbedtls-3.6.4.tar.bz2
bf641aa654861be10570bfc137d1441283822418e9757dc71ebb69a6cf84ea6b libsrtp-2.6.0.tar.gz https://github.com/cisco/libsrtp/archive/refs/tags/v2.6.0.tar.gz
ae38610405f862237f6c70360c406297cc4222abf82e86722c505ba74b53a97d vo-aacenc-0.1.3.tar.gz https://github.com/mstorsjo/vo-aacenc/archive/refs/tags/v0.1.3.tar.gz
b66682e8d66cd86cabe209aba6f395936817656c9a3078df7f33ee6922d5eb38 jsonpath-b903421.tar.gz https://github.com/openwrt/jsonpath/archive/b9034210bd331749673416c6bf389cccd4e23610.tar.gz
024d302a3aadcbf9f78735320a6d5aedf8b77876c8ac8bbb95081ca55054c7eb json-c-0.17.tar.gz https://github.com/json-c/json-c/archive/refs/tags/json-c-0.17-20230812.tar.gz
ba9c06eecb95aac050140719635073bd997d10d9c111df12f1e787b2940419dd libubox-a396f38.tar.gz https://github.com/openwrt/libubox/archive/a396f38a8568a1d670c240465cd8d24fdfdf6463.tar.gz
b8cc24c9574d809e7279c3be349795c5d5ceb6fdf19ca709f80cde50e47de314 busybox-1.36.1.tar.bz2 https://busybox.net/downloads/busybox-1.36.1.tar.bz2
3a038d2bbc02bf28bbdd20c012091f741a3ec5cbe460691811d714876aad75d1 dropbear-2022.82.tar.bz2 https://matt.ucc.asn.au/dropbear/releases/dropbear-2022.82.tar.bz2
8f65b60c4e050f251db069bdde63c2eebcad7303f7a4638ef1a7cb423b8fb4c8 mdnsd-1.2.tar.gz https://github.com/troglobit/mdnsd/releases/download/v1.2/mdnsd-1.2.tar.gz
18de51b393bac4a6827879e1a7ff377c169e414bae92cd245091d80fc2601d13 lighttpd-1.4.85.tar.xz https://download.lighttpd.net/lighttpd/releases-1.4.x/lighttpd-1.4.85.tar.xz
37b3fade6b8d8b7ecd13ee133c979ad69cb6fe3e0bf0340e75484db038f76799 onvif_simple_server-7a2e335.tar.gz https://github.com/roleoroleo/onvif_simple_server/archive/7a2e335cac788e32bb42a1fab7e4ac6147680019.tar.gz
ebd07d89d2a446a7f74100ad51272e4a8bf300b61634a7812e19f068f2759de8 mosquitto-2.0.20.tar.gz https://mosquitto.org/files/source/mosquitto-2.0.20.tar.gz
LIST
echo "done: $DL"
