# syntax=docker/dockerfile:1.7
# Build context is the repository root because cmake/ is shared with the gateway.

FROM ubuntu:24.04 AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends build-essential cmake ninja-build git ca-certificates \
      libcurl4-openssl-dev \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY CMakeLists.txt ./
COPY cmake ./cmake
COPY devices-sim ./devices-sim

# The build tree (including FetchContent downloads) lives in a BuildKit cache: rebuilding after a
# source change only recompiles our own files, not paho / spdlog / yaml-cpp / googletest.
# Each image needs its own cache id: Compose builds them in parallel and a shared /build gets corrupted.
RUN --mount=type=cache,id=homemind-devices-sim-build,sharing=locked,target=/build \
    cmake -S . -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release -DHOMEMIND_BUILD_TESTS=ON \
          -DHOMEMIND_BUILD_SIM=ON -DHOMEMIND_BUILD_GATEWAY=OFF \
 && cmake --build /build --target devices-sim devices-sim-tests \
 && ctest --test-dir /build --output-on-failure \
 && install -D -m 0755 /build/devices-sim/devices-sim /out/devices-sim

# Third-party libs are linked statically; only libcurl (system TLS stack and CA bundle) is dynamic.
FROM ubuntu:24.04 AS runtime
RUN apt-get update \
 && apt-get install -y --no-install-recommends libcurl4t64 ca-certificates \
 && rm -rf /var/lib/apt/lists/*
RUN useradd --system --uid 10001 --no-create-home homemind
COPY --from=build /out/devices-sim /usr/local/bin/devices-sim
COPY devices-sim/config/config.yaml /etc/homemind/config.yaml
ENV SIM_CONFIG=/etc/homemind/config.yaml
USER homemind
ENTRYPOINT ["/usr/local/bin/devices-sim"]
