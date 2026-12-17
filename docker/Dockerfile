FROM ubuntu:24.04
ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install -y --no-install-recommends \
    build-essential bc bison ca-certificates cpio curl file flex git \
    libncurses-dev lzop make perl python3 rsync unzip wget xz-utils \
    u-boot-tools gawk && rm -rf /var/lib/apt/lists/*
