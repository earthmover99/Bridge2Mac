#!/bin/bash
set -euo pipefail
res="$1"
tools="$res/outils"
licenses="$res/licences"
mkdir -p vendor "$tools" "$licenses"
archive=vendor/wine-11.23.tar.xz
if [[ ! -f "$archive" ]]; then
	curl -fLsS --retry 2 https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.23/wine-devel-11.23-macos-x64.tar.xz -o "$archive.part"
	mv "$archive.part" "$archive"
fi
echo "65b8b5c9a3efce2c9048e3f1210d2e16800266fd641b4ed608a74332fad23a40  $archive" | shasum -a 256 -c -
cp -X "$archive" "$res/wine-11.23.tar.xz"
opt="$(brew --prefix)/opt"
cp -X "$opt/sevenzip/libexec/7zz" "$opt/cabextract/bin/cabextract" "$opt/winetricks/bin/winetricks" "$tools/"
cp -X "$opt/sevenzip/License.txt" "$licenses/sevenzip.txt"
cp -X "$opt/sevenzip/copying.txt" "$licenses/sevenzip-copying.txt"
for pkg in winetricks cabextract xz zstd; do
	for doc in "$opt/$pkg"/COPYING* "$opt/$pkg"/LICENSE*; do
		if [[ -f "$doc" ]]; then cp -X "$doc" "$licenses/$pkg-${doc##*/}"; fi
	done
done
cp -X "$opt/innoextract/LICENSE" "$licenses/innoextract.txt"
embarquer_binaire() {
	local src="$1" dst="$tools/${1##*/}" dep
	if [[ -f "$dst" ]]; then return; fi
	cp -XL "$src" "$dst"
	chmod u+w "$dst"
	if [[ "$dst" == *.dylib ]]; then install_name_tool -id "@loader_path/${dst##*/}" "$dst"; fi
	while read -r dep; do
		case "$dep" in
			/usr/lib/*|/System/*|@loader_path/*) continue ;;
			/*)
				embarquer_binaire "$dep"
				install_name_tool -change "$dep" "@loader_path/${dep##*/}" "$dst"
				;;
			*) echo "Dépendance inconnue : $dep"; exit 1 ;;
		esac
	done < <(otool -L "$dst" | tail -n +2 | awk '{print $1}')
	codesign --force --sign - "$dst"
}
embarquer_binaire "$opt/innoextract/bin/innoextract"
"$tools/innoextract" --version
"$tools/7zz" i >/dev/null
"$tools/cabextract" --version
