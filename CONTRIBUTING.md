# Contributing

Cut topic branches from `develop`. Merge `develop` into `main` with
`--no-ff`. Use a Conventional Commit subject (`feat:`, `fix:`, `docs:`,
`test:`, `refactor:`, `perf:`, `ci:`, `build:`, `chore:`).

## Verification

The C library builds with Meson. The unit tests need cmocka. Without
cmocka they are skipped.

```console
meson setup build
meson compile -C build
meson test -C build --print-errorlogs
```

`just meson-test` runs that sequence when a configured build directory
already exists.

`crates/phronesis-sys` builds the vendored C with cargo. From that
directory:

```console
cargo fmt --all --check
cargo clippy --locked --all-targets -- -D warnings
cargo test --locked
```

The public header, the pixi workspace version, the crate version, and
the vendored header stay on `VERSION` and `API_VERSION`:

```console
./scripts/check-version.sh
```

Workflow actions are pinned to full commit SHAs:

```console
python3 scripts/check_workflow_pins.py
```

## Changelog

Do not edit `CHANGELOG.md` in a pull request. Add one fragment under
`changelog.d/` per change, named `<PR number>.<type>.md`. The type is
one of `feature`, `bugfix`, `doc`, `removal`, or `misc`. A change with
no pull request yet can use `+<slug>.<type>.md`. Write the fragment as
the bullet body, with no leading dash. At release time
`uvx towncrier build --yes --version X.Y.Z` collects the fragments into
`CHANGELOG.md` and removes them.

## Workflows

Every `.github/workflows/*.yml` file pins each `uses:` reference to a
40-character commit SHA and declares a top-level `permissions:` block.

## Security

Report vulnerabilities in private. See [SECURITY.md](SECURITY.md).
