FROM debian:bookworm AS build
RUN apt-get update && apt-get install -y --no-install-recommends g++ cmake pkg-config libboost-json1.81-dev libcurl4-openssl-dev libssl-dev libzstd-dev python3 && rm -rf /var/lib/apt/lists/*
WORKDIR /src
COPY CMakeLists.txt main.cpp test_http.py ./
RUN cmake -S . -B /build -DCMAKE_BUILD_TYPE=Release && cmake --build /build --parallel 2 && ctest --test-dir /build --output-on-failure
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends libcurl4 libssl3 libzstd1 libstdc++6 ca-certificates && rm -rf /var/lib/apt/lists/*
COPY --from=build /build/backend /usr/local/bin/backend
USER 65532:65532
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/backend"]
