# Debian 12 (glibc 2.36, gcc 12.2): the same cross compiler the installed RG DS build came from.
FROM debian:bookworm
RUN apt-get update && apt-get install -y --no-install-recommends patch \
      gcc-aarch64-linux-gnu g++-aarch64-linux-gnu cmake make git ca-certificates python3 file \
    && rm -rf /var/lib/apt/lists/*
