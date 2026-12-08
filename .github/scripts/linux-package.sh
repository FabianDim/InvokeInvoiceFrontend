#!/usr/bin/env bash
set -euo pipefail
export DEBIAN_FRONTEND=noninteractive
apt-get update -qq
apt-get install -y --no-install-recommends cmake ninja-build g++ pkg-config qt6-base-dev qt6-httpserver-dev qt6-websockets-dev qtkeychain-qt6-dev libfmt-dev libssl-dev dpkg-dev qt6-qpa-plugins
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DINVOICE_APP_VERSION="$VERSION"
cmake --build build --parallel 2
ctest --test-dir build --output-on-failure -R 'BusinessSession|FrontendSession|Logging'
root=stage
install -Dm755 build/InvokeInvoiceSystem "$root/usr/bin/invoke-ibms"
install -Dm644 LICENSE "$root/usr/share/doc/invoke-ibms/copyright"
install -Dm644 forms/resources/icons/invoice_icon.png "$root/usr/share/pixmaps/invoke-ibms.png"
mkdir -p "$root/DEBIAN" "$root/usr/share/applications" debian out
cat > "$root/usr/share/applications/invoke-ibms.desktop" <<'EOF'
[Desktop Entry]
Type=Application
Name=Invoke Business Management System
Exec=invoke-ibms
Icon=invoke-ibms
Categories=Office;Finance;
EOF
touch debian/control
deps=$(dpkg-shlibdeps -O "$root/usr/bin/invoke-ibms")
cat > "$root/DEBIAN/control" <<EOF
Package: invoke-ibms
Version: $VERSION
Architecture: amd64
Maintainer: Invoke Systems
Depends: ${deps#shlibs:Depends=}, qt6-qpa-plugins
Description: Invoke Business Management System desktop for Ubuntu 26.04
EOF
dpkg-deb --root-owner-group --build "$root" "out/IBMS-$VERSION-ubuntu26.04-amd64.deb"
# Verify the published archive resolves the desktop launcher icon to the shared artwork.
package="out/IBMS-$VERSION-ubuntu26.04-amd64.deb"
dpkg-deb --fsys-tarfile "$package" | tar -xOf - ./usr/share/applications/invoke-ibms.desktop | grep -Fx 'Icon=invoke-ibms'
dpkg-deb --fsys-tarfile "$package" | tar -xOf - ./usr/share/pixmaps/invoke-ibms.png | cmp - forms/resources/icons/invoice_icon.png
cp LICENSE out/IBMS-linux-LICENSE.txt
(cd out && sha256sum *.deb > "IBMS-$VERSION-linux.sha256")
