# Build environment: the OpenIPC toolchain needs GLIBC 2.38, older hosts cannot run it directly.
# Built by custom/tools/docker_image.sh, the build scripts call it themselves.
FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential bc bison ca-certificates cmake cpio curl file flex gawk \
    libncurses-dev make patch perl python3 unzip xz-utils \
    && rm -rf /var/lib/apt/lists/*
