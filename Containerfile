FROM docker.io/library/debian:trixie-slim AS toolchain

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

FROM toolchain AS deps

WORKDIR /workspace
ENV CONAN_HOME=/opt/conan-cache

COPY conanfile.txt conan.lock ./
RUN conan profile detect && conan install . --lockfile=conan.lock --output-folder=build --build=missing

FROM deps AS source

COPY meson.build ./
COPY src ./src
COPY tests ./tests

FROM source AS test

RUN meson setup build \
        --native-file build/conan_meson_native.ini \
        -Dc_std=c23 \
        -Dbuildtype=debugoptimized \
    && meson test -C build --print-errorlogs

RUN meson setup build-asan \
        --native-file build/conan_meson_native.ini \
        -Dc_std=c23 \
        -Dbuildtype=debug \
        -Db_sanitize=address,undefined \
    && meson test -C build-asan --print-errorlogs

FROM source AS builder

RUN meson setup build-release \
        --native-file build/conan_meson_native.ini \
        -Dc_std=c23 \
        -Dbuildtype=release \
        -Db_lto=true \
        -Dstrip=true \
    && meson compile -C build-release rinha_server \
    && ldd build-release/rinha_server

FROM gcr.io/distroless/base-nossl-debian13:nonroot AS runtime

COPY --from=builder --chown=65532:65532 \
    /workspace/build-release/rinha_server /usr/local/bin/rinha_server
COPY --chown=65532:65532 \
    db/migrations /usr/local/share/rinha/migrations

USER nonroot
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/rinha_server"]
