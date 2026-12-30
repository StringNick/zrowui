# Linux for the engine without a Linux machine: Blood, Clang and a Vulkan driver in software. See `run.sh`.
FROM debian:trixie-slim
RUN apt-get update && apt-get install -y --no-install-recommends \
    ca-certificates clang curl fonts-dejavu-core fonts-noto-core git libc++-dev libvulkan1 lld llvm mesa-vulkan-drivers procps rsync xz-utils zstd \
    libharfbuzz-dev libwayland-dev libxkbcommon-dev && rm -rf /var/lib/apt/lists/*
ARG BLOOD
RUN curl -fsSL -o /tmp/install.sh https://github.com/anomalyco/blood/raw/HEAD/tools/install/install.sh && sh /tmp/install.sh --version "$BLOOD"
ENV PATH=/root/.blood/bin:/usr/local/bin:/usr/bin:/bin
WORKDIR /work
