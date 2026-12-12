# Multi-stage build for the rc-phase-scan service.
# The solver core is a dependency-free C++17 library; the HTTP front-end is a
# tiny native binary.  STATIC=1 yields fully static release executables whose
# peak RSS for a 65536-bit x 64-gear sweep is a few MiB (<= 16 MiB requirement).

FROM gcc:12-bookworm AS builder

WORKDIR /src

# Build inputs first for better layer caching.
COPY Makefile ./
COPY include ./include
COPY src ./src

# Build static release binaries + static/shared solver library and run the
# in-binary anchor self-test during image construction.
RUN make -j"$(nproc)" all STATIC=1 \
    && ./build/rcscan selftest

FROM debian:12-slim AS runtime

# Static binaries need no extra runtime packages; keep the base for exec/debug.
COPY --from=builder /src/build/rcserve /usr/local/bin/rcserve
COPY --from=builder /src/build/rcscan  /usr/local/bin/rcscan
COPY --from=builder /src/build/librcsolver.a /usr/local/lib/librcsolver.a
COPY --from=builder /src/build/librcsolver.so /usr/local/lib/librcsolver.so
COPY --from=builder /src/include/rcsolver /usr/local/include/rcsolver

EXPOSE 8080
ENV RC_PORT=8080 \
    RC_HOST=0.0.0.0

# Lightweight container health check using the service's own /healthz via the
# preinstalled? debian:12-slim has no curl/wget. Use the rcscan? No HTTP client.
# The benchmark harness performs its own HTTP readiness polling; no HEALTHCHECK
# is declared to avoid installing packages in the runtime image.

ENTRYPOINT ["/usr/local/bin/rcserve"]
CMD ["--host", "0.0.0.0", "--port", "8080"]
