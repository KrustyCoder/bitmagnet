FROM golang:1.25-bookworm AS build
WORKDIR /src
COPY go.mod *.go ./
RUN go mod tidy && go test ./... && CGO_ENABLED=0 go build -trimpath -o /backend .
FROM debian:bookworm-slim
RUN apt-get update && apt-get install -y --no-install-recommends ca-certificates && rm -rf /var/lib/apt/lists/*
COPY --from=build /backend /usr/local/bin/backend
USER 65532:65532
EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/backend"]
