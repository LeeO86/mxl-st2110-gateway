#!/bin/bash
# Writes the list of the third-party software in the image and the licence texts:
#   docker/third-party.sh OUT  ->  OUT/THIRD_PARTY_LICENSES.md, OUT/licenses/<name>.txt
# Runs in the build stage of docker/Dockerfile, which has all the sources; a missing licence text ends it with an error.
# THIRD_PARTY_NOTICES.md in the repository is the overview for readers, this list has the exact versions of one image.
set -euo pipefail
out=$1
repo=$(cd "$(dirname "$0")/.." && pwd)
: "${MTL_REF:?}" "${DPDK_VER:?}" "${MXL_REVISION:?}" "${NMOS_CPP_REF:?}" "${ICE_VER:?}"
: "${LICENSES:=/opt/licenses}" # copied by the deps stage before it deletes the sources
vcpkg=/opt/mxl-vcpkg/share
bundled=/opt/nmos-cpp/include/third_party
mkdir -p "$out/licenses"
list=$out/THIRD_PARTY_LICENSES.md

# row <name> <version> <licence> <source> <use> <file with the licence text>
row() {
    cat "$6" > "$out/licenses/$1.txt"
    echo "| $1 | $2 | $3 | $4 | $5 | \`licenses/$1.txt\` |" >> "$list"
}
version() { sed -n '/"versionInfo"/{s/.*: "\([^"#]*\).*/\1/p;q}' "$vcpkg/$1/vcpkg.spdx.json"; }
port() { # a library MXL takes from vcpkg: port <port> <licence> <source> <use>
    row "$1" "$(version "$1")" "$2" "$3" "$4" "$vcpkg/$1/copyright"
}
package() { dpkg-query -W -f '${Version}' "$1"; }
mit() { # a README that only names the MIT licence, followed by the text of the licence
    cat "$1"
    echo
    sed -n '/^Permission is hereby granted/,$p' "$vcpkg/fmt/copyright" | sed '/^--- Optional/,$d'
}

cat > "$list" <<'TEXT'
# Third-party software in the image

Made by `docker/third-party.sh` during the image build. mxl-st2110-gateway itself is under the MIT license (`LICENSE`). In the image this file and the licence texts are in `/usr/share/doc/mxl-st2110-gateway/`.

| Name | Version | Licence | Source | Use | Text |
| --- | --- | --- | --- | --- | --- |
TEXT

row MTL "$MTL_REF with patches/mtl" BSD-3-Clause https://github.com/OpenVisualCloud/Media-Transport-Library "shared library" /opt/mtl-src/LICENSE
row DPDK "$DPDK_VER with the patches of MTL" "BSD-3-Clause, some files MIT or BSD-2-Clause" https://github.com/DPDK/dpdk "shared libraries and drivers" \
    <(cat "$LICENSES"/dpdk/{README,exceptions.txt,bsd-3-clause.txt,bsd-2-clause.txt,mit.txt})
row MXL "$MXL_REVISION" Apache-2.0 https://github.com/dmf-mxl/mxl "shared library, mxl-info, mxl-data-probe" "$LICENSES/mxl/LICENSE.txt"
port fmt MIT https://github.com/fmtlib/fmt "in MXL"
port spdlog MIT https://github.com/gabime/spdlog "in MXL"
port stduuid MIT https://github.com/mariusbancila/stduuid "in MXL"
port ms-gsl MIT https://github.com/microsoft/GSL "in MXL"
port picojson BSD-2-Clause https://github.com/kazuho/picojson "in MXL"
port ada-url "Apache-2.0 or MIT" https://github.com/ada-url/ada "in the MXL tools"
port cli11 BSD-3-Clause https://github.com/CLIUtils/CLI11 "in the MXL tools"
row libuuid "$(version libuuid)" BSD-3-Clause https://sourceforge.net/projects/libuuid/ "in MXL" /usr/share/doc/libuuid1/copyright # vcpkg has no text
port pcapplusplus Unlicense https://github.com/seladb/PcapPlusPlus "in the MXL tools"
port libpcap BSD-3-Clause https://github.com/the-tcpdump-group/libpcap "in the MXL tools"
row nmos-cpp "$NMOS_CPP_REF" Apache-2.0 https://github.com/sony/nmos-cpp "in the binary, with the AMWA NMOS schemas (Apache-2.0)" "$LICENSES/nmos-cpp/LICENSE"
row jwt-cpp "as in nmos-cpp" MIT https://github.com/Thalhammer/jwt-cpp "in the binary" <(mit "$bundled/jwt-cpp/README.md")
row json-schema-validator "as in nmos-cpp" MIT https://github.com/pboettch/json-schema-validator "in the binary, with nlohmann/json" <(mit "$bundled/nlohmann/README.md")
row nlohmann-json "$(package nlohmann-json3-dev)" MIT https://github.com/nlohmann/json "in the binary (headers)" /usr/share/doc/nlohmann-json3-dev/copyright
row websocketpp "$(package libwebsocketpp-dev)" BSD-3-Clause https://github.com/zaphoyd/websocketpp "in the binary (headers)" /usr/share/doc/libwebsocketpp-dev/copyright
row boost "$(package libboost1.83-dev)" BSL-1.0 https://www.boost.org "in the binary (headers); its libraries are Ubuntu packages" /usr/share/doc/libboost1.83-dev/copyright
row intel-ice-ddp "from ice $ICE_VER" "Intel licence, binary redistribution only" https://www.intel.com "firmware package for the E810" /opt/ddp/LICENSE
row vue "$(sed -n '/"node_modules\/vue": {/,/}/s/.*"version": "\(.*\)".*/\1/p' "$repo/web/package-lock.json")" MIT https://github.com/vuejs/core "in the web UI" "$LICENSES/vue/LICENSE"

cat >> "$list" <<'TEXT'

The rest of the image are packages of Ubuntu 24.04, unmodified. The gateway links these of them dynamically: OpenSSL (Apache-2.0), cpprestsdk (MIT), Boost (BSL-1.0), json-c (MIT), libpcap (BSD-3-Clause), libnuma (LGPL-2.1) and the Avahi client libraries (LGPL-2.1-or-later). `curl` and `iproute2` (GPL-2.0-or-later) are separate programs for health checks and debugging. Names and versions of all packages are in `ubuntu-packages.txt` next to this file, their licence texts in `/usr/share/doc/<package>/copyright`, their sources at https://launchpad.net/ubuntu.
TEXT
if find "$out/licenses" -type f -size -500c | grep .; then
    echo "licence text missing or empty" >&2
    exit 1
fi
chmod -R a+rX "$out"
