#!/bin/bash
# Makes dist/Captionear-<version>-x86_64.AppImage and dist/captionear_<version>_amd64.deb.
# Needs only Docker.
set -euo pipefail
cd "$(dirname "$(readlink -f "$0")")/.."

if [ "${1:-}" != inside ]; then
    docker build -t captionear-build packaging
    mkdir -p build-packages dist
    exec docker run --rm --user "$(id -u):$(id -g)" -e HOME=/tmp \
        -v "$PWD:/src:ro" -v "$PWD/build-packages:/build" -v "$PWD/dist:/dist" \
        captionear-build /src/packaging/build-packages.sh inside
fi

# --- From here on, inside the container.
runtime_url=https://github.com/AppImage/type2-runtime/releases/download/20251108/runtime-x86_64
runtime_sha256=2fca8b443c92510f1483a883f60061ad09b46b978b2631c807cd873a47ec260d

cmake -S /src -B /build -G Ninja -DCAPTIONEAR_PORTABLE=ON -DVulkan_INCLUDE_DIR=/opt/vulkan/include
nice cmake --build /build
QT_QPA_PLATFORM=offscreen ctest --test-dir /build --output-on-failure

version=$(sed -n 's/^CMAKE_PROJECT_VERSION:STATIC=//p' /build/CMakeCache.txt)

# --- The AppImage, which brings Qt along.
app=/build/AppDir
rm -rf "$app"
mkdir -p "$app"/usr/{bin,lib,plugins,share/applications,share/icons/hicolor/scalable/apps,share/icons/hicolor/256x256/apps,share/doc}
install -s /build/src/captionear "$app/usr/bin/captionear"
printf '[Paths]\nPrefix = ..\nPlugins = plugins\n' > "$app/usr/bin/qt.conf"
install -m 755 /src/packaging/AppRun "$app/AppRun"
install -m 644 /src/packaging/captionear.desktop "$app/usr/share/applications/"
install -m 644 /src/packaging/captionear.desktop "$app/"
install -m 644 /src/icons/captionear.svg "$app/usr/share/icons/hicolor/scalable/apps/"
install -m 644 /src/icons/captionear-256.png "$app/usr/share/icons/hicolor/256x256/apps/captionear.png"
install -m 644 /src/icons/captionear-256.png "$app/captionear.png"
ln -s captionear.png "$app/.DirIcon"
install -D -m 644 -t "$app/usr/share/doc/captionear" /src/LICENSE /src/licences/*.txt

# libqgtk3 follows the desktop's light or dark theme. Without GTK on the system
# Qt simply does without it.
qt=/usr/lib/x86_64-linux-gnu/qt6/plugins
for plugin in platforms/libqxcb.so platformthemes/libqgtk3.so tls/libqopensslbackend.so \
              platforminputcontexts/libcomposeplatforminputcontextplugin.so platforminputcontexts/libibusplatforminputcontextplugin.so; do
    install -D -m 644 "$qt/$plugin" "$app/usr/plugins/$plugin"
done

# What has to come from the system: libraries that belong to its drivers,
# services or desktop, or that other system libraries need in their own version.
# After https://github.com/AppImage/AppImages/blob/master/excludelist
system='^(ld-linux.*|lib(c|m|dl|rt|pthread|resolv|util|gcc_s|stdc\+\+)\.so.*|lib(GL|EGL|GLX|GLdispatch|OpenGL|drm|gbm|vulkan)\.so.*'
system+='|lib(X11|X11-xcb|xcb|Xau|Xdmcp|Xext|Xcomposite|ICE|SM|wayland-.*)\.so.*|lib(pipewire.*|dbus-1|systemd|asound)\.so.*'
system+='|lib(glib|gobject|gio|gmodule|gthread)-2\.0\.so.*|lib(fontconfig|freetype|harfbuzz|fribidi|expat|z|png16|uuid|com_err)\.so.*'
system+='|lib(ssl|crypto|cap|gcrypt|gpg-error|lz4|lzma|zstd|ffi|pcre2-8|bsd|md|selinux|mount|blkid|graphite2|brotli.*)\.so.*)$'
bundle() {  # everything a file needs that isn't on that list
    ldd "$1" | awk '$2 == "=>" && $3 ~ /^\// {print $1, $3}' | while read -r name path; do
        if [[ $name =~ $system ]] || [ -e "$app/usr/lib/$name" ]; then continue; fi
        install -m 644 "$path" "$app/usr/lib/$name"
        package=$(dpkg -S "*/$(basename "$(readlink -f "$path")")" 2>/dev/null | head -1 | cut -d: -f1)
        install -D -m 644 "/usr/share/doc/$package/copyright" "$app/usr/share/doc/$package/copyright"
    done
}
bundle "$app/usr/bin/captionear"
for plugin in "$app"/usr/plugins/*/*.so; do
    [[ $plugin == *libqgtk3* ]] || bundle "$plugin"
done
# Each file finds its neighbours by itself, so that programs we open, such as the
# browser, don't inherit a changed library path.
patchelf --force-rpath --set-rpath '$ORIGIN/../lib' "$app/usr/bin/captionear"
for library in "$app"/usr/lib/*; do patchelf --force-rpath --set-rpath '$ORIGIN' "$library"; done
for plugin in "$app"/usr/plugins/*/*.so; do patchelf --force-rpath --set-rpath '$ORIGIN/../../lib' "$plugin"; done

