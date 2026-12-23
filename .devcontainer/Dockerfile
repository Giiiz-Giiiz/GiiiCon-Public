# Reproducible development environment: the exact ESP-IDF image pinned in
# toolchain.lock.json (tag + digest). `giii pins` fails if these drift apart.
FROM docker.io/espressif/idf:v5.5.4@sha256:b9f2d6ea1c19e0c9f7959bdb74a9e3c775642f9d0f3b841937c5fa3363db892b

ARG UV_VERSION=0.8.17
RUN apt-get update \
    && apt-get install -y --no-install-recommends clang-format clang-tidy ninja-build \
    && rm -rf /var/lib/apt/lists/* \
    && python3 -m pip install --no-cache-dir "uv==${UV_VERSION}"

# Host builds run as the container user; let git read the bind-mounted repo.
RUN git config --system --add safe.directory '*'
