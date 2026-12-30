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
    lintian \
    nginx \
    openssl \
    systemd \
    systemd-sysv \
  && rm -rf /var/lib/apt/lists/* \
  # Allow systemd service actions inside the privileged disposable test container.
  && printf '#!/bin/sh\nexit 0\n' > /usr/sbin/policy-rc.d \
  && chmod 0755 /usr/sbin/policy-rc.d \
  && systemctl set-default multi-user.target

WORKDIR /workspace
STOPSIGNAL SIGRTMIN+3
CMD ["/lib/systemd/systemd"]
