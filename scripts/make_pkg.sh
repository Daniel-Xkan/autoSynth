#!/usr/bin/env bash
# Builds AutoSynth (Release, universal arm64 + x86_64) and packs it into a macOS installer:
#
#   AutoSynth.vst3       -> /Library/Audio/Plug-Ins/VST3
#   AutoSynth.component  -> /Library/Audio/Plug-Ins/Components
#   AutoSynth.app        -> /Applications
#
# Each one is a separate choice under the installer's "Customize" button (all on by default).
#
#   scripts/make_pkg.sh                  # version from a v* tag on HEAD, else CMake's project version
#   scripts/make_pkg.sh 1.2.0            # explicit version (a leading "v" is dropped)
#   SKIP_BUILD=1 scripts/make_pkg.sh     # package what is already in BUILD_DIR
#
# Environment:
#   BUILD_DIR   build folder (default: build-pkg)
#   OUT_DIR     where the .pkg goes (default: dist)
#   ARCHS       CMAKE_OSX_ARCHITECTURES (default: "arm64;x86_64")
#   JOBS        parallel build jobs (default: number of CPUs)
#   SKIP_BUILD  1 = do not configure/build, only package
#
# The installer is UNSIGNED: users have to get past Gatekeeper on first launch (see README,
# "Install"). Optional signing hooks, all off unless the variable is set:
#   CODESIGN_IDENTITY   "Developer ID Application: ..." -> signs the three bundles (default: ad-hoc)
#   PKG_SIGN_IDENTITY   "Developer ID Installer: ..."   -> productbuild --sign
#   NOTARY_PROFILE      notarytool keychain profile      -> notarise and staple the .pkg
set -euo pipefail
export COPYFILE_DISABLE=1  # no AppleDouble (._*) files in the payloads

root="$(cd "$(dirname "$0")/.." && pwd)"
build="${BUILD_DIR:-$root/build-pkg}"
out="${OUT_DIR:-$root/dist}"
archs="${ARCHS:-arm64;x86_64}"
jobs="${JOBS:-$(sysctl -n hw.ncpu)}"

# --- Version -------------------------------------------------------------------------------
version="${1:-}"
if [[ -z "$version" ]]; then
  version="$(git -C "$root" describe --tags --exact-match --match 'v*' 2>/dev/null || true)"
fi
if [[ -z "$version" ]]; then
  version="$(sed -nE 's/^project\(AutoSynth VERSION ([0-9][0-9.]*).*/\1/p' "$root/CMakeLists.txt" | head -1)"
fi
version="${version#v}"
if [[ -z "$version" ]]; then
  echo "make_pkg: could not work out a version; pass one as the first argument" >&2
  exit 1
fi
echo "make_pkg: AutoSynth $version ($archs)"

# --- Build ---------------------------------------------------------------------------------
if [[ "${SKIP_BUILD:-0}" != 1 ]]; then
  cmake -B "$build" -S "$root" -DCMAKE_BUILD_TYPE=Release -DCMAKE_OSX_ARCHITECTURES="$archs"
  cmake --build "$build" --config Release -j"$jobs" \
    --target AutoSynth_VST3 AutoSynth_AU AutoSynth_Standalone
fi

art="$build/AutoSynth_artefacts/Release"
vst3="$art/VST3/AutoSynth.vst3"
au="$art/AU/AutoSynth.component"
app="$art/Standalone/AutoSynth.app"
for b in "$vst3" "$au" "$app"; do
  [[ -d "$b" ]] || { echo "make_pkg: missing $b (build first, or unset SKIP_BUILD)" >&2; exit 1; }
done

echo "make_pkg: architectures"
for bin in "$vst3/Contents/MacOS/AutoSynth" "$au/Contents/MacOS/AutoSynth" "$app/Contents/MacOS/AutoSynth"; do
  echo "  $(lipo -archs "$bin")  ${bin#$art/}"
done

# --- Stage ---------------------------------------------------------------------------------
work="$build/pkg-work"
rm -rf "$work"
mkdir -p "$work"/{root-vst3,root-au,root-app,scripts-au,components} "$out"
ditto --noextattr --noqtn "$vst3" "$work/root-vst3/AutoSynth.vst3"
ditto --noextattr --noqtn "$au" "$work/root-au/AutoSynth.component"
ditto --noextattr --noqtn "$app" "$work/root-app/AutoSynth.app"

# --- Code signing -------------------------------------------------------------------------
# Default: ad-hoc signature (no certificate). The bundles are still "unidentified developer" to
# Gatekeeper, but each one carries a consistent signature over its whole contents, which Apple
# silicon needs to load them once the quarantine flag is cleared.
# Optional hook: set CODESIGN_IDENTITY to a Developer ID Application certificate to sign properly
# (hardened runtime + timestamp, ready for notarisation).
for b in "$work/root-vst3/AutoSynth.vst3" "$work/root-au/AutoSynth.component" "$work/root-app/AutoSynth.app"; do
  if [[ -n "${CODESIGN_IDENTITY:-}" ]]; then
    codesign --force --deep --options runtime --timestamp --sign "$CODESIGN_IDENTITY" "$b"
  else
    codesign --force --deep --sign - "$b"
  fi
  codesign --verify --deep --strict "$b"
