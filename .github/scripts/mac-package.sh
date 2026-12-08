#!/usr/bin/env bash
set -euo pipefail
test "$(uname -m)" = arm64
brew install qtbase qtsvg qthttpserver qtkeychain fmt openssl@3 ninja
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_PREFIX_PATH="$(brew --prefix)" -DINVOICE_APP_VERSION="$VERSION"
cmake --build build --parallel 3
ctest --test-dir build --output-on-failure -R 'BusinessSession|FrontendSession|Logging'
mkdir -p stage out
cp -R build/InvokeInvoiceSystem.app stage/
app=stage/InvokeInvoiceSystem.app
test "$(/usr/libexec/PlistBuddy -c 'Print :CFBundleIconFile' "$app/Contents/Info.plist")" = invoice_icon.icns
cmp "$app/Contents/Resources/invoice_icon.icns" forms/resources/icons/invoice_icon.icns
"$(brew --prefix qtbase)/bin/macdeployqt" "$app" -libpath="$(brew --prefix qtsvg)/lib" -always-overwrite -codesign=-
python3 .github/scripts/mac-relocate.py "$app"
mkdir -p "$app/Contents/Resources/licenses"
cp LICENSE "$app/Contents/Resources/licenses/IBMS.txt"
for formula in $( { printf "%s\n" qtbase qtsvg openssl@3 qtkeychain fmt; brew deps --union qtbase qtsvg openssl@3 qtkeychain fmt; } | sort -u); do
  cp -R "$(brew --prefix "$formula")/.brew" "$app/Contents/Resources/licenses/$formula-formula"
  find -L "$(brew --prefix "$formula")" -maxdepth 2 -type f \( -iname 'license*' -o -iname 'copying*' \) -exec cp {} "$app/Contents/Resources/licenses/$formula-formula/" \;
done
codesign --force --deep --sign - "$app"
codesign --verify --deep --strict "$app"
hdiutil create -quiet -srcfolder stage -format UDZO "out/IBMS-$VERSION-macos-arm64-internal.dmg"
(cd out && shasum -a 256 *.dmg > "IBMS-$VERSION-macos.sha256")
