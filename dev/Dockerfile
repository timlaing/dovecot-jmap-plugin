FROM ubuntu:26.04

ENV DEBIAN_FRONTEND=noninteractive
RUN apt-get update && apt-get install --yes --no-install-recommends \
    apache2 \
    build-essential \
    ca-certificates \
    cmake \
    curl \
    dovecot-core \
    dovecot-dev \
    gcovr \
    git \
    lintian \
    nginx \
    python3 \
    python3-pip \
    python3-pytest \
    shellcheck \
    systemd \
  && rm -rf /var/lib/apt/lists/*

WORKDIR /workspace
CMD ["/bin/bash"]
