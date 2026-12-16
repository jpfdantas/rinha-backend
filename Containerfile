FROM docker.io/library/debian:trixie-slim AS base

RUN apt-get update && apt-get install -y --no-install-recommends \
    bison \
    build-essential \
    ca-certificates \
    cmake \
    flex \
    m4 \
    meson \
    ninja-build \
    perl \
    pkg-config \
    python3 \
    python3-venv \
    && rm -rf /var/lib/apt/lists/*

RUN python3 -m venv /opt/conan \
    && /opt/conan/bin/pip install --no-cache-dir conan \
    && ln -s /opt/conan/bin/conan /usr/local/bin/conan

WORKDIR /workspace
ENV CONAN_HOME=/opt/conan-cache

COPY conanfile.txt ./
RUN conan profile detect && conan install . --output-folder=build --build=missing

COPY meson.build ./
COPY src ./src
COPY tests ./tests

FROM base AS test
RUN meson setup build --native-file build/conan_meson_native.ini -Dc_std=c23 -Dbuildtype=debugoptimized \
    && meson test -C build --print-errorlogs
RUN meson setup build-asan --native-file build/conan_meson_native.ini -Dc_std=c23 -Dbuildtype=debug -Db_sanitize=address,undefined \
    && meson test -C build-asan --print-errorlogs

FROM base AS builder
RUN meson setup build-release --native-file build/conan_meson_native.ini -Dc_std=c23 -Dbuildtype=release -Db_lto=true \
    && meson compile -C build-release \
    && cp build-release/rinha_server /tmp/rinha_server \
    && ldd /tmp/rinha_server

FROM docker.io/library/debian:trixie-slim AS runtime

RUN useradd --system --no-create-home --shell /usr/sbin/nologin rinha

COPY --from=builder /tmp/rinha_server /usr/local/bin/rinha_server

USER rinha
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/rinha_server"]
