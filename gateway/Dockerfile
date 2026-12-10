# syntax=docker/dockerfile:1.7
# Build context is the repository root because cmake/ and the portable core are shared with devices-sim.

FROM ubuntu:24.04 AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends build-essential cmake ninja-build git ca-certificates libpq-dev \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY CMakeLists.txt ./
COPY cmake ./cmake
COPY devices-sim/core ./devices-sim/core
COPY gateway ./gateway

# Own cache id: Compose builds images in parallel and a /build shared with devices-sim gets corrupted.
RUN --mount=type=cache,id=homemind-gateway-build,sharing=locked,target=/build \
    cmake -S . -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release -DHOMEMIND_BUILD_TESTS=ON \
          -DHOMEMIND_BUILD_SIM=OFF -DHOMEMIND_BUILD_GATEWAY=ON \
 && cmake --build /build --target gateway gateway-tests \
 && ctest --test-dir /build --output-on-failure \
 && install -D -m 0755 /build/gateway/gateway /out/gateway

# Only libpq is dynamic: it follows the distribution's security updates.
FROM ubuntu:24.04 AS runtime
RUN apt-get update \
 && apt-get install -y --no-install-recommends libpq5 \
 && rm -rf /var/lib/apt/lists/*
RUN useradd --system --uid 10001 --no-create-home homemind
COPY --from=build /out/gateway /usr/local/bin/gateway
USER homemind
ENTRYPOINT ["/usr/local/bin/gateway"]
