# syntax=docker/dockerfile:1
ARG ALPINE_IMAGE=alpine:3.24
FROM ${ALPINE_IMAGE} AS build
RUN apk add --no-cache build-base cmake pkgconf boost-dev libtorrent-rasterbar-dev curl-dev
WORKDIR /src
COPY CMakeLists.txt main.cpp metrics.hpp ./
RUN cmake -S . -B /build -DCMAKE_BUILD_TYPE=Release \
 && cmake --build /build --parallel 2 \
 && strip --strip-unneeded /build/crawler

FROM ${ALPINE_IMAGE} AS runtime
RUN apk add --no-cache libstdc++ libgcc libtorrent-rasterbar libcurl ca-certificates
COPY --from=build /build/crawler /usr/local/bin/crawler
USER 65532:65532
# Verify loader/dependencies without starting DHT or requiring credentials.
RUN /usr/local/bin/crawler --version
ENTRYPOINT ["/usr/local/bin/crawler"]
