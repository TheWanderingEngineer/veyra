# Veyra Sync server image (ADR-0003): static Go binary on distroless, non-root, linux/amd64 + linux/arm64.
#   docker buildx build --platform linux/amd64,linux/arm64 -t veyra-sync:VERSION .
# The builder runs on the build machine's own platform and cross-compiles (no QEMU needed).
# Base images are pinned by digest (NETWORK_ENDPOINTS B8); update both tag and digest together.

FROM --platform=$BUILDPLATFORM golang:1.27.4-alpine3.24@sha256:70bd7ddea8b6cbe5d6943cde279d6b67feb10cc924fb9100d1d8757c1575b280 AS build
ARG TARGETOS
ARG TARGETARCH
ARG VERSION=dev
WORKDIR /src
COPY go.mod go.sum ./
RUN go mod download && go mod verify
COPY . .
RUN CGO_ENABLED=0 GOOS=$TARGETOS GOARCH=$TARGETARCH \
    go build -trimpath -buildvcs=false -ldflags "-s -w -X main.version=${VERSION}" -o /out/veyra-sync ./cmd/veyra-sync

FROM gcr.io/distroless/static-debian12:nonroot@sha256:afa5c872c891853ca7fcf1f12c3edb23f7eeef36189728842dd51042ff57f7ab
COPY --from=build /out/veyra-sync /usr/local/bin/veyra-sync
USER 65532:65532
ENV VEYRA_SYNC_DATA=/data \
    VEYRA_SYNC_LISTEN=0.0.0.0:8788 \
    GOMEMLIMIT=64MiB
VOLUME ["/data"]
EXPOSE 8788
HEALTHCHECK --interval=30s --timeout=5s --start-period=10s --retries=3 CMD ["/usr/local/bin/veyra-sync", "healthcheck"]
ENTRYPOINT ["/usr/local/bin/veyra-sync"]
CMD ["serve"]
