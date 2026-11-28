# Multi-stage static/minimal Linux container for jamt-engine (C++20)
FROM ubuntu:24.04 AS builder

RUN apt-get update && apt-get install -y --no-install-recommends \
    g++ cmake ninja-build pkg-config libpq-dev ca-certificates \
    && rm -rf /var/lib/apt/lists/*

WORKDIR /src/engine
COPY engine/ .

RUN cmake -S . -B /build -G Ninja \
      -DCMAKE_BUILD_TYPE=Release \
      -DJAMT_STATIC_LINK=ON \
      -DJAMT_ENABLE_TESTS=OFF \
    && cmake --build /build --target jamt-engine jamt-bench

FROM ubuntu:24.04 AS runtime
RUN apt-get update && apt-get install -y --no-install-recommends libpq5 ca-certificates \
    && rm -rf /var/lib/apt/lists/* \
    && useradd -m -s /usr/sbin/nologin jamt

WORKDIR /opt/jamt
COPY --from=builder /build/jamt-engine /usr/local/bin/jamt-engine
COPY --from=builder /build/jamt-bench  /usr/local/bin/jamt-bench
COPY src/data/donki-events.json /opt/jamt/donki-events.json

RUN mkdir -p /var/lib/jamt && chown -R jamt:jamt /var/lib/jamt /opt/jamt
USER jamt

EXPOSE 8080
ENTRYPOINT ["/usr/local/bin/jamt-engine"]
CMD ["--port", "8080", "--astronauts", "2000", "--hz", "20", "--storm", "3", "--data-dir", "/var/lib/jamt", "--donki-fallback", "/opt/jamt/donki-events.json"]
