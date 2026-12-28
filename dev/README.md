# Development container

Authoritative build and test environment: Ubuntu 26.04 with Dovecot 2.4.2+.

```sh
docker compose -f dev/compose.yml run --rm dev bash -lc '
  cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
  cmake --build build --parallel
  ctest --test-dir build --output-on-failure
  scripts/check.sh
'
```

This container is for implementation and synthetic testing only. Live
verification against a real mail server is explicitly out of scope for the
implementation plan.
