# SPDX-License-Identifier: GPL-3.0-or-later
# SPDX-FileCopyrightText: 2026 The NOR Browser authors
#
# Dev container for NØR Browser LINUX development and testing in
# GitHub Codespaces (and any editor speaking the devcontainer spec).
#
# Scope note: Codespaces runs Linux containers ONLY — it can never
# produce or validate Windows builds. Native Windows builds run on the
# windows-latest MSVC job in .github/workflows/ci.yml.
#
# Based on ubuntu:22.04 (glibc 2.35) so binaries built here match the
# CI/release baseline (the oldest glibc supported by Qt 6.8 binaries).
FROM ubuntu:22.04

ENV DEBIAN_FRONTEND=noninteractive

# System toolchain, Qt WebEngine runtime libraries, test helpers.
RUN apt-get update -qq && \
    apt-get install -y --no-install-recommends \
      build-essential clangd clang-tidy \
      curl git ca-certificates file binutils \
      python3 python3-pip \
      xvfb xauth \
      libgl1 libegl1 libopengl0 libglx0 libglvnd0 \
      libfontconfig1 libfreetype6 libglib2.0-0 \
      libx11-6 libx11-xcb1 libxcb1 libxcb-cursor0 libxcb-glx0 \
      libxcb-icccm4 libxcb-image0 libxcb-keysyms1 libxcb-randr0 \
      libxcb-render0 libxcb-render-util0 libxcb-shape0 \
      libxcb-shm0 libxcb-sync1 libxcb-xfixes0 libxcb-xkb1 \
      libxkbcommon0 libxkbcommon-x11-0 libxext6 libxfixes3 \
      libxi6 libxtst6 libxcomposite1 libxdamage1 libxrandr2 \
      libgbm1 libdrm2 libnss3 libnspr4 libasound2 libdbus-1-3 \
      libcups2 less vim sudo && \
    rm -rf /var/lib/apt/lists/*

# CMake ≥ 3.21 / Ninja from pip (apt's 3.22 also works; pip's is newer).
RUN pip3 install --no-cache-dir aqtinstall ninja cmake

# Rust toolchain: rustup with the project-pinned 1.99.1
# (adblock-sys/rust-toolchain.toml) as default.
ENV RUSTUP_HOME=/usr/local/rustup CARGO_HOME=/usr/local/cargo
RUN curl -sSf https://sh.rustup.rs | sh -s -- -y --profile minimal \
      --default-toolchain 1.99.1 --no-modify-path && \
    chmod -R a+rwX /usr/local/rustup /usr/local/cargo

# Qt 6.8.3 with WebEngine (same install the CI uses) → /opt/Qt.
RUN aqt install-qt linux desktop 6.8.3 linux_gcc_64 \
      -m qtwebengine qtshadertools -O /opt/Qt && \
    rm -rf /tmp/*

ENV PATH="/usr/local/cargo/bin:/opt/Qt/6.8.3/gcc_64/bin:${PATH}"
ENV CMAKE_PREFIX_PATH=/opt/Qt/6.8.3/gcc_64
# Headless Qt for tests/CLIs; use xvfb-run for the real browser UI.
ENV QT_QPA_PLATFORM=offscreen QTWEBENGINE_DISABLE_SANDBOX=1

WORKDIR /workspaces/N-R-Browser
