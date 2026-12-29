#!/bin/sh
# The Docker image for all builds: created from custom/docker/Dockerfile if it does not exist yet.
# The build scripts call this themselves; by hand it is needed only to rebuild the image:
#
#   custom/tools/docker_image.sh --rebuild
#
# --network host: on some hosts DNS does not work in the default Docker network.
set -eu

PROJ=$(cd "$(dirname "$0")/../.." && pwd)
IMAGE=${IMAGE:-ipcam-build:24.04}

command -v docker > /dev/null || { echo "docker not found: install Docker" >&2; exit 1; }
if [ "${1:-}" != --rebuild ] && docker image inspect "$IMAGE" > /dev/null 2>&1; then
    exit 0
fi
echo "== building the Docker image $IMAGE"
exec docker build --network host -t "$IMAGE" "$PROJ/custom/docker"
