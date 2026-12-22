FROM ubuntu:24.04 AS build
RUN apt-get update && apt-get install -y --no-install-recommends \
    g++ cmake make patch python3-markdown \
    libcurl4-openssl-dev libjpeg-dev libcjson-dev libmosquitto-dev \
    && rm -rf /var/lib/apt/lists/*
COPY app /app
ARG BUILD_VERSION=dev
RUN /app/build.sh /build "$BUILD_VERSION" && strip /build/aiote

FROM ubuntu:24.04
RUN apt-get update && apt-get install -y --no-install-recommends \
    ffmpeg jq ca-certificates libcurl4t64 libjpeg-turbo8 libcjson1 libmosquitto1 \
    && rm -rf /var/lib/apt/lists/* \
    && rm -f /usr/lib/*/libLLVM* /usr/lib/*/libgallium* # graphics drivers (180 MB), never used here
COPY --from=build /build/aiote /opt/aiote/aiote
COPY --from=build /build/sdcard /opt/aiote/sdcard
COPY app/wlan.ini /opt/aiote/wlan.ini
COPY app/upstream/Licence.md /opt/aiote/Licence.md
COPY run.sh /run.sh
RUN chmod +x /run.sh
CMD ["/run.sh"]
