# syntax=docker/dockerfile:1.7

FROM ubuntu:24.04 AS build
RUN apt-get update \
 && apt-get install -y --no-install-recommends build-essential cmake ninja-build git ca-certificates \
 && rm -rf /var/lib/apt/lists/*

WORKDIR /src
COPY CMakeLists.txt ./
COPY cmake ./cmake
COPY devices-sim ./devices-sim

RUN --mount=type=cache,target=/build \
    cmake -S . -B /build -G Ninja -DCMAKE_BUILD_TYPE=Release -DHOMEMIND_BUILD_TESTS=ON \
 && cmake --build /build --target devices-sim devices-sim-tests \
 && ctest --test-dir /build --output-on-failure \
 && install -D -m 0755 /build/devices-sim/devices-sim /out/devices-sim

FROM ubuntu:24.04 AS runtime
RUN useradd --system --uid 10001 --no-create-home homemind
COPY --from=build /out/devices-sim /usr/local/bin/devices-sim
COPY devices-sim/config/config.yaml /etc/homemind/config.yaml
ENV SIM_CONFIG=/etc/homemind/config.yaml
USER homemind
ENTRYPOINT ["/usr/local/bin/devices-sim"]
