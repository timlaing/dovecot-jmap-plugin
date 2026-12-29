FROM ubuntu:26.04

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install --yes --no-install-recommends \
    build-essential \
    cmake \
    dovecot-core \
    dovecot-dev \
    lintian \
    python3 \
    python3-pytest \
    python3-pip \
    shellcheck \
    git \
    curl \
    ca-certificates \
  && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace
CMD ["/bin/bash"]