runtime=/build/runtime-x86_64
[ -e "$runtime" ] || curl -sSfL -o "$runtime" "$runtime_url"
echo "$runtime_sha256  $runtime" | sha256sum --check --quiet

image="/dist/Captionear-$version-x86_64.AppImage"
rm -f /build/app.squashfs
mksquashfs "$app" /build/app.squashfs -all-root -noappend -comp zstd -Xcompression-level 19 -quiet -no-progress
cat "$runtime" /build/app.squashfs > "$image"
chmod +x "$image"

# --- The Debian package, which uses the system's Qt.
deb=/build/deb
rm -rf "$deb"
mkdir -p "$deb"/{debian,root/DEBIAN}
root=$deb/root
install -D -s /build/src/captionear "$root/usr/bin/captionear"
install -D -m 644 -t "$root/usr/share/applications" /src/packaging/captionear.desktop
install -D -m 644 -t "$root/usr/share/icons/hicolor/scalable/apps" /src/icons/captionear.svg
for size in 16 22 24 32 48 64 128 256; do
    install -D -m 644 "/src/icons/captionear-$size.png" "$root/usr/share/icons/hicolor/${size}x$size/apps/captionear.png"
done
install -D -m 644 -t "$root/usr/share/doc/captionear" /src/licences/*.txt
install -m 644 /src/LICENSE "$root/usr/share/doc/captionear/copyright"

# Works out which packages, and how new, the program's libraries come from.
printf 'Source: captionear\n\nPackage: captionear\nArchitecture: amd64\n' > "$deb/debian/control"
depends=$(cd "$deb" && dpkg-shlibdeps -O root/usr/bin/captionear | sed -n 's/^shlibs:Depends=//p')
[ -n "$depends" ]
cat > "$root/DEBIAN/control" <<END
Package: captionear
Version: $version
Architecture: amd64
Maintainer: The Captionear authors <maltium@users.noreply.github.com>
Homepage: https://github.com/maltium/captionear
Section: sound
Priority: optional
Installed-Size: $(du -sk "$root/usr" | cut -f1)
Depends: $depends
Recommends: pipewire, mesa-vulkan-drivers | vulkan-icd, qt6-gtk-platformtheme
Description: Live subtitles for whatever your PC is playing
 Writes down what an app, the whole PC or a microphone says while it plays, and
 translates it if you like. Works on this PC alone: no audio is sent anywhere.
 The models it needs are downloaded the first time it starts.
END
package=/dist/captionear_${version}_amd64.deb
dpkg-deb --root-owner-group -Zxz --build "$root" "$package" >/dev/null
ls -lh "$image" "$package"
