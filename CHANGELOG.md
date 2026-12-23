# Changelog

<!-- towncrier release notes start -->

## 0.4.0 (2026-12-23)

### Features

- `-Dplayground=true` builds the WebAssembly evaluator of `playground/` with `emcc`, from the library's own source list, and `meson test` then runs it on the fixtures in Node. `-Dplayground_trace=true` compiles in its trace ring. Until now both options only printed a message. The evaluator also loads the opt-in `seat.janet`, so the reasons 17, 18 and 19 can be reached in it.

### Fixes

- `playground/wasm/build.sh` builds the evaluator again: its own source list missed `beneath.c`, so the module did not link. The script now runs the Meson build. The trace of a refusal names the pack that answered and the argv words its rule turned on, and the `curl_sh_deny` fixture has the pipe that `curl-pipe-shell` needs.
- `policy/seat.janet` holds the whole default law again. The rules for credential reads (`reads-credential`, `credential-count`, `credential-mention`), whole trees (`mv-tree-outside`, `rsync-delete-outside`) and the seat's own files (`seat-guard-path`) were only in `policy/shell.janet`, so a host that loaded `seat.janet` alone let such a line run.


## 0.3.3 (2026-12-18)

### Fixes

- Pass the bound agent ID `(hi, lo)` through `ljos_phronesis_check_shell` instead of hardcoding agent `...0001`, and reject zero or non-hex agent IDs before binding.
- Reject argv words containing NUL bytes as `InvalidInput` and fail closed on `capn_text` overflow or `capn_set_text` errors.
- Emit static archive link flags in dependency order (`phronesis`, `capnp_janet`, `janet_amalg`, `capnp_c`) in `phronesis-sys/build.rs` for single-pass linkers.
- Scope `git push` flags to the `push` subcommand, honor `--dry-run`/`--no-dry-run` and valued options, and only split `=` on long git push options so `-o=opt` does not consume the next word.
- Align `shell-read` credential patterns, `ljos` config segment checks, `.curlrc`, and `curl` `--json`/`--data-ascii` handling with `ljos-policyd`, track redirection state and GNU long options, keep operands after bare `>`, track `gawk --load` as a file read, and preserve lone `yq` files before redirections.
- Serialize `PHRONESIS_*` env mutations in `phronesis-sys` tests.


## 0.3.2 (2026-12-17)

### Fixes

- Remove duplicate scratch `.capnp` copies from `crates/phronesis-sys/vendor/capnp/` (keeping `schema/policy.capnp` and `schema/util.capnp` as the single schema source of truth alongside the vendored generated C/H files) and clean them in `crates/phronesis-sys/scripts/vendor-refresh.sh`.


## 0.3.1 (2026-12-16)

### Fixes

- Harden `install_pack_in` with temp-file writes, `sync_all`, atomic renames, and parent-directory fsync before publishing `.complete`.
- Add PID-staggered exponential backoff in `bind` and pre-size FFI argument vectors in `check_shell`.


## 0.3.0 (2026-12-16)

### Features

- A `--force-with-lease` push onto a branch other than main, master or develop warns as `git-force-push` instead of passing silently. A raw disk command behind `env` or another wrapper is `raw-disk`.
- A download saved by a redirection or `tee` and run later on the line is `curl-pipe-shell`, as is one run through `busybox`, `eval` or `sh -c`. `perl -I DIR` and `ruby -I DIR` name no program.
- A rule can warn instead of refuse: a hit tagged `:warn` runs the line and the entry answers `allow` with `warn: ID`, unless another rule refuses it. A download piped into Python warns as `curl-pipe-shell`; a `find` delete inside the work tree or under /tmp warns and one outside it refuses; an interpreter reading its program from `/proc/self/fd/0` or `/dev/fd/0` reads the pipe. A refusal anywhere on a line wins over a warning, and the irreversible checks run first.
- A write onto a file the seat keeps for itself warns as `seat-guard-path: PATH`: the agent hook files, the ljos and ljos-policyd config directories, the ljos git hooks directory and the global git config, written by a redirection, tee, cp, mv, dd, sed -i, tar or unzip into the directory, an inline program, or `core.hooksPath` set globally. A link made with `ln` earlier on the line is followed.
- An inline python, perl, ruby, node, deno or bun program whose text names a credential store asks (`credential-mention`).
- The pack refuses `rsync --delete` over a whole tree outside the work tree and names `mv` of a whole tree onto /dev/null or outside it (`mv-tree-outside`). Ported from ljos-policyd's built-in table, case for case; the host hands paths inside the work tree as relative ones.
- The pack refuses a read or an upload of a credential store: a file reader (cat, head, grep, cp, dd, base64 and the rest), a `<` redirect, or a curl or wget upload naming `.ssh`, `.aws`, `.gnupg`, `/etc/shadow` and the other stores. A `wc` that only counts is `credential-count`, which a host may publish as a warning. This is the rule ljos-policyd's built-in table carried, case for case.
- The pack's danger and tree rules answer with the rule id alone (`rm-rf-outside-tmp`, `git-force-push`, `sudo`), the token ljos-policyd publishes. Further, ported from its built-in table: `find -exec rm` is `find-exec-rm` apart from `find-delete`; a download piped into Python is `curl-pipe-python`; a recursive rm, srm, wipe or trash of `/` or a home directory, and a delete behind strace or another tracer, is `rm-rf-outside-tmp`; a git `-c` value git runs, or an alias naming the subcommand, is judged as what it runs; and a privilege runner is judged by the command it runs first.
- `git restore` reads its flags as git does: short clusters with `-s` taking the rest, `--no-` forms, `=` on a flag that takes none (git rejects the line), and `--` ending options. `curl -O` of a URL with no file name, then `sh FILE`, is `curl-pipe-shell`.
- `git stash drop` warns as `git-stash-drop`. A download piped into `php php://stdin`, or into Python past `-W` or `-X` and its value, reads the pipe.
- `rm` and `git` long options are read with their unique abbreviations (`rm --rec --for`, `git push --mir`, `git reset --har`). `git checkout -f` and `git switch --discard-changes` warn as `git-discard-worktree`, and `git-filter-repo` warns as `git-history-rewrite`. A delete behind a wrapper or in a `sh -c` script under `find -exec` or `xargs` is `find-exec-rm` or `feeder-rm`. A find `-delete` before its name test deletes everything it reaches.
- `xargs` or `parallel` running a delete warns as `feeder-rm`; `parallel rm -rf ::: /` is judged as that delete. `git clean` is `git-clean-force` only with both force and directories and no dry run. `timeout DURATION` is a wrapper, and Node's `--require` takes a value.

