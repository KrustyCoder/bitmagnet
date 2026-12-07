# syntax=docker/dockerfile:1
# Match build and runtime Alpine releases: musl binaries are built natively.
ARG ALPINE_IMAGE=alpine:3.24
FROM ${ALPINE_IMAGE} AS build
RUN apk add --no-cache build-base cmake pkgconf boost-dev curl-dev openssl-dev zstd-dev python3
WORKDIR /src
COPY CMakeLists.txt main.cpp test_http.py metadata.hpp metadata_test.cpp webui.hpp webui_extra.hpp webui_test.cpp adaptive_dictionary.hpp crossfiles.hpp adaptive_test.cpp ./
RUN cmake -S . -B /build -DCMAKE_BUILD_TYPE=Release \
 && cmake --build /build --parallel 2 \
 && ctest --test-dir /build --output-on-failure \
 && strip --strip-unneeded /build/backend

FROM ${ALPINE_IMAGE} AS runtime
RUN apk add --no-cache libstdc++ libgcc libcurl libcrypto3 libssl3 zstd-libs ca-certificates
COPY --from=build /build/backend /usr/local/bin/backend
USER 65532:65532
# Exercise the actual final-stage binary, dynamic linker and non-root user.
RUN /usr/local/bin/backend --self-test
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/backend"]
