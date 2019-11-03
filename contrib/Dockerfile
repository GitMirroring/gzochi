# Dockerfile for a gzochi build environment with all dependencies.
#
# Also available on Docker Hub under:
# https://hub.docker.com/r/juliangraham/gzochi-build/

FROM debian:stable-slim
MAINTAINER Julian Graham "joolean@undecidable.net"

RUN apt-get update
RUN apt-get -y install autoconf automake git guile-2.0-dev libdb-dev \
    libglib2.0-dev libmicrohttpd-dev libncurses5-dev libsdl1.2-dev libtool \
    make pkg-config texinfo zlib1g-dev
