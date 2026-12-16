FROM docker.io/library/debian:trixie-slim AS base

ARG BAZELISK_VERSION=1.31.0
ARG TARGETARCH=amd64

RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential \
    ca-certificates \
    curl \
    python3 \
    unzip \
    zip \
    && rm -rf /var/lib/apt/lists/*

RUN arch="${TARGETARCH}"; \
    if [ -z "${arch}" ]; then \
        case "$(uname -m)" in \
            x86_64) arch="amd64" ;; \
            aarch64) arch="arm64" ;; \
            *) echo "Unsupported arch: $(uname -m)" >&2; exit 1 ;; \
        esac; \
    fi; \
    curl -fsSL -o /usr/local/bin/bazel \
        "https://github.com/bazelbuild/bazelisk/releases/download/v${BAZELISK_VERSION}/bazelisk-linux-${arch}" \
    && chmod +x /usr/local/bin/bazel

WORKDIR /workspace

COPY .bazelversion .bazelrc .bazelignore BUILD.bazel MODULE.bazel ./
COPY tools ./tools
COPY src ./src
COPY tests ./tests

FROM base AS test
RUN bazel test //... && bazel test --config=asan //...

FROM base AS builder
RUN bazel build --config=opt //src:rinha_server \
    && cp bazel-bin/src/rinha_server /tmp/rinha_server \
    && ldd /tmp/rinha_server

FROM docker.io/library/debian:trixie-slim AS runtime

RUN useradd --system --no-create-home --shell /usr/sbin/nologin rinha

COPY --from=builder /tmp/rinha_server /usr/local/bin/rinha_server

USER rinha
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/rinha_server"]
