# Development workflow

Read [AGENTS.md](https://github.com/timlaing/dovecot-jmap-plugin/blob/main/AGENTS.md)
and
[CONTRIBUTING.md](https://github.com/timlaing/dovecot-jmap-plugin/blob/main/CONTRIBUTING.md)
first.

1. Pick one `roadmap` issue (`Rnn`) from the [roadmap](../roadmap.md).
2. Create a branch `roadmap/rNN-short-name` from current `main`.
3. Work inside the Docker development environment:
   `docker compose -f dev/compose.yml run --rm dev bash`
4. Run the full local baseline:

   ```sh
   cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
   cmake --build build --parallel
   ctest --test-dir build --output-on-failure
   scripts/check.sh
   ```

5. Open a PR into `main` using `.github/PULL_REQUEST_TEMPLATE.md`, linking the
   issue (`Closes #N`) and setting a Release Drafter label.
6. Wait for `CI / gate`, Docs and security checks plus independent review on
   the current head; resolve review threads and request re-review after fixes.
7. Squash merge only; delete the merged local branch.

Never use `--no-verify`, bypass branch protection, or commit secrets, real
mail, hostnames or organization identities.
