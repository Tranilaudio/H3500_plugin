#!/bin/bash
# Builds a macOS installer (.pkg) for the H3500 compatible plugin, with a choice of AU and/or VST3.
# Uses only Apple's own tools (pkgbuild, productbuild). Run it after a build:
#
#   cd ~/Downloads/h3500_plugin_source
#   bash plugin/make_installer.sh                 # uses build-universal (Intel + Apple Silicon)
#   bash plugin/make_installer.sh build           # or another build folder
#
# The installer puts the plugins in /Library/Audio/Plug-Ins (for every user of the Mac).
# The ROM and PROM files are never part of it.
set -euo pipefail

BUILD="${1:-build-universal}"
NAME="H3500 compatible"
VENDOR="Tranilaudio"
ID="com.tranilaudio.h3500compatible"
VERSION=$(sed -n 's/^project(H3500Plugin VERSION \([0-9.]*\).*/\1/p' plugin/CMakeLists.txt)
OUT="$HOME/Desktop/H3500-compatible-${VERSION}.pkg"

AU=$(find "$BUILD" -maxdepth 4 -path "*_artefacts/*" -name "$NAME.component" | head -1)
VST3=$(find "$BUILD" -maxdepth 4 -path "*_artefacts/*" -name "$NAME.vst3" | head -1)
[ -n "$AU" ] && [ -n "$VST3" ] || { echo "No built plugins found in '$BUILD'. Build first (see BUILD.md)."; exit 1; }
echo "AU:   $AU ($(lipo -archs "$AU/Contents/MacOS/"* 2>/dev/null))"
echo "VST3: $VST3 ($(lipo -archs "$VST3/Contents/MacOS/"* 2>/dev/null))"

W=$(mktemp -d)
trap 'rm -rf "$W"' EXIT
mkdir -p "$W/au/root" "$W/vst3/root" "$W/scripts" "$W/res" "$W/pkgs"
ditto "$AU" "$W/au/root/$NAME.component"
ditto "$VST3" "$W/vst3/root/$NAME.vst3"
xattr -cr "$W/au/root" "$W/vst3/root"

# after installing: make macOS (and so Logic) look at the Audio Units again
cat > "$W/scripts/postinstall" <<'EOF'
#!/bin/bash
killall -9 AudioComponentRegistrar 2>/dev/null || true
exit 0
EOF
chmod +x "$W/scripts/postinstall"

# one package per format; "not relocatable", or Installer may update a copy it finds elsewhere instead
# (written out in full: pkgbuild --analyze does not always list the bundle)
comp_plist() {   # $1 = bundle name inside the root, $2 = output file
    cat > "$2" <<EOP
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<array>
    <dict>
        <key>BundleHasStrictIdentifier</key><true/>
        <key>BundleIsRelocatable</key><false/>
        <key>BundleIsVersionChecked</key><false/>
        <key>BundleOverwriteAction</key><string>upgrade</string>
        <key>RootRelativeBundlePath</key><string>$1</string>
    </dict>
</array>
</plist>
EOP
}
comp_plist "$NAME.component" "$W/au/comp.plist"
comp_plist "$NAME.vst3" "$W/vst3/comp.plist"
pkgbuild --root "$W/au/root" --component-plist "$W/au/comp.plist" --install-location "/Library/Audio/Plug-Ins/Components" \
         --identifier "$ID.au" --version "$VERSION" --scripts "$W/scripts" "$W/pkgs/au.pkg"
pkgbuild --root "$W/vst3/root" --component-plist "$W/vst3/comp.plist" --install-location "/Library/Audio/Plug-Ins/VST3" \
         --identifier "$ID.vst3" --version "$VERSION" "$W/pkgs/vst3.pkg"

cat > "$W/res/welcome.txt" <<EOF
$NAME $VERSION by $VENDOR

An H3000/H3500 compatible effects unit as a plugin (Audio Unit for Logic Pro, VST3 for other hosts).

Under "Customise" you can choose which formats to install.

The plugin needs your own ROM and PROM files, which are not included. After installing, open the plugin and click
"ROM folder..." to choose the folder that holds them: the operating system ROM, effect ROM 5 (or MERGED_ROM5),
the effect ROMs U251, U252 and U253, and the six boot PROMs PROMSL1A ... PROMSL3B.

Requires macOS 11 or newer.
EOF

cat > "$W/distribution.xml" <<EOF
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>$NAME</title>
    <organization>$ID</organization>
    <welcome file="welcome.txt" mime-type="text/plain"/>
    <options customize="allow" require-scripts="false" hostArchitectures="arm64,x86_64"/>
    <domains enable_anywhere="false" enable_currentUserHome="false" enable_localSystem="true"/>
    <os-version min="11.0"/>
    <choices-outline>
        <line choice="au"/>
        <line choice="vst3"/>
    </choices-outline>
    <choice id="au" title="Audio Unit (Logic Pro, GarageBand, ...)" description="Installs $NAME.component in /Library/Audio/Plug-Ins/Components." start_selected="true">
        <pkg-ref id="$ID.au"/>
    </choice>
    <choice id="vst3" title="VST3 (Reaper, Ableton Live, Cubase, ...)" description="Installs $NAME.vst3 in /Library/Audio/Plug-Ins/VST3." start_selected="true">
        <pkg-ref id="$ID.vst3"/>
    </choice>
    <pkg-ref id="$ID.au" version="$VERSION">au.pkg</pkg-ref>
    <pkg-ref id="$ID.vst3" version="$VERSION">vst3.pkg</pkg-ref>
</installer-gui-script>
EOF

productbuild --distribution "$W/distribution.xml" --package-path "$W/pkgs" --resources "$W/res" "$OUT"
echo
echo "Installer: $OUT"
