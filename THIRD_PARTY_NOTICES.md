# Third-party notices

This repository contains no vendored third-party source code.

Runtime dependencies are provided by the system:

- **Dovecot** - LGPL-2.1 (development headers and `libdovecot`; see
  <https://dovecot.org/>). Not bundled; installed separately on the target host.

Documentation build dependencies (`mkdocs-material` and its transitive
packages) are declared in `pyproject.toml` and resolved in `uv.lock`; they are
not part of the shipped plugin package.
