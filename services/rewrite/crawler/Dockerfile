FROM debian:bookworm AS build
RUN apt-get update && apt-get install -y --no-install-recommends g++ cmake pkg-config libtorrent-rasterbar-dev libcurl4-openssl-dev && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY CMakeLists.txt main.cpp metrics.hpp ./
RUN cmake -S . -B /build -DCMAKE_BUILD_TYPE=Release && cmake --build /build --parallel 2
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends libtorrent-rasterbar2.0 libcurl4 ca-certificates && rm -rf /var/lib/apt/lists/*
COPY --from=build /build/crawler /usr/local/bin/crawler
USER 65532:65532
ENTRYPOINT ["/usr/local/bin/crawler"]