done

# AU hosts cache the component list; restart the registrar so the new AU shows up.
cat > "$work/scripts-au/postinstall" <<'EOF'
#!/bin/sh
killall -9 AudioComponentRegistrar >/dev/null 2>&1 || true
exit 0
EOF
chmod 755 "$work/scripts-au/postinstall"

# --- Component packages --------------------------------------------------------------------
# Bundles are made non-relocatable so the installer always writes to the paths below, rather
# than "upgrading" a copy of the same bundle id it finds somewhere else (e.g. a build folder).
component_pkg() { # name, root, install location, [scripts dir]
  local name="$1" proot="$2" loc="$3" scripts="${4:-}"
  local plist="$work/$name.plist"
  pkgbuild --analyze --root "$proot" "$plist" >/dev/null
  local i=0
  while /usr/libexec/PlistBuddy -c "Print :$i" "$plist" >/dev/null 2>&1; do
    /usr/libexec/PlistBuddy -c "Delete :$i:BundleIsRelocatable" "$plist" >/dev/null 2>&1 || true
    /usr/libexec/PlistBuddy -c "Add :$i:BundleIsRelocatable bool false" "$plist"
    i=$((i + 1))
  done
  local args=(--root "$proot" --component-plist "$plist" --install-location "$loc"
              --identifier "com.autosynth.AutoSynth.pkg.$name" --version "$version")
  [[ -n "$scripts" ]] && args+=(--scripts "$scripts")
  pkgbuild "${args[@]}" "$work/components/AutoSynth-$name.pkg"
}
component_pkg vst3 "$work/root-vst3" /Library/Audio/Plug-Ins/VST3
component_pkg au   "$work/root-au"   /Library/Audio/Plug-Ins/Components "$work/scripts-au"
component_pkg app  "$work/root-app"  /Applications

# --- Product archive with a choice per component -------------------------------------------
cat > "$work/distribution.xml" <<EOF
<?xml version="1.0" encoding="utf-8"?>
<installer-gui-script minSpecVersion="2">
    <title>AutoSynth $version</title>
    <options customize="allow" require-scripts="false" hostArchitectures="arm64,x86_64"/>
    <domains enable_anywhere="false" enable_currentUserHome="false" enable_localSystem="true"/>
    <os-version min="11.0"/>
    <choices-outline>
        <line choice="vst3"/>
        <line choice="au"/>
        <line choice="app"/>
    </choices-outline>
    <choice id="vst3" title="VST3 plug-in" description="AutoSynth.vst3 in /Library/Audio/Plug-Ins/VST3">
        <pkg-ref id="com.autosynth.AutoSynth.pkg.vst3"/>
    </choice>
    <choice id="au" title="Audio Unit plug-in" description="AutoSynth.component in /Library/Audio/Plug-Ins/Components">
        <pkg-ref id="com.autosynth.AutoSynth.pkg.au"/>
    </choice>
    <choice id="app" title="Standalone app" description="AutoSynth.app in /Applications">
        <pkg-ref id="com.autosynth.AutoSynth.pkg.app"/>
    </choice>
    <pkg-ref id="com.autosynth.AutoSynth.pkg.vst3" version="$version" onConclusion="none">AutoSynth-vst3.pkg</pkg-ref>
    <pkg-ref id="com.autosynth.AutoSynth.pkg.au" version="$version" onConclusion="none">AutoSynth-au.pkg</pkg-ref>
    <pkg-ref id="com.autosynth.AutoSynth.pkg.app" version="$version" onConclusion="none">AutoSynth-app.pkg</pkg-ref>
</installer-gui-script>
EOF

pkg="$out/AutoSynth-$version-macOS.pkg"
rm -f "$pkg"
sign_args=()
# --- Optional hook: installer signing (needs a Developer ID Installer certificate) ---------
[[ -n "${PKG_SIGN_IDENTITY:-}" ]] && sign_args=(--sign "$PKG_SIGN_IDENTITY" --timestamp)
productbuild --distribution "$work/distribution.xml" --package-path "$work/components" \
  --version "$version" ${sign_args[@]+"${sign_args[@]}"} "$pkg"

# --- Optional hook: notarisation (needs signing above and a notarytool keychain profile) ---
if [[ -n "${NOTARY_PROFILE:-}" ]]; then
  xcrun notarytool submit "$pkg" --keychain-profile "$NOTARY_PROFILE" --wait
  xcrun stapler staple "$pkg"
fi

echo "make_pkg: wrote $pkg"
