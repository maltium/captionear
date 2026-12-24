# Builds the AppImage. Debian 12 is the oldest Debian whose Qt is new enough
# (6.4), so what is built here runs on it and on anything newer.
FROM debian:12-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
      build-essential cmake ninja-build pkg-config git ca-certificates curl python3 patchelf squashfs-tools file \
      qt6-base-dev qt6-l10n-tools libgl-dev qt6-gtk-platformtheme \
      libpipewire-0.3-dev libx11-dev libxcomposite-dev libvulkan-dev \
    && rm -rf /var/lib/apt/lists/*

# llama.cpp needs newer Vulkan headers than Debian 12 has. Only the headers come
# from Debian 13: a library from there wouldn't run on Debian 12.
RUN sed 's/bookworm/trixie/g' /etc/apt/sources.list.d/debian.sources > /tmp/trixie.sources \
    && options="-o Dir::Etc::sourcelist=/tmp/trixie.sources -o Dir::Etc::sourceparts=- -o Dir::State::lists=/tmp/lists" \
    && mkdir -p /tmp/lists/partial /tmp/headers && cd /tmp/headers \
    && apt-get $options update && apt-get $options download libvulkan-dev \
    && dpkg-deb -x libvulkan-dev_*.deb . && mkdir -p /opt/vulkan && mv usr/include /opt/vulkan/include \
    && rm -rf /tmp/lists /tmp/headers /tmp/trixie.sources