### Fixes

- Binding a seat writes its slot through a temporary file named for the writing process, so processes that bind the same slot at once no longer tear each other's write or rename it away; a concurrent bind could fail with an IO error.


## 0.2.9 (2026-10-31)

### Fixes

- The crate's vendored header is this release's, so the library phronesis-sys links reports the crate version; the version check refuses a bump that skipped the vendor refresh. 0.2.8 shipped the crate with the 0.2.7 header and failed its own version test.


## 0.2.8 (2026-10-31)

### Features

- `crates/phronesis-sys`: phronesis as a Rust crate built by cargo alone. The library sources, the Janet amalgamation, the Cap'n Proto C runtime, the capnp-janet runtime and the C generated from the schema are vendored under the crate; the pack is embedded and written to the cache in the trusted layout at run time; a `Supervisor` opens a seat and judges a line. `scripts/vendor-refresh.sh` refreshes the vendored trees from the pinned revisions.


## 0.2.7 (2026-10-31)

### Miscellaneous

- The 0.2.6 tag did not build: its header kept the 0.2.5 patch number, which the version check refuses. 0.2.7 is that release.


## 0.2.6 (2026-10-31)

### Fixes

- `git restore --staged` over the whole tree only unstages; the pack no longer refuses it as a discard of the working tree.


## 0.2.5 (2026-10-20)

### Fixes

- The shell check distinguishes short credential prefixes from suffixes inside ordinary words and paths. Credential values in headers, quoted strings and path components remain refused, while a prefix with no payload is not a credential.
- Vendor prefixes and assignment keys use the same token boundary as the short credential prefix. A prefix inside a word passes, including flexapp-x, aKIAsomething and mypassword= in a path. A token at a boundary with a payload is still refused: glpat-, ghp_, gho_, ghu_, ghs_, ghr_, github_pat_, sk-proj-, sk-ant-, Slack xoxb-, xoxa-, xoxp-, xoxr-, xoxs- and xapp- tokens, an AKIA key of 16 uppercase characters, and password=, passwd=, api_key=, apikey=, access_token=, secret_key= and client_secret= in any letter case, including a --password= flag and a PASSWORD= environment assignment. PEM armor must start a token. Redaction of glpat- and ghp_ uses that boundary too.


## 0.2.4 (2026-10-20)

### Fixes

- The default shell law let seven destructive lines through. A download piped into `python3`, `perl`, `ruby` or `node`, or into a shell through a later stage such as `tee`, is now `curl-pipe-shell`, as are `source <(curl ...)`, `. <(curl ...)`, `eval $(curl ...)` and a file that `curl -o` or `wget` saves and a later command on the line runs. `chmod` with a leading-zero or setgid mode (`04755`, `2755`, `g+s`) and `install -m 4755` are now `chmod-setuid`. A `git push --force-with-lease` onto `main`, `master` or `develop`, or one that names no branch (no refspec, `HEAD`, a wildcard, `--all`), is now `git-force-push`; a lease push onto any other branch still passes. `curl URL | python3 -m json.tool`, `curl -o FILE URL`, `chmod 0755` and `git push -u origin BRANCH` stay allowed. The rules match the ljos-policyd table again.


## 0.2.3 (2026-10-18)

### Fixes

- A shell command whose Cap'n body is larger than 512 KiB, such as about 30000 one-byte argv words, was refused as invalidMessage with an empty reason, before the argv count was checked. checkShell now denies that body as fieldTooLong, and the decision's reason says the body exceeds 524288 bytes.
- Shell argv words were copied into a 512-byte path slot, so a word of 512 bytes or more was refused as fieldTooLong before the shell policy could read it. Words are stored at their real length, up to 128 KiB (Linux MAX_ARG_STRLEN). The Cap'n body limit is 512 KiB so a word of that size fits. A longer word is still fieldTooLong, and that decision now carries a reason. Paths stay bounded by PHRONESIS_PATH_MAX.
- The generated schema C builds under `-Werror` with newer clang. capnpc-c writes `capn_null = {CAPN_NULL}`, which Apple clang and clang 19 report as a missing `has_ptr_tag` initializer. `scripts/gen-capnp-c.sh` now rewrites it as `{.type = CAPN_NULL}`, which zeroes the same fields. The installed `share/phronesis/c/*.capnp.c` carries the change, so an embedder that compiles it, such as ljos-policyd, builds too.
- The shell argv count was capped at 256, so a command such as `git add` of a few hundred paths, or `rm` of a glob, was fieldTooLong before the policy read it. The cap is 32768 words. The copy is allocated for the actual count.
- The snapshot job replaced the assets of the snapshot prerelease on each push to main and left the snapshot tag on an older commit. The release and the tag now both point at the commit the job built.
